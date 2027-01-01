"""Tests for the forms of writing that the proofs of the entity-lifetime audit follow or refuse.

A proof that does not know a form says nothing about a mistake in it.  So every form has a case with a mistake that has to be
found, and where the audit could take right code for wrong, a case without the mistake that has to stay quiet.  All cases
are one program, which one run of the audit reads.
"""

from __future__ import annotations

import sys
from pathlib import Path

import pytest

from test_native_source_audit_entity_lifetime import build_context, entity_lifetime, run_audit, tooling, without_unread, write_tree  # noqa: F401
from test_native_source_audit_entity_locks import CONTAINERS, LOCK_RULES, LOCKS_HEADER


LIFE_RULES = {"UncheckedEntityAfterScripts"}
REFUSED = {"UnfollowedEntityCode"}
QUIET_RULES = {"ScriptsInNoScriptsCallback"}
# Rules of the proofs themselves, none of which may have anything to say about right code
PROOFS = {
    *LOCK_RULES, *LIFE_RULES, *REFUSED, *QUIET_RULES, "MissingRunsScriptsMark", "RedundantRunsScriptsMark", "MisleadingDeferredMark",
    "LambdaOutsideFunction", "InvalidLifetimeSuppression", "UnusedLifetimeSuppression",
}

# What the library of the other tests does without
LIBRARY = r'''
#pragma once
#include "Containers.h"
template<typename T> struct refcount_ptr
{
    explicit refcount_ptr(T* pointer);
    refcount_ptr(const refcount_ptr& other);
    ~refcount_ptr();
    T* get() const;
    T* operator->() const;
    void reset(T* pointer);
    void swap(refcount_ptr& other);
};
struct in_place_t { };
template<typename T> struct optional
{
    optional();
    optional(T value);
    template<typename... Args> explicit optional(in_place_t, Args... args);
    T& emplace(T value);
    T& value() const;
    T value_or(T other) const;
    T& operator*() const;
    T* operator->() const;
    explicit operator bool() const;
    void reset();
};
template<typename T, int Size> struct array
{
    T* begin();
    T* end();
    T& operator[](int index);
    T Items[Size];
};
template<typename First, typename Second> struct tuple
{
    template<typename Other> void operator=(const Other& other);
    First One;
    Second Two;
};
template<int Index, typename First, typename Second> auto& get(tuple<First, Second>& value) { if constexpr (Index == 0) { return value.One; } else { return value.Two; } }
template<typename T> struct list_iterator
{
    T& operator*() const;
    T* operator->() const;
    list_iterator& operator++();
    friend bool operator==(const list_iterator& left, const list_iterator& right);
    // It leads to others of its kind, so whoever follows its fields needs an end
    list_iterator* Next;
};
template<typename T> struct deque
{
    list_iterator<T> begin() const;
    list_iterator<T> end() const;
    T& front() const;
    T& operator[](int index) const;
    void emplace_back(T value);
};
template<typename List, typename Callback> auto find_if(const List& list, Callback&& callback)
{
    for (auto it = list.begin(); it != list.end(); ++it) {
        if (callback(*it)) {
            return it;
        }
    }

    return list.end();
}
template<typename T> struct unique_ptr
{
    T* get() const;
    T* operator->() const;
    explicit operator bool() const;
    T* release();
};
template<typename T, typename... Args> unique_ptr<T> make_unique(Args&&... args);
template<typename T> struct shared_ptr
{
    shared_ptr();
    shared_ptr(const shared_ptr& other);
    ~shared_ptr();
    explicit operator bool() const;
    T* get() const;
    T* operator->() const;
    T& operator*() const;
};
template<typename T> struct enable_shared_from_this { shared_ptr<T> shared_from_this() const; };
template<typename T, typename Arg> ptr<T> make_refcounted(Arg&& arg);
template<typename T, typename... Args> ptr<T> make_raw(Args&&... args);
template<typename T, typename U> T exchange(T& target, U&& value) { T old {target}; target = value; return old; }
template<typename T> void swap(T& left, T& right) { T kept {left}; left = right; right = kept; }
struct shared_mutex { };
struct shared_lock { explicit shared_lock(shared_mutex& locked); ~shared_lock(); ptr<shared_mutex> _mutex; };
struct unique_lock { explicit unique_lock(shared_mutex& locked); ~unique_lock(); void unlock(); ptr<shared_mutex> _mutex; };
// A text, a view of one, and a name whose text stays for good
struct basic_string_view { const char* _first; };
struct basic_string { basic_string(const basic_string& other); ~basic_string(); operator basic_string_view() const; char* _first; };
struct hstring { operator basic_string_view() const; const char* _entry; };
template<typename T> struct span { span(vector<T>& list); T& operator[](int index) const; };
template<typename T> struct reference_wrapper { T& get() const; };
struct any { };
template<typename Iterator> void sort(Iterator first, Iterator last);
template<typename Iterator, typename T> void fill(Iterator first, Iterator last, const T& value);
template<typename Iterator> Iterator next(Iterator position);
template<typename T> const T& max(const T& left, const T& right);
template<typename To, typename From> To bit_cast(const From& value) noexcept;
template<typename Key, typename Value> struct map { pair<pair<Key, Value>*, bool> try_emplace(Key key); };
// Function objects, like those of std::ranges
struct _Search_fn { template<typename List, typename T> auto operator()(List& list, const T& value) const -> decltype(list.begin()); };
struct _Search_if_fn { template<typename List, typename Callback> auto operator()(List& list, Callback callback) const { return list.begin(); } };
inline constexpr _Search_fn search {};
inline constexpr _Search_if_fn search_if {};
template<typename List, typename Callback> int count_if(const List& list, Callback&& callback) { return 0; }
template<typename... T> struct tied { template<typename Value> void operator=(const Value& value) { } };
template<typename... T> tied<T...> tie(T&... items);
// A list that the audit does not know
template<typename T> struct ring_iterator { T& operator*() const; ring_iterator operator+(int count) const; };
template<typename T> struct ring { ring_iterator<T> begin() const; void add(T value); };
template<typename List> struct adding_iterator { explicit adding_iterator(List& list); };
template<typename List> adding_iterator<List> back_inserter(List& list);
template<typename List, typename Callback> struct filter_view { filter_view(List& list, Callback callback) { } };
template<typename T, typename Order> struct sorted_list { bool contains(const T& value) const; };
template<typename T> struct boxed_value { template<typename U> boxed_value(U&& value) : _value {new T {value}} { } T* _value; };
template<typename T> struct single_value { template<typename U> single_value(U&& value) : _value {value} { } T _value; };
template<typename T> struct formatter;
template<typename T> void format(const char* text, const T& value);
void copy_bytes(void* target, const void* source, int size);
// What FO_GLOBAL_DATA makes of a class
namespace global_data { template<typename T> class instance { public: T* operator->() const { return _instance; } private: T* _instance {}; }; }
void set_callback(function<void()> callback);
function<void()> get_callback();
void run_thread(function<void()> job);
template<typename T, typename Callback> unique_ptr<T> make_unique_del_ptr(T* object, Callback&& deleter) { return {}; }
namespace std
{
    // The compiler makes one out of braces, so it knows these two fields
    template<typename T> class initializer_list
    {
    public:
        constexpr const T* begin() const noexcept { return _first; }
        constexpr const T* end() const noexcept { return _first + _count; }

    private:
        const T* _first {};
        decltype(sizeof(0)) _count {};
    };
    // In one of the libraries a base of the class has the operator
    template<typename R, typename... Args> struct _Func_class { R operator()(Args... args) const; };
    template<typename F> class function;
    template<typename R, typename... Args> class function<R(Args...)> : public _Func_class<R, Args...> { };
    template<typename T> struct remove_reference { using type = T; };
    template<typename T> struct remove_reference<T&> { using type = T; };
    template<typename T> struct remove_reference<T&&> { using type = T; };
    template<typename T> typename remove_reference<T>::type&& move(T&& value) noexcept;
    template<typename Result, typename... Args> struct coroutine_traits { using promise_type = typename Result::promise_type; };
    template<typename Promise = void> struct coroutine_handle { static coroutine_handle from_address(void*) noexcept { return {}; } };
    template<> struct coroutine_handle<void> { coroutine_handle() noexcept { } template<typename Promise> coroutine_handle(coroutine_handle<Promise>) noexcept { } static coroutine_handle from_address(void*) noexcept { return {}; } };
}
struct Never { bool await_ready() const noexcept { return true; } void await_suspend(std::coroutine_handle<>) const noexcept { } void await_resume() const noexcept { } };
template<typename T, typename Order> struct set { explicit set(const Order& order); set(std::initializer_list<T> list, const Order& order); };
'''

# A library that does not belong to the engine
FOREIGN = r'''
#pragma once
template<typename Callback, typename... Args> void invoke(Callback&& callback, Args&&... args);
extern "C" void* mono_runtime_invoke(void* method);
class asIScriptContext { public: virtual int Execute() = 0; protected: virtual ~asIScriptContext() { } };
class asIScriptEngine { public: virtual void* CreateScriptObject(const void* type) = 0; virtual void ReleaseScriptObject(void* object) = 0; protected: virtual ~asIScriptEngine() { } };
class asCScriptEngine : public asIScriptEngine { public: void* CreateScriptObject(const void* type) override; void ReleaseScriptObject(void* object) override; };
template<typename T> class Listener { public: virtual ~Listener() = default; virtual void OnCall(T value) = 0; };
class ForeignText { public: ForeignText(const ForeignText& other); ~ForeignText(); private: char* _first; };
struct ForeignRect { int Left; int Right; };
'''

SHAPES = r'''
#pragma once
#include "ServerEntity.h"
#include "Library.h"
#include "../../ThirdParty/Foreign.h"
void Check();
FO_LTA_RUNS_SCRIPTS inline int LoudValue() { Scripts(); return 1; }
class Queue
{
public:
    void Add(FO_LTA_NO_SCRIPTS function<void()> job) { _job = job; }
    void Run(FO_LTA_NO_SCRIPTS const function<void()>& job) const { job(); }
    FO_LTA_NO_SCRIPTS function<void()> _job {};
};
'''

# Lock functions of the engine that the other tests do without, by the line of their header that they stand after
LOCK_FUNCTIONS = {
    "    void SyncEntity(nptr<ServerEntity> entity);\n": r'''    void SyncEntities(const vector<ptr<ServerEntity>>& entities);
    void WidenEntities(const vector<ptr<ServerEntity>>& extras);
    void SyncHolder(ptr<ServerEntity> entity);
    void LockSingleton(ptr<EntityLock> lock);
    void UnlockSingleton(ptr<EntityLock> lock);
    static nptr<SyncContext> GetCurrentOnThisThread();
    static nptr<SyncContext> GetOutermostOnThisThread();
''',
    "void EnsureFreshEntitySynced(ptr<ServerEntity> entity);\n": r'''template<typename Entities> void EnsureEntitiesSynced(Entities& entities)
{
    for (auto& entity : entities) {
        EnsureEntitySynced(entity.get());
    }
}
''',
    "    void SyncWholeWorld();\n": "    ptr<EntityLock> GetEntityLock() const;\n",
}

# Pieces of code that many cases begin with
PIECES = {
    "$DESK": "class Desk@ { public: FO_LTA_NO_SCRIPTS function<void()> Step {}; FO_LTA_NO_SCRIPTS vector<function<void()>> All {}; };",
    "$ORDER": "struct Order@ { FO_LTA_NO_SCRIPTS function<void()> Step {}; int Count {}; };",
    "$STEP": "function<void()> step {[]() { }};",
    "$LOUD": "[]() { Scripts(); }",
    "$FIND": "nptr<Critter> cr {server->FindCritter(1)}; if (!cr) { return; }",
    "$LOCK": "ScopedSyncContext locks {}; locks.Sync(cr.get()); if (cr->IsDestroyed()) { return; }",
    "$OTHER": "nptr<Critter> other {server->FindCritter(2)}; if (!other) { return; }",
    "$REQUEST": "ScopedSyncContext locks {}; locks.GetContext().SyncEntities(list); if (cr->IsDestroyed()) { return; }",
    "$NEW": "ptr<Critter> cr {make_refcounted<Critter>()};",
    "$HALL": "class Hall@ { public: vector<refcount_nptr<Critter>> _guests FO_TSA_GUARDED_BY(_locker) {}; mutex _locker {}; };\nstatic Hall@ TheHall@ {};",
    "$ITEM": "nptr<Item> item {self->GetItem()}; if (!item) { return; }",
    "$HOST": "class Guest@ : public ServerEntity { public: void Tell() const { _told.load(); } atomic<int> _told {}; };\nclass Host@ : public ServerEntity { public:",
    "$LINK": "FO_LTA_PROVIDES_COVER atomic<Guest@*> _guestOf@ {}; mutable shared_mutex _locker {}; };",
    "$SHEET": "template<typename T> struct FO_LTA_ENTITY_STORAGE Sheet@ { virtual ~Sheet@() = default; virtual void Write(int index) = 0; };",
    "$GRID": "template<typename T> class FO_LTA_ENTITY_STORAGE Grid@ final : public Sheet@<T> { public:",
    "$PLAN_WITH_HEIRS": "class FO_LTA_ENTITY_STORAGE Plan@ { public: Plan@() = default; Plan@(const Plan@& other) : Steps {other.Steps} { } ptr<Plan@> Copy() const { return make_refcounted<Plan@>(*this); } int Steps {}; };\nclass Host@ : public ServerEntity { public: void Take(ptr<Plan@> plan) { _plan = refcount_nptr<Plan@>(plan.get()); } FO_LTA_PROVIDES_COVER refcount_nptr<Plan@> _plan; };",
    "$PLAN": "class FO_LTA_ENTITY_STORAGE Plan@ final { public: Plan@() = default; Plan@(const Plan@& other) : Steps {other.Steps} { } ptr<Plan@> Copy() const { return make_refcounted<Plan@>(*this); } int Steps {}; };\nclass Host@ : public ServerEntity { public: void Take(ptr<Plan@> plan) { _plan = refcount_nptr<Plan@>(plan.get()); } FO_LTA_PROVIDES_COVER refcount_nptr<Plan@> _plan; };",
    "$MOVER": "struct Mover@ { Mover@(ptr<Critter> cr) { cr->Move(); } };",
    "$ROW": "struct Row@ { Mover@ First; int Count {}; };",
    "$KEY": "struct Key@ { operator int() const { Scripts(); return 1; } };",
    "$CELLS": "struct FO_LTA_ENTITY_STORAGE Cell@ { int Count {}; int Kind {}; };\nclass Zone@ : public ServerEntity { public: Cell@ Get(int index) const { return _cells[index]; } Cell@ _cells[2] {}; };",
    "$CELL": "struct FO_LTA_ENTITY_STORAGE Cell@ { int Count {}; int Kind {}; };\nclass Zone@ : public ServerEntity { public: Cell@ _cell {}; };",
    "$ZONE": "nptr<Zone@> zone {server->FindEntity(1).dyn_cast<Zone@>()}; if (!zone) { return; }",
    "$ENTER": "ScopedSyncContext locks {}; locks.Sync(zone.get()); if (zone->IsDestroyed()) { return; }",
    "$YARD": "class Yard@ : public ServerEntity { public: Grid@<int> _grid {}; int _count {}; };",
    "$WRITE": "FO_SCRIPT_API void Job(ptr<Yard@> self) { Sheet@<int>& sheet {self->_grid}; sheet.Write(1); self->_count++; }",
    "$SIGN": "struct Sign@ { basic_string Name; hstring Id; const char* Text; ForeignText Title; ForeignRect Place; map<int, int> Pages; pair<int, int> Size; shared_mutex Locker; ptr<Critter> Leader; };\nshared_ptr<Sign@> Capture@();",
    "$NOTES": "struct Notes@ { const vector<int>& Get() const { return Lines; } vector<int> Copy() const { return Lines; } vector<int> Lines {}; shared_ptr<Notes@> Next {}; };\nshared_ptr<Notes@> Capture@();",
}

# Functions of the headers that no file defines
UNREAD = {"Critter::GetMap", "Server::FindCritter", "Server::FindEntity", "Server::GetEntityLock", "ServerEntity::GetEntityLock"}

# The audit reads every file in a process of its own, so the topics share a few of them
FILES = 8

FOUND = "the result of Server::FindCritter"
FOUND_ANY = "the result of Server::FindEntity"
NESTED = "the end of the nested lock scope"
BESIDE = "computed beside a value that runs scripts"
NO_GAME_LOCK = "without the Game lock"
ANY_SCOPE = "it may be any of those that are open"
FLEETING = "a way into an object that only the unnamed result of Capture@() keeps"

Case = tuple[str, str, str]

# Topic, rules whose findings count there, and its cases: name, code, text that the only expected finding must contain (empty
# for code that no proof may complain about); @ stands for a suffix that no other case has, $ELSEWHERE for the beginning of another file
TOPICS: dict[str, tuple[set[str], list[Case]]] = {
    # A lock scope ends on every way out of its block
    "jumps": (LOCK_RULES, [
        ("break", "void Job(ptr<Server> server) { $FIND for (;;) { $LOCK break; } cr->Move(); }", NESTED),
        ("break_after_use", "void Job(ptr<Server> server) { $FIND for (;;) { $LOCK cr->Move(); break; } }", ""),
        ("continue", "void Job(ptr<Server> server) { nptr<Critter> cr {}; for (int i = 0; i < 3; i++) { if (cr) { cr->Move(); } cr = server->FindCritter(i); if (!cr) { return; } $LOCK if (i > 0) { continue; } return; } }", NESTED),
        ("return_of_lambda", "void Job(ptr<Server> server) { $FIND auto ended {[&]() { ScopedSyncContext locks {}; locks.Sync(cr.get()); return cr->IsDestroyed(); }}; if (ended()) { return; } cr->Move(); }", NESTED),
        ("exception", "void Job(ptr<Server> server) { $FIND try { $LOCK Check(); } catch (...) { cr->Move(); } }", NESTED),
        ("exception_inside", "void Job(ptr<Server> server) { $FIND $LOCK try { Check(); } catch (...) { cr->Move(); } }", ""),
        ("guard_past_break", "FO_SCRIPT_API void Job(ptr<Critter> self) { for (;;) { scope_exit done {[&]() { Scripts(); }}; break; } if (self->IsDestroyed()) { return; } self->Move(); }", "after scripts ran"),
        ("game_lock", "FO_SCRIPT_API int Job(ptr<Server> server) { for (;;) { server->LockForPropertyAccess(); scope_exit unlock {[&]() { server->UnlockForPropertyAccess(); }}; server->SetValue(1); break; } return server->GetValue(); }", NO_GAME_LOCK),
        ("world", "void Job(ptr<Server> server) { $FIND for (;;) { ScopedSyncContext locks {}; server->SyncWholeWorld(); break; } if (cr->IsDestroyed()) { return; } cr->Move(); }", FOUND),
    ]),
    # What a handler finds is what any statement of the block has left
    "handlers": (LOCK_RULES, [
        ("replaced_in_block", "void Job(ptr<Server> server, ptr<Critter> mine) { nptr<Critter> cr {mine}; try { cr = server->FindCritter(1); Check(); cr = mine; } catch (...) { if (cr) { cr->Move(); } } }", FOUND),
        ("yielded_in_block", "FO_SCRIPT_API void Job(ptr<Critter> self, SyncContext& locks) { $ITEM try { locks.YieldLocks(); Check(); return; } catch (...) { } if (item->IsDestroyed()) { return; } item->Use(); }", "YieldLocks at line"),
        ("filled_by_guard", "void Job(ptr<Server> server, ptr<Critter> mine) { vector<nptr<Critter>> all {}; all.emplace_back(mine); try { scope_fail done {[&]() { all.emplace_back(server->FindCritter(1)); }}; Check(); } catch (...) { } for (nptr<Critter> cr : all) { if (cr) { cr->Move(); } } }", FOUND),
        ("function_block", "void Job(ptr<Server> server) try { server->FindCritter(1)->Move(); } catch (...) { }", FOUND),
        # A guard runs although the check before the end of its block has thrown
        ("guard_after_failed_check", "void Job(ptr<Server> server) { nptr<Critter> cr {server->FindCritter(1)}; scope_exit done {[&]() { if (cr) { cr->Move(); } }}; ValidateEntityAccess(cr.get()); }", FOUND),
        ("guard_after_passed_check", "void Job(ptr<Server> server) { $FIND ValidateEntityAccess(cr.get()); scope_exit done {[&]() { cr->Move(); }}; Check(); }", ""),
        ("guard_between_assignments", "void Job(ptr<Server> server, ptr<Critter> mine) { nptr<Critter> cr {mine}; scope_exit done {[&]() { if (cr) { cr->Move(); } }}; cr = server->FindCritter(1); Check(); cr = mine; }", FOUND),
    ]),
    # An empty handle is no entity, however the code asks for it
    "nulls": (LOCK_RULES, [
        ("nullptr_right", "void Job(ptr<Server> server) { Critter* raw {server->FindCritter(1).get()}; if (raw == nullptr) { return; } raw->Move(); }", FOUND),
        ("nullptr_left", "void Job(ptr<Server> server) { Critter* raw {server->FindCritter(1).get()}; if (nullptr == raw) { return; } raw->Move(); }", FOUND),
        ("conditional", "int Job(ptr<Server> server) { Critter* raw {server->FindCritter(1).get()}; return raw == nullptr ? 0 : raw->GetValue(); }", FOUND),
        # Two handles that are both empty are equal, and one of them may be a cast that has failed
        ("failed_cast", "void Job(ptr<Server> server, ptr<Critter> mine, bool flag) { nptr<Critter> cr {}; if (flag) { cr = mine; } nptr<Entity> any {server->FindEntity(1)}; if (any && any.dyn_cast<Critter>() == cr) { any->SetValue(1); } }", "the result of Server::FindEntity"),
        ("failed_cast_remembered", "void Job(ptr<Server> server, nptr<Critter> cr) { nptr<Entity> any {server->FindEntity(1)}; if (!any) { return; } bool same {any.dyn_cast<Critter>() == cr}; if (same) { any->SetValue(1); } }", "the result of Server::FindEntity"),
        ("cast_equals_entity", "void Job(ptr<Server> server, ptr<Critter> cr) { nptr<Entity> any {server->FindEntity(1)}; if (!any) { return; } if (any.dyn_cast<Critter>() == cr.get()) { any->SetValue(1); } }", ""),
    ]),
    # The answer of a check counts as long as nothing changes the variable that keeps it
    "answers": (LOCK_RULES, [
        ("remembered", "void Job(ptr<Server> server) { $FIND bool ok {IsEntityAccessValid(cr.get())}; if (ok) { cr->Move(); } }", ""),
        ("widened", "void Job(ptr<Server> server, bool flag) { $FIND bool ok {IsEntityAccessValid(cr.get())}; ok |= flag; if (ok) { cr->Move(); } }", FOUND),
        ("changed_by_function", "static void Allow@(bool& ok) { ok = true; }\nvoid Job(ptr<Server> server) { $FIND bool ok {IsEntityAccessValid(cr.get())}; Allow@(ok); if (ok) { cr->Move(); } }", FOUND),
        ("compared_with_zero", "void Job(ptr<Server> server) { $FIND if (IsEntityAccessValid(cr.get()) == 0) { cr->Move(); } }", FOUND),
        ("compared_with_false", "void Job(ptr<Server> server) { $FIND if (IsEntityAccessValid(cr.get()) == false) { return; } cr->Move(); }", ""),
        ("made_a_number", "void Job(ptr<Server> server) { $FIND int known {IsEntityAccessValid(cr.get())}; if (known == 0) { cr->Move(); } }", FOUND),
        # What the compiler reads without running it checks nothing
        ("noexcept_operand", "void Job(ptr<Server> server) { $FIND (void)noexcept(ValidateEntityAccess(cr)); cr->Move(); }", FOUND),
        ("sizeof_operand", "void Job(ptr<Server> server) { $FIND (void)sizeof((ValidateEntityAccess(cr), 1)); cr->Move(); }", FOUND),
        ("without_braces", "void Job(ptr<Server> server, bool flag) { $FIND if (flag) ValidateEntityAccess(cr.get()); cr->Move(); }", FOUND),
        ("without_braces_return", "void Job(ptr<Server> server) { $FIND if (!IsEntityAccessValid(cr.get())) return; cr->Move(); }", ""),
    ]),
    # Two operands or arguments may be evaluated in either order
    "order": (LOCK_RULES | LIFE_RULES, [
        ("arguments", "static void Take@(int first, int second) { }\nvoid Job(ptr<Server> server) { $FIND $LOCK Take@(cr->GetValue(), LoudValue()); }", "cr may be destroyed meanwhile"),
        ("operands", "int Job(ptr<Critter> cr) { return cr->GetValue() + LoudValue(); }", "cr may be destroyed meanwhile"),
        ("operands_in_order", "int Job(ptr<Critter> cr) { const int value = cr->GetValue(); return value + LoudValue(); }", ""),
    ]),
    # Whatever a value is called, it is the same entity
    "names": (LOCK_RULES | REFUSED, [
        ("copy_before_replacement", "void Job(ptr<Server> server, ptr<Critter> mine) { nptr<Critter> cr {server->FindCritter(1)}; nptr<Critter> old {cr}; cr = mine; if (old) { old->Move(); } }", FOUND),
        ("replaced_in_one_branch", "void Job(ptr<Server> server, ptr<Critter> mine, bool flag) { nptr<Critter> found {server->FindCritter(1)}; nptr<Critter> cr {found}; if (flag) { cr = mine; } if (cr) { cr->Move(); } }", FOUND),
        ("reference", "void Job(ptr<Server> server, ptr<Critter> mine) { nptr<Critter> cr {mine}; nptr<Critter>& same {cr}; same = server->FindCritter(1); if (cr) { cr->Move(); } }", FOUND),
        ("raw_chain", "void Job(ptr<Server> server) { Critter* first {}; Critter* second {}; first = second = server->FindCritter(1).get(); if (first != nullptr) { first->Move(); } }", FOUND),
        ("assignment_as_object", "void Job(ptr<Server> server, ptr<Critter> mine) { Critter* cr {mine.get()}; (cr = server->FindCritter(1).get())->Move(); }", FOUND),
        ("exchange", "void Job(ptr<Server> server, ptr<Critter> mine) { nptr<Critter> cr {mine}; nptr<Critter> old {exchange(cr, server->FindCritter(1))}; if (cr) { cr->Move(); } }", FOUND),
        ("swap", "void Job(ptr<Server> server, ptr<Critter> mine) { nptr<Critter> cr {mine}; nptr<Critter> other {server->FindCritter(1)}; swap(cr, other); if (cr) { cr->Move(); } }", FOUND),
        ("reset", "void Job(ptr<Server> server, ptr<Critter> mine) { refcount_ptr<Critter> cr {mine.get()}; cr.reset(server->FindCritter(1).get()); cr->Move(); }", FOUND),
        ("moved", "void Job(ptr<Server> server) { nptr<Critter> cr {server->FindCritter(1)}; nptr<Critter> other {std::move(cr)}; if (other) { other->Move(); } }", FOUND),
        ("lambda_copy", "void Job(ptr<Server> server, ptr<Critter> mine) { $FIND auto move {[cr]() { cr->Move(); }}; cr = mine; move(); }", "another value since the lambda has made its copy"),
        # Such a change could be anywhere, so it is not allowed
        ("lambda_parameter", "void Job(ptr<Server> server, ptr<Critter> mine) { nptr<Critter> cr {mine}; auto fill {[server](nptr<Critter>& out) { out = server->FindCritter(1); }}; fill(cr); if (cr) { cr->Move(); } }", "a new entity for what out stands for"),
        ("pointer_to_handle", "void Job(ptr<Server> server, ptr<Critter> mine) { nptr<Critter> cr {mine}; nptr<Critter>* where {&cr}; *where = server->FindCritter(1); cr->Move(); }", "a new entity for what where stands for"),
        ("one_of_two", "void Job(ptr<Server> server, ptr<Critter> mine, bool flag) { nptr<Critter> one {mine}; nptr<Critter> two {mine}; (flag ? one : two) = server->FindCritter(1); one->Move(); }", "a new entity for one of several variables"),
        ("moved_reference", "void Job(ptr<Server> server, ptr<Critter> mine) { nptr<Critter> cr {mine}; nptr<Critter>&& same {std::move(cr)}; same = server->FindCritter(1); if (cr) { cr->Move(); } }", "a new entity for what same stands for"),
        ("binding", "struct Two@ { nptr<Critter> One; nptr<Critter> Other; };\nvoid Job(ptr<Server> server, ptr<Critter> mine) { Two@ both {mine, mine}; auto& [one, other] = both; one = server->FindCritter(1); if (both.One) { both.One->Move(); } }", "a new entity for what one stands for"),
    ]),
    # A record is as good as what was written into it last
    "records": (LOCK_RULES, [
        ("field_written", "struct Trace@ { nptr<Critter> Hit; };\nvoid Job(ptr<Server> server, ptr<Critter> mine) { Trace@ trace {mine}; trace.Hit = server->FindCritter(1); if (trace.Hit) { trace.Hit->Move(); } }", FOUND),
        ("replaced", "struct Trace@ { nptr<Critter> Hit; };\nvoid Job(ptr<Server> server, ptr<Critter> mine) { Trace@ trace {server->FindCritter(1)}; trace = Trace@ {mine}; if (trace.Hit) { trace.Hit->Move(); } }", ""),
        ("changed_by_function", "struct Trace@ { nptr<Critter> Hit; };\nstatic void Fill@(Trace@& trace, ptr<Server> server) { trace.Hit = server->FindCritter(1); }\nvoid Job(ptr<Server> server, ptr<Critter> mine) { Trace@ trace {mine}; Fill@(trace, server); if (trace.Hit) { trace.Hit->Move(); } }", "field Hit"),
        ("builder", "struct Trace@ { nptr<Critter> Hit; };\nstatic Trace@ Make@(nptr<Critter> cr) { return Trace@ {cr}; }\nvoid Job(ptr<Server> server) { Trace@ trace {Make@(server->FindCritter(1))}; if (trace.Hit) { trace.Hit->Move(); } }", FOUND),
        ("builder_with_two_ways", "struct Trace@ { nptr<Critter> Hit; };\nstatic Trace@ Make@(ptr<Server> server, nptr<Critter> cr, bool other) { if (other) { Trace@ found {}; found.Hit = server->FindCritter(1); return found; } return Trace@ {cr}; }\nvoid Job(ptr<Server> server, ptr<Critter> mine, bool other) { Trace@ trace {Make@(server, mine, other)}; if (trace.Hit) { trace.Hit->Move(); } }", "field Hit"),
        ("builder_changes_parameter", "struct Trace@ { nptr<Critter> Hit; };\nstatic Trace@ Make@(ptr<Server> server, nptr<Critter> cr) { cr = server->FindCritter(1); return Trace@ {cr}; }\nvoid Job(ptr<Server> server, ptr<Critter> mine) { Trace@ trace {Make@(server, mine)}; if (trace.Hit) { trace.Hit->Move(); } }", "field Hit"),
        ("moved", "struct Trace@ { nptr<Critter> Hit; };\nvoid Job(ptr<Server> server, ptr<Critter> mine) { Trace@ found {server->FindCritter(1)}; Trace@ trace {mine}; trace = std::move(found); if (trace.Hit) { trace.Hit->Move(); } }", FOUND),
        ("other_field", "struct Two@ { nptr<Critter> One; nptr<Critter> Other; };\nvoid Job(ptr<Server> server, ptr<Critter> mine) { Two@ both {mine, server->FindCritter(1)}; if (both.One) { both.One->Move(); } }", ""),
        ("half_of_pair", "void Job(ptr<Server> server, ptr<Critter> mine) { pair<nptr<Critter>, int> both {mine, 1}; both.first = server->FindCritter(1); if (both.first) { both.first->Move(); } }", FOUND),
    ]),
    # All elements of a list share what is known about the worst one
    "elements": (LOCK_RULES | REFUSED, [
        ("array_written", "void Job(ptr<Server> server, ptr<Critter> mine) { nptr<Critter> all[2] {server->FindCritter(1), server->FindCritter(2)}; all[0] = mine; if (all[1]) { all[1]->Move(); } }", FOUND),
        ("element_written", "void Job(ptr<Server> server, ptr<Critter> mine) { vector<nptr<Critter>> all {}; all.emplace_back(mine); all[0] = server->FindCritter(1); if (all[0]) { all[0]->Move(); } }", FOUND),
        ("elements_covered", "void Job(ptr<Critter> mine, ptr<Critter> other) { vector<ptr<Critter>> all {}; all.emplace_back(mine); all[0] = other; all[0]->Move(); }", ""),
        ("element_checked", "void Job(ptr<Server> server) { vector<nptr<Critter>> all {}; all.emplace_back(server->FindCritter(1)); all.emplace_back(server->FindCritter(2)); ValidateEntityAccess(all[0].get()); all[1]->Move(); }", FOUND),
        ("element_changed_by_function", "static void Fill@(vector<nptr<Critter>>& all, ptr<Server> server) { all[0] = server->FindCritter(1); }\nvoid Job(ptr<Server> server, ptr<Critter> mine) { vector<nptr<Critter>> all {}; all.emplace_back(mine); Fill@(all, server); for (nptr<Critter> cr : all) { if (cr) { cr->Move(); } } }", "a value that Fill@ assigned"),
        ("list_swapped", "void Job(ptr<Server> server, ptr<Critter> mine) { vector<nptr<Critter>> all {}; all.emplace_back(mine); vector<nptr<Critter>> others {}; others.emplace_back(server->FindCritter(1)); all.swap(others); for (nptr<Critter> cr : all) { if (cr) { cr->Move(); } } }", FOUND),
        ("list_moved", "void Job(ptr<Server> server, ptr<Critter> mine) { vector<nptr<Critter>> found {}; found.emplace_back(server->FindCritter(1)); vector<nptr<Critter>> all {}; all.emplace_back(mine); all = std::move(found); for (nptr<Critter> cr : all) { if (cr) { cr->Move(); } } }", FOUND),
        ("list_of_callee", "static vector<nptr<Critter>> Load@(ptr<Server> server) { vector<nptr<Critter>> all {}; for (int i = 0; i < 3; i++) { all[i] = server->FindCritter(i); } return all; }\nvoid Job(ptr<Server> server) { vector<nptr<Critter>> all {Load@(server)}; for (nptr<Critter> cr : all) { if (cr) { cr->Move(); } } }", "the result of Load@"),
        ("checked_loop_adds_another", "void Job(ptr<Server> server, ptr<Critter> mine) { vector<nptr<Critter>> all {}; all.emplace_back(mine); for (nptr<Critter> cr : all) { ValidateEntityAccess(cr.get()); all.emplace_back(server->FindCritter(1)); } all[1]->Move(); }", FOUND),
        ("loop_variable_written", "void Job(ptr<Server> server, ptr<Critter> mine) { vector<nptr<Critter>> all {}; all.emplace_back(mine); for (nptr<Critter>& cr : all) { cr = server->FindCritter(1); } }", "a new entity for what cr stands for"),
        ("four_passes", "void Job(ptr<Server> server, ptr<Critter> mine) { nptr<Critter> a {mine}; nptr<Critter> b {mine}; nptr<Critter> c {mine}; nptr<Critter> d {mine}; for (int i = 0; i < 4; i++) { a = b; b = c; c = d; d = server->FindCritter(1); } if (a) { a->Move(); } }", FOUND),
    ]),
    # A lock scope is a plain local variable, and whoever ends or empties it takes the locks away
    "scopes": (LOCK_RULES | REFUSED, [
        ("outer_released_in_inner", "void Job(ptr<Server> server) { $FIND ScopedSyncContext outer {}; outer.Sync(cr.get()); { ScopedSyncContext inner {}; outer.GetContext().Release(); } if (cr->IsDestroyed()) { return; } cr->Move(); }", "Release at line"),
        ("inner_released", "void Job(ptr<Server> server) { $FIND $LOCK { ScopedSyncContext inner {}; inner.GetContext().Release(); } cr->Move(); }", ""),
        ("outer_released_in_callee", "static void Drop@(SyncContext& outer) { ScopedSyncContext own {}; outer.Release(); }\nFO_SCRIPT_API void Job(ptr<Critter> self, SyncContext& locks) { Drop@(locks); if (self->IsDestroyed()) { return; } self->Move(); }", "Drop@ at line"),
        ("filled_by_callee", "static void Lock@(ScopedSyncContext& locks, nptr<Critter> cr) { locks.Sync(cr.get()); }\nvoid Job(ptr<Server> server) { $FIND { ScopedSyncContext locks {}; Lock@(locks, cr); } if (cr->IsDestroyed()) { return; } cr->Move(); }", NESTED),
        ("own_scope_of_callee", "static void Lock@(nptr<Critter> cr) { ScopedSyncContext locks {}; locks.Sync(cr.get()); }\nvoid Job(ptr<Server> server) { $FIND Lock@(cr); if (cr->IsDestroyed()) { return; } cr->Move(); }", FOUND),
        ("result_of_callee", "static nptr<Critter> Lock@(ptr<Server> server, ScopedSyncContext& locks) { nptr<Critter> cr {server->FindCritter(1)}; locks.Sync(cr.get()); if (!cr || cr->IsDestroyed()) { return nullptr; } return cr; }\nvoid Job(ptr<Server> server) { nptr<Critter> cr {}; { ScopedSyncContext locks {}; cr = Lock@(server, locks); } if (!cr || cr->IsDestroyed()) { return; } cr->Move(); }", NESTED),
        ("result_of_callee_held", "static nptr<Critter> Lock@(ptr<Server> server, ScopedSyncContext& locks) { nptr<Critter> cr {server->FindCritter(1)}; locks.Sync(cr.get()); if (!cr || cr->IsDestroyed()) { return nullptr; } return cr; }\nvoid Job(ptr<Server> server) { ScopedSyncContext locks {}; nptr<Critter> cr {Lock@(server, locks)}; if (cr) { cr->Move(); } }", ""),
        ("in_head_of_if", "void Job(ptr<Server> server) { $FIND if (ScopedSyncContext locks {}; !cr->IsDestroyed()) { locks.Sync(cr.get()); } if (cr->IsDestroyed()) { return; } cr->Move(); }", NESTED),
        ("made_by_new", "void Job() { ScopedSyncContext* locks {new ScopedSyncContext()}; delete locks; }", "a ScopedSyncContext that is no local variable"),
        ("in_optional", "void Job() { optional<ScopedSyncContext> locks {}; }", "a lock scope that is no plain local variable: locks"),
        ("in_class", "class Locker@ { public: ScopedSyncContext _locks; };", "a lock scope that is no plain local variable: _locks"),
        ("by_value", "static void Lock@(ScopedSyncContext locks, nptr<Critter> cr) { locks.Sync(cr.get()); }", "a lock scope that is given by value"),
    ]),
    # A request for locks replaces what its scope holds, or adds to it, and lets other threads have a turn meanwhile
    "requests": (LOCK_RULES | LIFE_RULES, [
        ("list", "void Job(ptr<Server> server, SyncContext& locks) { $FIND vector<ptr<ServerEntity>> all {}; all.emplace_back(cr.get()); locks.SyncEntities(all); if (cr->IsDestroyed()) { return; } cr->Move(); }", ""),
        ("list_filled_later", "void Job(ptr<Server> server, SyncContext& locks) { $FIND vector<ptr<ServerEntity>> all {}; locks.SyncEntities(all); all.emplace_back(cr.get()); if (cr->IsDestroyed()) { return; } cr->Move(); }", FOUND),
        ("list_filled_on_one_way", "void Job(ptr<Server> server, SyncContext& locks, bool flag) { $FIND vector<ptr<ServerEntity>> all {}; if (flag) { all.emplace_back(cr.get()); } locks.SyncEntities(all); if (cr->IsDestroyed()) { return; } cr->Move(); }", FOUND),
        ("second_list", "void Job(ptr<Server> server, SyncContext& locks, ptr<Critter> other) { $FIND vector<ptr<ServerEntity>> all {}; all.emplace_back(cr.get()); locks.SyncEntities(all); vector<ptr<ServerEntity>> more {}; more.emplace_back(other.get()); locks.SyncEntities(more); if (cr->IsDestroyed()) { return; } cr->Move(); }", "SyncEntities at line"),
        ("widened", "void Job(ptr<Server> server, SyncContext& locks, ptr<Critter> other) { $FIND locks.SyncEntity(cr.get()); vector<ptr<ServerEntity>> more {}; more.emplace_back(other.get()); locks.WidenEntities(more); if (cr->IsDestroyed()) { return; } cr->Move(); }", ""),
        ("widened_unasked", "void Job(ptr<Server> server, SyncContext& locks, ptr<Critter> other) { $FIND locks.SyncEntity(cr.get()); if (cr->IsDestroyed()) { return; } vector<ptr<ServerEntity>> more {}; more.emplace_back(other.get()); locks.WidenEntities(more); cr->Move(); }", "cr may be destroyed meanwhile (WidenEntities"),
        ("widened_part_of_covered", "FO_SCRIPT_API void Job(ptr<Critter> self, SyncContext& locks, ptr<Critter> other) { $ITEM vector<ptr<ServerEntity>> more {}; more.emplace_back(other.get()); locks.WidenEntities(more); if (item->IsDestroyed()) { return; } item->Use(); }", "WidenEntities at line"),
        ("widened_and_failed", "void Job(ptr<Server> server, SyncContext& locks, ptr<Critter> other) { $FIND locks.SyncEntity(cr.get()); vector<ptr<ServerEntity>> more {}; more.emplace_back(other.get()); try { locks.WidenEntities(more); } catch (...) { } if (cr->IsDestroyed()) { return; } cr->Move(); }", "the try block at line"),
        ("widened_or_left", "void Job(ptr<Server> server, SyncContext& locks, ptr<Critter> other) { $FIND locks.SyncEntity(cr.get()); vector<ptr<ServerEntity>> more {}; more.emplace_back(other.get()); try { locks.WidenEntities(more); } catch (...) { return; } if (cr->IsDestroyed()) { return; } cr->Move(); }", ""),
        ("widened_in_nested_scope_and_failed", "void Job(ptr<Server> server, SyncContext& locks, ptr<Critter> other) { $FIND locks.SyncEntity(cr.get()); vector<ptr<ServerEntity>> more {}; more.emplace_back(other.get()); try { ScopedSyncContext inner {}; inner.GetContext().WidenEntities(more); } catch (...) { } if (cr->IsDestroyed()) { return; } cr->Move(); }", ""),
        ("widened_by_callee", "static void Widen@(SyncContext& locks, FO_LTA_ACCEPTS_DESTROYED ptr<Critter> other) { vector<ptr<ServerEntity>> more {}; more.emplace_back(other.get()); locks.WidenEntities(more); }\nvoid Job(ptr<Server> server, SyncContext& locks, ptr<Critter> other) { $FIND locks.SyncEntity(cr.get()); Widen@(locks, other); if (cr->IsDestroyed()) { return; } cr->Move(); }", ""),
        ("widened_by_callee_and_failed", "static void Widen@(SyncContext& locks, FO_LTA_ACCEPTS_DESTROYED ptr<Critter> other) { vector<ptr<ServerEntity>> more {}; more.emplace_back(other.get()); locks.WidenEntities(more); }\nvoid Job(ptr<Server> server, SyncContext& locks, ptr<Critter> other) { $FIND locks.SyncEntity(cr.get()); try { Widen@(locks, other); } catch (...) { } if (cr->IsDestroyed()) { return; } cr->Move(); }", "the try block at line"),
        # A wait that fails leaves the scope empty, so nothing is locked for the guards on the way out
        ("widened_before_a_guard", "void Job(ptr<Server> server, SyncContext& locks, ptr<Critter> other) { $FIND locks.SyncEntity(cr.get()); if (cr->IsDestroyed()) { return; } scope_exit done {[&]() noexcept { if (!cr->IsDestroyed()) { cr->Move(); } }}; vector<ptr<ServerEntity>> more {}; more.emplace_back(other.get()); locks.WidenEntities(more); }", "WidenEntities"),
        ("widened_before_an_undo", "void Job(ptr<Server> server, SyncContext& locks, ptr<Critter> other) { $FIND locks.SyncEntity(cr.get()); if (cr->IsDestroyed()) { return; } scope_fail undo {[&]() noexcept { if (!cr->IsDestroyed()) { cr->Move(); } }}; vector<ptr<ServerEntity>> more {}; more.emplace_back(other.get()); locks.WidenEntities(more); if (cr->IsDestroyed()) { return; } cr->Move(); }", "WidenEntities"),
        ("taken_again_before_an_undo", "void Job(ptr<Server> server, SyncContext& locks, ptr<Critter> other) { $FIND locks.SyncEntity(cr.get()); if (cr->IsDestroyed()) { return; } scope_fail undo {[&]() noexcept { if (!cr->IsDestroyed()) { cr->Move(); } }}; vector<ptr<ServerEntity>> both {}; both.emplace_back(cr.get()); both.emplace_back(other.get()); locks.SyncEntities(both); }", "SyncEntities"),
        ("world_taken_before_a_guard", "void Job(ptr<Server> server, SyncContext& locks, ptr<Critter> other) { $FIND locks.SyncEntity(cr.get()); if (cr->IsDestroyed()) { return; } scope_exit done {[&]() noexcept { if (!cr->IsDestroyed()) { cr->Move(); } }}; server->SyncWholeWorld(); }", "SyncWholeWorld"),
        ("widened_by_callee_before_a_guard", "static void Widen@(SyncContext& locks, FO_LTA_ACCEPTS_DESTROYED ptr<Critter> other) { vector<ptr<ServerEntity>> more {}; more.emplace_back(other.get()); locks.WidenEntities(more); }\nvoid Job(ptr<Server> server, SyncContext& locks, ptr<Critter> other) { $FIND locks.SyncEntity(cr.get()); if (cr->IsDestroyed()) { return; } scope_exit done {[&]() noexcept { if (!cr->IsDestroyed()) { cr->Move(); } }}; Widen@(locks, other); }", "Widen@"),
        ("widened_in_nested_scope_before_a_guard", "void Job(ptr<Server> server, SyncContext& locks, ptr<Critter> other) { $FIND locks.SyncEntity(cr.get()); if (cr->IsDestroyed()) { return; } scope_exit done {[&]() noexcept { if (!cr->IsDestroyed()) { cr->Move(); } }}; { ScopedSyncContext inner {}; vector<ptr<ServerEntity>> more {}; more.emplace_back(other.get()); inner.GetContext().WidenEntities(more); } }", ""),
        ("widened_before_a_guard_with_a_scope_of_its_own", "void Job(ptr<Server> server, SyncContext& locks, ptr<Critter> other) { $FIND locks.SyncEntity(cr.get()); if (cr->IsDestroyed()) { return; } scope_exit done {[&]() noexcept { try { ScopedSyncContext again {}; again.GetContext().SyncEntity(cr.get()); if (!cr->IsDestroyed()) { cr->Move(); } } catch (...) { } }}; vector<ptr<ServerEntity>> more {}; more.emplace_back(other.get()); locks.WidenEntities(more); }", ""),
        ("widened_by_a_callback", "static void Try@(const function<void()>& step) { try { step(); } catch (...) { } }\nvoid Job(ptr<Server> server, SyncContext& locks, ptr<Critter> other) { $FIND locks.SyncEntity(cr.get()); if (cr->IsDestroyed()) { return; } vector<ptr<ServerEntity>> more {}; more.emplace_back(other.get()); Try@([&]() { locks.WidenEntities(more); }); if (cr->IsDestroyed()) { return; } cr->Move(); }", "belongs to the function that runs this callback"),
        ("every_element", "FO_SCRIPT_API void Job(ptr<Critter> self) { vector<ptr<Item>> all {self->GetItems()}; EnsureEntitiesSynced(all); Scripts(); for (ptr<Item> item : all) { if (!item->IsDestroyed()) { item->Use(); } } }", ""),
        ("every_element_but_last", "FO_SCRIPT_API void Job(ptr<Critter> self) { $ITEM vector<ptr<Item>> all {self->GetItems()}; EnsureEntitiesSynced(all); all.emplace_back(item.take_not_null()); Scripts(); for (ptr<Item> each : all) { if (!each->IsDestroyed()) { each->Use(); } } }", "Scripts at line"),
        # The holder that scripts have chosen meanwhile is asked for by the name of its part
        ("holder", "FO_SCRIPT_API void Job(ptr<Critter> self) { EnsureEntitySynced(self.get()); Scripts(); if (self->IsDestroyed()) { return; } ScopedSyncContext locks {}; locks.GetContext().SyncHolder(self.get()); if (self->IsDestroyed()) { return; } if (nptr<ServerEntity> place {self->GetParent()}) { place->SetValue(1); } }", ""),
        ("holder_in_nested_scope", "FO_SCRIPT_API void Job(ptr<Critter> self) { EnsureEntitySynced(self.get()); Scripts(); if (self->IsDestroyed()) { return; } { ScopedSyncContext locks {}; locks.GetContext().SyncHolder(self.get()); } if (self->IsDestroyed()) { return; } if (nptr<ServerEntity> place {self->GetParent()}) { place->SetValue(1); } }", NESTED),
        ("holder_before_scripts", "FO_SCRIPT_API void Job(ptr<Critter> self) { EnsureEntitySynced(self.get()); ScopedSyncContext locks {}; locks.GetContext().SyncHolder(self.get()); Scripts(); if (self->IsDestroyed()) { return; } if (nptr<ServerEntity> place {self->GetParent()}) { place->SetValue(1); } }", "Scripts at line"),
        ("holder_waits", "FO_SCRIPT_API void Job(ptr<Critter> self) { $ITEM ScopedSyncContext locks {}; locks.GetContext().SyncHolder(self.get()); if (item->IsDestroyed()) { return; } item->Use(); }", "SyncHolder at line"),
        # The present scope of the thread is the one that was opened last
        ("scope_of_thread", "void Job(ptr<Server> server) { $FIND auto locks {SyncContext::GetCurrentOnThisThread()}; { ScopedSyncContext own {}; locks->SyncEntity(cr.get()); } if (cr->IsDestroyed()) { return; } cr->Move(); }", ""),
        ("scope_of_thread_is_nested", "void Job(ptr<Server> server) { $FIND { ScopedSyncContext own {}; SyncContext::GetCurrentOnThisThread()->SyncEntity(cr.get()); } if (cr->IsDestroyed()) { return; } cr->Move(); }", NESTED),
        # A scope keeps the lock of the engine as well, beside those of the entities
        ("engine", "FO_SCRIPT_API void Job(ptr<Server> server, SyncContext& locks, nptr<Critter> cr) { locks.LockSingleton(server->GetEntityLock()); locks.SyncEntity(cr.get()); server->SetValue(1); }", ""),
        ("engine_given_back", "FO_SCRIPT_API void Job(ptr<Server> server, SyncContext& locks) { locks.LockSingleton(server->GetEntityLock()); locks.UnlockSingleton(server->GetEntityLock()); server->SetValue(1); }", NO_GAME_LOCK),
        ("engine_in_nested_scope", "FO_SCRIPT_API void Job(ptr<Server> server) { { ScopedSyncContext locks {}; locks.GetContext().LockSingleton(server->GetEntityLock()); } server->SetValue(1); }", NO_GAME_LOCK),
    ]),
    # Which lock scope an expression names has to be certain, or the locks of a nested one would seem to outlive it
    "which": (LOCK_RULES, [
        ("found_by_function", "static nptr<SyncContext> Present@() { return SyncContext::GetCurrentOnThisThread(); }\nvoid Job(ptr<Server> server) { $FIND { ScopedSyncContext own {}; Present@()->SyncEntity(cr.get()); } if (cr->IsDestroyed()) { return; } cr->Move(); }", ANY_SCOPE),
        ("found_by_function_before", "static nptr<SyncContext> Present@() { return SyncContext::GetCurrentOnThisThread(); }\nvoid Job(ptr<Server> server) { $FIND auto locks {Present@()}; { ScopedSyncContext own {}; locks->SyncEntity(cr.get()); } if (cr->IsDestroyed()) { return; } cr->Move(); }", ""),
        ("given_back_by_function", "static SyncContext& Same@(SyncContext& locks) { return locks; }\nvoid Job(ptr<Server> server) { $FIND { ScopedSyncContext own {}; Same@(own.GetContext()).SyncEntity(cr.get()); } if (cr->IsDestroyed()) { return; } cr->Move(); }", ANY_SCOPE),
        ("found_by_lambda", "void Job(ptr<Server> server) { $FIND { ScopedSyncContext own {}; auto find {[&]() -> SyncContext& { return own.GetContext(); }}; find().SyncEntity(cr.get()); } if (cr->IsDestroyed()) { return; } cr->Move(); }", ANY_SCOPE),
        ("pointer_assigned", "void Job(ptr<Server> server, SyncContext& outer) { $FIND { ScopedSyncContext own {}; SyncContext* locks {&outer}; locks = &own.GetContext(); locks->SyncEntity(cr.get()); } if (cr->IsDestroyed()) { return; } cr->Move(); }", ANY_SCOPE),
        ("pointer_assigned_in_loop", "void Job(nptr<Critter> cr, SyncContext& locks) { nptr<SyncContext> place {&locks}; for (int i = 0; i < 2; i++) { { ScopedSyncContext own {}; place->SyncEntity(cr.get()); place = &own.GetContext(); } if (!cr || cr->IsDestroyed()) { return; } cr->Move(); } }", ANY_SCOPE),
        ("pointer_kept_in_loop", "void Job(nptr<Critter> cr, SyncContext& locks) { nptr<SyncContext> place {&locks}; for (int i = 0; i < 2; i++) { { ScopedSyncContext own {}; place->SyncEntity(cr.get()); } if (!cr || cr->IsDestroyed()) { return; } cr->Move(); } }", ""),
        ("one_of_two", "void Job(ptr<Server> server, SyncContext& outer, bool flag) { $FIND { ScopedSyncContext own {}; SyncContext& locks {flag ? outer : own.GetContext()}; locks.SyncEntity(cr.get()); } if (cr->IsDestroyed()) { return; } cr->Move(); }", ANY_SCOPE),
        ("field_of_record", "struct Keep@ { SyncContext* Locks; };\nvoid Job(ptr<Server> server) { $FIND { ScopedSyncContext own {}; Keep@ keep {&own.GetContext()}; keep.Locks->SyncEntity(cr.get()); } if (cr->IsDestroyed()) { return; } cr->Move(); }", ANY_SCOPE),
        ("result", "static SyncContext& Pick@(SyncContext& one, SyncContext& other, bool flag) { return flag ? one : other; }", "the lock scope is used by return"),
        ("parameter_of_lambda", "void Job(ptr<Server> server) { $FIND { ScopedSyncContext own {}; auto lock {[](SyncContext& locks, nptr<Critter> who) { locks.SyncEntity(who.get()); }}; lock(own.GetContext(), cr); } if (cr->IsDestroyed()) { return; } cr->Move(); }", NESTED),
        ("parameter_of_lambda_outside", "void Job(ptr<Server> server, SyncContext& outer) { $FIND { ScopedSyncContext own {}; auto lock {[](SyncContext& locks, nptr<Critter> who) { locks.SyncEntity(who.get()); }}; lock(outer, cr); } if (cr->IsDestroyed()) { return; } cr->Move(); }", ""),
        # A callee gives away what the scope has that it gets, and not what the present one has
        ("released_by_callee", "static void Drop@(SyncContext& locks) { locks.Release(); }\nvoid Job(ptr<Server> server) { $FIND ScopedSyncContext outer {}; outer.Sync(cr.get()); { ScopedSyncContext own {}; Drop@(outer.GetContext()); } if (cr->IsDestroyed()) { return; } cr->Move(); }", "Drop@ at line"),
        ("own_released_by_callee", "static void Drop@(SyncContext& locks) { locks.Release(); }\nvoid Job(ptr<Server> server) { $FIND $LOCK { ScopedSyncContext own {}; Drop@(own.GetContext()); } if (cr->IsDestroyed()) { return; } cr->Move(); }", ""),
        ("outermost_released", "static void Free@() { SyncContext::GetOutermostOnThisThread()->Release(); }", ANY_SCOPE),
        ("released_by_object", "class Ring@ { public: explicit Ring@(SyncContext& locks) : _locks {locks} { } void Drop() { _locks.Release(); } SyncContext& _locks; };", ANY_SCOPE),
    ]),
    # The lock of the engine is one lock among others, which the scope that has taken it gives back
    "engine_lock": (LOCK_RULES, [
        ("of_other", "FO_SCRIPT_API void Job(ptr<Critter> self, ptr<Server> server, SyncContext& locks) { locks.LockSingleton(self->GetEntityLock()); server->SetValue(1); }", NO_GAME_LOCK),
        ("in_variable", "FO_SCRIPT_API void Job(ptr<Server> server, SyncContext& locks) { auto lock {server->GetEntityLock()}; locks.LockSingleton(lock); server->SetValue(1); }", ""),
        ("in_variable_assigned", "FO_SCRIPT_API void Job(ptr<Critter> self, ptr<Server> server, SyncContext& locks) { auto lock {server->GetEntityLock()}; for (int i = 0; i < 2; i++) { locks.LockSingleton(lock); server->SetValue(1); locks.UnlockSingleton(lock); lock = self->GetEntityLock(); } }", NO_GAME_LOCK),
        ("released", "FO_SCRIPT_API void Job(ptr<Server> server, SyncContext& locks) { locks.LockSingleton(server->GetEntityLock()); locks.Release(); server->SetValue(1); }", NO_GAME_LOCK),
        ("released_before", "FO_SCRIPT_API void Job(ptr<Server> server, SyncContext& locks) { locks.Release(); locks.LockSingleton(server->GetEntityLock()); server->SetValue(1); }", ""),
        ("released_by_callee", "static void Drop@(SyncContext& locks) { locks.Release(); }\nFO_SCRIPT_API void Job(ptr<Server> server, SyncContext& locks) { locks.LockSingleton(server->GetEntityLock()); Drop@(locks); server->SetValue(1); }", NO_GAME_LOCK),
        ("released_in_nested_scope", "FO_SCRIPT_API void Job(ptr<Server> server) { ScopedSyncContext own {}; own.GetContext().LockSingleton(server->GetEntityLock()); own.GetContext().Release(); server->SetValue(1); }", NO_GAME_LOCK),
        ("kept_outside_nested_scope", "FO_SCRIPT_API void Job(ptr<Server> server, SyncContext& locks) { locks.LockSingleton(server->GetEntityLock()); { ScopedSyncContext own {}; own.GetContext().Release(); } server->SetValue(1); }", ""),
    ]),
    # A virtual function may run any of its bodies, and one of them may say nothing about what it has got
    "bodies": (LOCK_RULES, [
        ("one_replaces_parameter", "class Rule@ { public: virtual void Lock(nptr<Critter> cr, SyncContext& locks) { locks.SyncEntity(cr.get()); } };\nclass Soft@ : public Rule@ { public: void Lock(nptr<Critter> cr, SyncContext& locks) override { cr = nullptr; } };\nvoid Job(ptr<Server> server, Rule@& rule, SyncContext& locks) { $FIND rule.Lock(cr, locks); if (cr->IsDestroyed()) { return; } cr->Move(); }", FOUND),
        ("every_one_locks", "class Rule@ { public: virtual void Lock(nptr<Critter> cr, SyncContext& locks) { locks.SyncEntity(cr.get()); } };\nclass Soft@ : public Rule@ { public: void Lock(nptr<Critter> cr, SyncContext& locks) override { locks.SyncEntity(cr.get()); } };\nvoid Job(ptr<Server> server, Rule@& rule, SyncContext& locks) { $FIND rule.Lock(cr, locks); if (cr->IsDestroyed()) { return; } cr->Move(); }", ""),
        ("one_replaces_and_one_cuts", "class Rule@ { public: virtual void Free(ptr<Item> item) { item = item->GetInner().dyn_cast<Item>().take_not_null(); } };\nclass Soft@ : public Rule@ { public: void Free(ptr<Item> item) override { ScopedSyncContext own {}; EnsureEntitySynced(item.get()); item->SetParent(nullptr); } };\nFO_SCRIPT_API void Job(ptr<Critter> self, Rule@& rule) { $ITEM rule.Free(item.take_not_null()); item->Use(); }", "what Free has left of its cover"),
    ]),
    # Whoever calls a virtual method goes by the marks of the one that it names, so the others keep them as well
    "marks": (LOCK_RULES | LIFE_RULES, [
        ("of_argument", "class Rule@ { public: virtual void Tell(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr) = 0; };\nclass Hard@ : public Rule@ { public: void Tell(ptr<Critter> cr) override { cr->Move(); } };\nvoid Job(ptr<Critter> cr, Rule@& rule) { Scripts(); rule.Tell(cr); }", "Hard@::Tell"),
        ("of_argument_asked", "class Rule@ { public: virtual void Tell(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr) = 0; };\nclass Hard@ : public Rule@ { public: void Tell(ptr<Critter> cr) override { if (!cr->IsDestroyed()) { cr->Move(); } } };\nvoid Job(ptr<Critter> cr, Rule@& rule) { Scripts(); rule.Tell(cr); }", ""),
        ("of_method", "class Rule@ : public ServerEntity { public: FO_LTA_ACCEPTS_DESTROYED virtual int Count() const { return 1; } };\nclass Hard@ : public Rule@ { public: int Count() const override { return GetCached(); } };\nint Job(ptr<Rule@> rule) { Scripts(); return rule->Count(); }", "Hard@::Count"),
        ("of_method_asked", "class Rule@ : public ServerEntity { public: FO_LTA_ACCEPTS_DESTROYED virtual int Count() const { return 1; } };\nclass Hard@ : public Rule@ { public: int Count() const override { return IsDestroyed() ? 0 : GetCached(); } };\nint Job(ptr<Rule@> rule) { Scripts(); return rule->Count(); }", ""),
        ("of_callback", "class Rule@ { public: virtual void Each(ptr<Server> server, FO_LTA_WORLD_LOCKED const function<void()>& step) { server->SyncWholeWorld(); step(); } };\nclass Hard@ : public Rule@ { public: void Each(ptr<Server> server, const function<void()>& step) override { step(); } };\nvoid Job(ptr<Server> server, Rule@& rule) { rule.Each(server, []() { }); }", "is not locked as a whole here"),
        ("of_callback_kept", "class Rule@ { public: virtual void Each(ptr<Server> server, FO_LTA_WORLD_LOCKED const function<void()>& step) { server->SyncWholeWorld(); step(); } };\nclass Hard@ : public Rule@ { public: void Each(ptr<Server> server, const function<void()>& step) override { server->SyncWholeWorld(); step(); } };\nvoid Job(ptr<Server> server, Rule@& rule) { rule.Each(server, []() { }); }", ""),
        ("of_base_of_base", "class Rule@ { public: virtual void Tell(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr) = 0; };\nclass Soft@ : public Rule@ { public: void Tell(ptr<Critter> cr) override { } };\nclass Hard@ : public Soft@ { public: void Tell(ptr<Critter> cr) override { cr->Move(); } };\nvoid Job(ptr<Critter> cr, Rule@& rule) { Scripts(); rule.Tell(cr); }", "Hard@::Tell"),
    ]),
    # A body that no file shows may do anything with what it gets, whatever the others of the same function do
    "unread": (REFUSED, [
        ("override", "class Rule@ { public: virtual void Go(nptr<Critter> cr) { } };\nclass Hard@ : public Rule@ { public: void Go(nptr<Critter> cr) override; };\nvoid Job(nptr<Critter> cr, Rule@& rule) { rule.Go(cr); }", "no proof can follow Hard@::Go, which"),
        ("own_body", "class Rule@ { public: virtual void Go(nptr<Critter> cr); };\nclass Hard@ : public Rule@ { public: void Go(nptr<Critter> cr) override { } };\nvoid Job(nptr<Critter> cr, Rule@& rule) { rule.Go(cr); }", "no proof can follow Rule@::Go, which"),
        ("pure", "class Rule@ { public: virtual void Go(nptr<Critter> cr) = 0; };\nclass Hard@ : public Rule@ { public: void Go(nptr<Critter> cr) override { } };\nvoid Job(nptr<Critter> cr, Rule@& rule) { rule.Go(cr); }", ""),
        ("plain_values", "class Rule@ { public: virtual int Count(int value) { return value; } };\nclass Hard@ : public Rule@ { public: int Count(int value) override; };\nvoid Job(Rule@& rule) { rule.Count(3); }", ""),
        ("result", "class Rule@ { public: virtual nptr<Critter> Pick(int id) { return nullptr; } };\nclass Hard@ : public Rule@ { public: nptr<Critter> Pick(int id) override; };\nvoid Job(Rule@& rule) { if (nptr<Critter> cr {rule.Pick(1)}) { cr->Move(); } }", "no proof can follow Hard@::Pick, which"),
        ("receiver", "class Part@ : public Entity { public: virtual void Drop() { } };\nclass Aide@ : public Part@ { public: void Drop() override; };\nvoid Job(ptr<Part@> part) { part->Drop(); }", "no proof can follow Aide@::Drop, which"),
        ("lock_scope", "class Rule@ { public: virtual void Go(SyncContext& locks) { } };\nclass Hard@ : public Rule@ { public: void Go(SyncContext& locks) override; };\nvoid Job(ptr<Critter> cr, Rule@& rule, SyncContext& locks) { rule.Go(locks); cr->Move(); }", "no proof can follow Hard@::Go, which"),
        ("callback", "class Rule@ { public: virtual void Go(FO_LTA_NO_SCRIPTS const function<void(nptr<Critter>)>& step) { } };\nclass Hard@ : public Rule@ { public: void Go(FO_LTA_NO_SCRIPTS const function<void(nptr<Critter>)>& step) override; };\nvoid Job(Rule@& rule) { rule.Go([](nptr<Critter> cr) { cr->Move(); }); }", "no proof can follow Hard@::Go, which"),
        ("function", "void Take@(nptr<Critter> cr);\nvoid Job(nptr<Critter> cr) { Take@(cr); }", "no proof can follow Take@, which"),
        ("method", "class Crate@ { public: void Put(ptr<Critter> cr); };\nvoid Job(Crate@& crate, ptr<Critter> cr) { crate.Put(cr); }", "no proof can follow Crate@::Put, which"),
        ("method_of_entity", "class Boat@ : public ServerEntity { public: void SetParent(nptr<ServerEntity> holder); };\nvoid Job(ptr<Boat@> boat) { boat->SetParent(nptr<ServerEntity> {}); }", "no proof can follow Boat@::SetParent, which"),
        ("function_without_entity", "int Count@(int value);\nvoid Job(ptr<Critter> cr) { Count@(cr->GetId()); }", ""),
    ]),
    # Whoever calls a virtual method through a class template has to know what every heir of its instances does
    "template_bases": (LOCK_RULES | REFUSED, [
        ("scripts", "$SHEET\n$GRID void Write(int index) override { Scripts(); } };\n$YARD\n$WRITE", "after scripts ran (Write)"),
        ("no_scripts", "$SHEET\n$GRID void Write(int index) override { _writes++; } int _writes {}; };\n$YARD\n$WRITE", ""),
        ("without_the_word_override", "$SHEET\n$GRID void Write(int index) { Scripts(); } };\n$YARD\n$WRITE", "after scripts ran (Write)"),
        ("class_between_them", "$SHEET\ntemplate<typename T> struct FO_LTA_ENTITY_STORAGE Middle@ : public Sheet@<T> { int Size {}; };\ntemplate<typename T> class FO_LTA_ENTITY_STORAGE Grid@ final : public Middle@<T> { public: void Write(int index) override { Scripts(); } };\n$YARD\n$WRITE", "after scripts ran (Write)"),
        ("heir_is_no_template", "$SHEET\nstruct FO_LTA_ENTITY_STORAGE Plain@ final : public Sheet@<int> { void Write(int index) override { Scripts(); } };\nclass Yard@ : public ServerEntity { public: Plain@ _grid {}; int _count {}; };\n$WRITE", "after scripts ran (Write)"),
        ("base_calls_itself", "template<typename T> struct FO_LTA_ENTITY_STORAGE Sheet@ { virtual ~Sheet@() = default; virtual void Write(int index) = 0; void Both(int index) { Write(index); Total++; } int Total {}; };\n$GRID void Write(int index) override { Scripts(); } };\n$YARD\nFO_SCRIPT_API void Job(ptr<Yard@> self) { self->_grid.Both(1); }", "after scripts ran (Write)"),
        ("other_overload", "template<typename T> struct FO_LTA_ENTITY_STORAGE Sheet@ { virtual ~Sheet@() = default; virtual void Write(int index) = 0; virtual void Write(int index, int count) = 0; };\n$GRID void Write(int index) override { } void Write(int index, int count) override { Scripts(); } };\n$YARD\n$WRITE", ""),
        ("lock_of_another_one", "$SHEET\n$GRID void Write(int index) override { _writes++; } int _writes {}; };\n$YARD\nFO_SCRIPT_API void Job(ptr<Critter> self, ptr<Yard@> other) { Sheet@<int>& sheet {other->_grid}; sheet.Write(1); }", "a script may call it without the lock of other"),
        ("base_is_the_argument", "struct FO_LTA_ENTITY_STORAGE Sheet@ { virtual ~Sheet@() = default; virtual void Write(int index) = 0; };\ntemplate<typename T> class FO_LTA_ENTITY_STORAGE Grid@ final : public T { public: void Write(int index) override { Scripts(); } };\nclass Yard@ : public ServerEntity { public: Grid@<Sheet@> _grid {}; };", "a method of a template whose base class is known to its instances only"),
    ]),
    # Nobody proves for a library that it holds the locks which a method declared by it needs
    "libraries": (LOCK_RULES, [
        ("override", "class Raft@ : public Listener<ptr<Critter>> { public: void OnCall(ptr<Critter> cr) override { if (!cr->IsDestroyed()) { cr->Move(); } } };", "a library may call it without the lock of cr"),
        ("override_checked", "class Raft@ : public Listener<ptr<Critter>> { public: void OnCall(ptr<Critter> cr) override { ValidateEntityAccess(cr.get()); cr->Move(); } };", ""),
        ("override_called_here_too", "class Raft@ : public Listener<ptr<Critter>> { public: void OnCall(ptr<Critter> cr) override { if (!cr->IsDestroyed()) { cr->Move(); } } };\nvoid Job(ptr<Server> server, Raft@& raft) { $FIND $LOCK raft.OnCall(cr.take_not_null()); }", "a library may call it without the lock of cr"),
        ("heir_of_override", "class Buoy@ : public Listener<ptr<Critter>> { public: void OnCall(ptr<Critter> cr) override { } };\nclass Raft@ : public Buoy@ { public: void OnCall(ptr<Critter> cr) override { if (!cr->IsDestroyed()) { cr->Move(); } } };", "a library may call it without the lock of cr"),
        ("override_in_template", "template<typename T> class Raft@ : public Listener<ptr<Critter>> { public: void OnCall(ptr<Critter> cr) override { if (!cr->IsDestroyed()) { cr->Move(); } } T _count {}; };", "a library may call it without the lock of cr"),
        ("template_base", "template<typename T> class Raft@ : public Critter, public Listener<T> { public: void OnCall(T value) override { Move(); } };", "a library may call it without the lock of the receiver"),
        ("own_override", "class Latch@ { public: virtual void OnCritter(ptr<Critter> cr) = 0; };\nclass Raft@ : public Latch@ { public: void OnCritter(ptr<Critter> cr) override { if (!cr->IsDestroyed()) { cr->Move(); } } };\nvoid Job(ptr<Server> server, Latch@& latch) { $FIND $LOCK latch.OnCritter(cr.take_not_null()); }", ""),
        ("own_override_uncovered", "class Latch@ { public: virtual void OnCritter(ptr<Critter> cr) = 0; };\nclass Raft@ : public Latch@ { public: void OnCritter(ptr<Critter> cr) override { if (!cr->IsDestroyed()) { cr->Move(); } } };\nvoid Job(ptr<Server> server, Latch@& latch) { $FIND latch.OnCritter(cr.take_not_null()); }", FOUND),
    ]),
    # Waiting for a lock gives other threads a turn, wherever it happens
    "callees": (LOCK_RULES, [
        ("yields", "static void Rest@(SyncContext& locks) { locks.YieldLocks(); }\nFO_SCRIPT_API void Job(ptr<Critter> self, SyncContext& locks) { EnsureEntitySynced(self.get()); $ITEM Rest@(locks); if (item->IsDestroyed()) { return; } item->Use(); }", "Rest@ at line"),
        ("waits_in_own_scope", "static void Wait@(nptr<Critter> other) { ScopedSyncContext locks {}; locks.Sync(other); }\nFO_SCRIPT_API void Job(ptr<Critter> self, nptr<Critter> other) { EnsureEntitySynced(self.get()); $ITEM Wait@(other); if (item->IsDestroyed()) { return; } item->Use(); }", "Wait@ at line"),
        ("waits_in_own_scope_held", "static void Wait@(nptr<Critter> other) { ScopedSyncContext locks {}; locks.Sync(other); }\nFO_SCRIPT_API void Job(ptr<Critter> self, nptr<Critter> other) { $ITEM EnsureEntitySynced(item.get()); Wait@(other); if (item->IsDestroyed()) { return; } item->Use(); }", ""),
        ("keeps_in_own_scope", "static void Keep@(ptr<Critter> cr) { ScopedSyncContext locks {}; EnsureEntitySynced(cr.get()); }\nFO_SCRIPT_API void Job(ptr<Critter> self) { Keep@(self); Scripts(); if (self->IsDestroyed()) { return; } self->Move(); }", "after scripts ran"),
        ("callback_locks", "static void Each@(ptr<Critter> cr, const function<void()>& step) { step(); }\nvoid Job(ptr<Critter> cr, nptr<Critter> other) { ScopedSyncContext locks {}; Each@(cr, [&]() { locks.Sync(other); }); }", "it belongs to the function that runs this callback"),
        ("callback_after_release", "static void Drop@(SyncContext& locks, FO_LTA_NO_SCRIPTS const function<void()>& step) { locks.Release(); step(); }\nFO_SCRIPT_API void Job(ptr<Critter> self, SyncContext& locks) { Drop@(locks, [&]() { if (!self->IsDestroyed()) { self->Move(); } }); }", "Drop@ at line"),
    ]),
    # The engine has one lock for all of its data, which is given back by hand
    "game_lock": (LOCK_RULES | REFUSED, [
        ("unlocked_by_lambda", "FO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccess(); auto finish {[&]() { server->UnlockForPropertyAccess(); }}; finish(); server->SetValue(1); }", NO_GAME_LOCK),
        ("unlocked_by_guard", "FO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccess(); { scope_exit unlock {[&]() { server->UnlockForPropertyAccess(); }}; server->SetValue(1); } server->SetValue(2); }", NO_GAME_LOCK),
        ("locked_until_guard", "FO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccess(); scope_exit unlock {[&]() { server->UnlockForPropertyAccess(); }}; server->SetValue(1); }", ""),
        ("locked_on_one_way", "FO_SCRIPT_API void Job(ptr<Server> server, SyncContext& locks, bool flag) { if (flag) { locks.LockSingleton(server->GetEntityLock()); } server->SetValue(1); }", NO_GAME_LOCK),
        ("const_function_writes", "class FO_LTA_ENTITY_STORAGE Pad@ { public: void Count() const { (*_hits.get())++; } unique_ptr<int> _hits {}; };\nclass FO_LTA_NEVER_DESTROYED FO_LTA_LOCKS_ITSELF Hall@ : public Entity { public: void LockForPropertyAccessShared(); void UnlockForPropertyAccessShared(); Pad@ _pad {}; };\nFO_SCRIPT_API void Job(ptr<Hall@> hall) { hall->LockForPropertyAccessShared(); scope_exit unlock {[&]() { hall->UnlockForPropertyAccessShared(); }}; hall->_pad.Count(); }", "it is only shared here"),
        ("const_function_reads", "class FO_LTA_ENTITY_STORAGE Pad@ { public: int Count() const { return *_hits.get(); } unique_ptr<int> _hits {}; };\nclass FO_LTA_NEVER_DESTROYED FO_LTA_LOCKS_ITSELF Hall@ : public Entity { public: void LockForPropertyAccessShared(); void UnlockForPropertyAccessShared(); Pad@ _pad {}; };\nFO_SCRIPT_API int Job(ptr<Hall@> hall) { hall->LockForPropertyAccessShared(); scope_exit unlock {[&]() { hall->UnlockForPropertyAccessShared(); }}; return hall->_pad.Count(); }", ""),
        ("const_cast", "class FO_LTA_ENTITY_STORAGE Pad@ { public: void Count() const { const_cast<int&>(_hits)++; } int _hits {}; };", "a field of an entity that is const no more"),
    ]),
    # Whoever gets a variable by reference may put another entity into it
    "outputs": (LOCK_RULES | LIFE_RULES, [
        ("by_reference", "static void Fill@(ptr<Server> server, nptr<Critter>& out) { out = server->FindCritter(1); }\nvoid Job(ptr<Server> server, ptr<Critter> mine) { nptr<Critter> cr {mine}; Fill@(server, cr); if (cr) { cr->Move(); } }", "a value that Fill@ assigned"),
        ("by_reference_checked", "static void Fill@(ptr<Server> server, nptr<Critter>& out) { out = server->FindCritter(1); if (!IsEntityAccessValid(out.get())) { out = nullptr; } }\nvoid Job(ptr<Server> server) { nptr<Critter> cr {}; Fill@(server, cr); if (cr) { cr->Move(); } }", ""),
        ("by_pointer", "static void Fill@(ptr<Server> server, nptr<Critter>* out) { *out = server->FindCritter(1); }\nvoid Job(ptr<Server> server, ptr<Critter> mine) { nptr<Critter> cr {mine}; Fill@(server, &cr); if (cr) { cr->Move(); } }", "a value that Fill@ assigned"),
        ("by_named_type", "using Out@ = nptr<Critter>&;\nstatic void Fill@(ptr<Server> server, Out@ out) { out = server->FindCritter(1); }\nvoid Job(ptr<Server> server, ptr<Critter> mine) { nptr<Critter> cr {mine}; Fill@(server, cr); if (cr) { cr->Move(); } }", "a value that Fill@ assigned"),
        ("by_forwarding_reference", "template<typename T> static void Fill@(ptr<Server> server, T&& out) { out = server->FindCritter(1); }\nvoid Job(ptr<Server> server, ptr<Critter> mine) { nptr<Critter> cr {mine}; Fill@(server, cr); if (cr) { cr->Move(); } }", "a value that Fill@ assigned"),
        ("empty_before", "static void Fill@(ptr<Critter> mine, nptr<Critter>& out) { out = mine; }\nvoid Job(ptr<Critter> mine) { nptr<Critter> cr {}; if (!cr) { Fill@(mine, cr); Scripts(); if (cr) { cr->Move(); } } }", "cr may be destroyed meanwhile"),
        ("holder_of_old_value", "static void Fill@(nptr<Critter> from, nptr<Critter>& out) { out = from; }\nvoid Job(ptr<Critter> mine, ptr<Critter> other) { nptr<Critter> cr {other}; ValidateEntityAccess(cr->GetMap().get()); Fill@(mine, cr); if (nptr<Map> map {cr->GetMap()}) { map->Update(); } }", "the holder of cr"),
    ]),
    # A parameter by value is a variable of the callee, so nothing that happens to it says anything about the argument
    "parameters": (LOCK_RULES, [
        ("replaced", "static void Set@(nptr<Critter> who, ptr<Critter> mine) { who = mine; }\nvoid Job(ptr<Server> server, ptr<Critter> mine) { $FIND Set@(cr, mine); cr->Move(); }", FOUND),
        ("replaced_in_lambda", "static void Set@(nptr<Critter> who, ptr<Critter> mine) { auto put {[&]() { who = mine; }}; put(); }\nvoid Job(ptr<Server> server, ptr<Critter> mine) { $FIND Set@(cr, mine); cr->Move(); }", FOUND),
        ("replaced_by_constructor", "struct Task@ { Task@(nptr<Critter> who, ptr<Critter> mine) { who = mine; } };\nvoid Job(ptr<Server> server, ptr<Critter> mine) { $FIND Task@ task {cr, mine}; cr->Move(); }", FOUND),
        ("replaced_and_checked", "static void Pick@(nptr<Critter> who, ptr<Server> server) { who = server->FindCritter(2); ValidateEntityAccess(who.get()); }\nvoid Job(ptr<Server> server) { $FIND Pick@(cr, server); cr->Move(); }", FOUND),
        ("replaced_and_asked", "static bool Ask@(nptr<Critter> who, ptr<Server> server) { who = server->FindCritter(2); return IsEntityAccessValid(who.get()); }\nvoid Job(ptr<Server> server) { $FIND if (Ask@(cr, server)) { cr->Move(); } }", FOUND),
        ("checked", "static void Pick@(nptr<Critter> who) { ValidateEntityAccess(who.get()); }\nvoid Job(ptr<Server> server) { $FIND Pick@(cr); cr->Move(); }", ""),
    ]),
    # What stands in the head of a statement runs, and a head with a statement of its own is mostly refused
    "heads": (LOCK_RULES | REFUSED, [
        ("if_statement", "void Job(ptr<Server> server) { if (nptr<Critter> cr {server->FindCritter(1)}; cr) { cr->Move(); } }", FOUND),
        ("if_second_name", "void Job(ptr<Server> server, ptr<Critter> cr, bool flag) { nptr<Critter> who {cr}; if (nptr<Critter>& name {who}; flag) { name = server->FindCritter(2); } if (who) { who->Move(); } }", FOUND),
        ("else_second_name", "void Job(ptr<Server> server, ptr<Critter> cr, bool flag) { nptr<Critter> who {cr}; if (nptr<Critter>& name {who}; flag) { } else { name = server->FindCritter(2); } if (who) { who->Move(); } }", FOUND),
        ("asked_second_name", "void Job(ptr<Server> server, ptr<Critter> cr) { nptr<Critter> who {cr}; if (nptr<Critter>& name {who}) { name = server->FindCritter(2); } if (who) { who->Move(); } }", FOUND),
        ("for_second_name", "void Job(ptr<Server> server, ptr<Critter> cr, bool flag) { nptr<Critter> who {cr}; for (nptr<Critter>& name {who}; flag; name = server->FindCritter(2)) { } if (who) { who->Move(); } }", FOUND),
        ("while_declaration", "void Job(ptr<Server> server) { while (nptr<Critter> cr {server->FindCritter(1)}) { cr->Move(); } }", FOUND),
        ("for_declaration", "void Job(ptr<Server> server) { for (int i = 0; nptr<Critter> cr {server->FindCritter(i)}; i++) { cr->Move(); } }", FOUND),
        ("switch_declaration", "void Job(ptr<Server> server) { $FIND switch (int value = cr->GetValue()) { case 1: { break; } default: { break; } } }", FOUND),
        ("switch_statement", "void Job(ptr<Critter> cr) { switch (int value = cr->GetValue(); value) { case 1: { break; } default: { break; } } }", "a switch with a statement of its own in the head"),
        ("range_statement", "void Job(ptr<Critter> cr) { int sum = 0; for (int value = cr->GetValue(); ptr<Item> item : cr->GetItems()) { sum += value; } }", "a loop over a range with a statement of its own in the head"),
    ]),
    # The compiler calls functions that nobody has written down
    "hidden": (LIFE_RULES | REFUSED, [
        ("begin", "struct Range@ { int* begin() const { Scripts(); return nullptr; } int* end() const { return nullptr; } };\nvoid Job(ptr<Critter> cr) { for (int value : Range@ {}) { } cr->Move(); }", "Range@::begin -> Scripts at line"),
        ("conversion_to_bool", "struct Flag@ { explicit operator bool() const { Scripts(); return true; } };\nvoid Job(ptr<Critter> cr, const Flag@& flag) { if (flag) { cr->Move(); } }", "Flag@::operator bool -> Scripts at line"),
        ("converting_constructor", "struct Text@ { Text@(int value) { Scripts(); } };\nstatic void Print@(Text@ text) { }\nvoid Job(ptr<Critter> cr) { Print@(1); cr->Move(); }", "Text@::Text@ -> Scripts at line"),
        ("assignment", "struct Sink@ { Sink@& operator=(int value) { Scripts(); return *this; } };\nvoid Job(ptr<Critter> cr, Sink@& sink) { sink = 1; cr->Move(); }", "Sink@::operator= -> Scripts at line"),
        ("index", "struct Table@ { int operator[](int index) { Scripts(); return index; } };\nvoid Job(ptr<Critter> cr, Table@& table) { int value {table[1]}; cr->Move(); }", "Table@::operator[] -> Scripts at line"),
        ("capture_initializer", "void Job(ptr<Critter> cr) { auto later {[count = LoudValue()]() { return count; }}; cr->Move(); }", "LoudValue -> Scripts at line"),
        ("capture_of_callback", "void Job() { auto later {[step = []() { Scripts(); }]() { step(); }}; }", "a callback that only the capture step names"),
        ("capture_of_named_callback", "void Job() { auto step {[]() { Scripts(); }}; auto later {[step = step]() { step(); }}; }", ""),
        ("static_initializer", "void Job(ptr<Critter> cr) { static const int once {LoudValue()}; cr->Move(); }", "LoudValue -> Scripts at line"),
        ("element_of_loop", "$MOVER\nvoid Job(vector<ptr<Critter>>& crowd) { for (Mover@ mover : crowd) { } }", "the constructor or conversion that makes mover of each element of a loop"),
        ("element_of_loop_copied", "$MOVER\nvoid Job(vector<Mover@>& movers) { for (Mover@ mover : movers) { } }", ""),
        # Where the compiler may call it without a trace in the code, scripts and locks are not allowed
        ("destructor", "struct Tail@ { ~Tail@() { Scripts(); } };", "Tail@::~Tail@ runs scripts"),
        ("destructor_with_mark", "struct Tail@ { FO_LTA_RUNS_SCRIPTS ~Tail@(); };\nvoid Job() { Tail@ tail {}; }", "Tail@::~Tail@ runs scripts"),
        ("destructor_unlocks", "class Guard@ { public: explicit Guard@(SyncContext& locks) : _locks {&locks} { } ~Guard@() { _locks->Release(); } SyncContext* _locks; };", "Guard@::~Guard@ changes who is locked"),
        ("destructor_quiet", "struct Tail@ { ~Tail@() { Count = 0; } int Count {}; };\nvoid Job(ptr<Critter> cr) { { Tail@ tail {}; } cr->Move(); }", ""),
        ("constructor_without_arguments", "struct Head@ { Head@() { Scripts(); } };\nstruct Body@ : Head@ { int Count {}; };", "Head@::Head@ runs scripts"),
        ("step_of_loop", "struct Steps@ { int operator*() const { return 0; } Steps@& operator++() { Scripts(); return *this; } bool operator!=(const Steps@& other) const { return true; } };\nstruct Range@ { Steps@ begin() const { return {}; } Steps@ end() const { return {}; } };\nvoid Job(ptr<Critter> cr) { for (int step : Range@ {}) { } cr->Move(); }", "Steps@::operator++ runs scripts"),
        ("step_of_loop_quiet", "struct Steps@ { int operator*() const { return 0; } Steps@& operator++() { return *this; } bool operator!=(const Steps@& other) const { return true; } };\nstruct Range@ { Steps@ begin() const { return {}; } Steps@ end() const { return {}; } };\nvoid Job(ptr<Critter> cr) { for (int step : Range@ {}) { } cr->Move(); }", ""),
        ("default_argument", "static void Take@(int value = LoudValue()) { }", "the initial value of Take@, parameter value runs scripts"),
        ("default_field", "struct Body@ { int Count@ {LoudValue()}; };", "the initial value of Count@ runs scripts"),
        ("reference_counting", "struct Part@ { void AddRef() const { } void Release() const { Scripts(); } };", "Part@::Release runs scripts (Part@::Release -> Scripts), but the compiler may call it"),
    ]),
    # A library finds some functions by itself for a class that it gets
    "found": (LOCK_RULES | LIFE_RULES | REFUSED, [
        ("order", "struct Order@ { bool operator()(int one, int two) const { Scripts(); return one < two; } };\nvoid Job(ptr<Critter> cr) { sorted_list<int, Order@> known {}; known.contains(1); cr->Move(); }", "Order@::operator() runs scripts (Order@::operator() -> Scripts), but a library may call it"),
        ("order_quiet", "struct Order@ { bool operator()(int one, int two) const { return one < two; } };\nvoid Job(ptr<Critter> cr) { sorted_list<int, Order@> known {}; known.contains(1); cr->Move(); }", ""),
        ("order_in_ban", "struct Order@ { bool operator()(int one, int two) const { WorldChangeBan ban {}; Scripts(); return one < two; } };\nvoid Job(ptr<Critter> cr) { sorted_list<int, Order@> known {}; known.contains(1); cr->Move(); }", ""),
        ("order_of_entities", "struct Order@ { bool operator()(ptr<Critter> one, ptr<Critter> two) const { return one->GetValue() < two->GetValue(); } };\nvoid Job() { sorted_list<int, Order@> known {}; known.contains(1); }", "Order@::operator() needs a lock for Entity::GetValue, but a library may call it"),
        ("order_from_template", "template<typename T> struct Order@ { bool operator()(ptr<T> one, ptr<T> two) const { return one->GetValue() < two->GetId(); } };\nvoid Job() { sorted_list<int, Order@<Critter>> known {}; known.contains(1); }", "only an instance of the template knows whose GetValue this is"),
        ("formatter", "class Guest@ : public ServerEntity { public: int _told {}; };\ntemplate<> struct formatter<Guest@> { int format(const Guest@& guest) const { return guest._told; } };\nvoid Job(ptr<Guest@> guest) { format(\"guest {}\", *guest); }", "formatter::format needs a lock for"),
        ("formatter_of_handle", "class Guest@ : public ServerEntity { public: int _told {}; };\ntemplate<> struct formatter<ptr<Guest@>> { int format(ptr<Guest@> guest) const { return guest->_told; } };\nvoid Job(ptr<Guest@> guest) { format(\"guest {}\", guest); }", "formatter::format needs a lock for"),
        ("formatter_of_constant", "class Guest@ : public ServerEntity { public: const int _number {}; };\ntemplate<> struct formatter<ptr<Guest@>> { int format(ptr<Guest@> guest) const { return guest->_number; } };\nvoid Job(ptr<Guest@> guest) { format(\"guest {}\", guest); }", ""),
        ("called_here", "struct Loud@ { void operator()() const { Scripts(); } };\nvoid Job(ptr<Critter> cr) { Loud@ loud {}; loud(); cr->Move(); }", "Loud@::operator() -> Scripts at line"),
        ("converted_value", "struct Count@ { Count@(int) { Scripts(); } };\nvoid Job() { boxed_value<Count@> made {1}; }", "Count@::Count@ runs scripts (Count@::Count@ -> Scripts), but a library may call it"),
        ("converted_value_quiet", "struct Count@ { Count@(int) { } Count@(int, int) { Scripts(); } };\nvoid Job() { boxed_value<Count@> made {1}; }", ""),
        ("converted_value_alone", "struct Count@ { Count@(int) { Scripts(); } };\nvoid Job() { single_value<Count@> made {1}; }", "Count@::Count@ runs scripts (Count@::Count@ -> Scripts), but a library may call it"),
        ("converted_value_in_list", "struct Count@ { Count@(int) { Scripts(); } };\nvoid Job(const boxed_value<Count@> first) { vector<boxed_value<Count@>> list {}; list.emplace_back(1); }", "Count@::Count@ runs scripts (Count@::Count@ -> Scripts), but a library may call it"),
        ("converted_value_in_list_copied", "struct Count@ { Count@(int) { Scripts(); } };\nvoid Job(const boxed_value<Count@> first) { vector<boxed_value<Count@>> list {}; list.emplace_back(first); }", ""),
        ("converted_value_of_factory", "struct Count@ { Count@(int) { Scripts(); } };\nvoid Job(const boxed_value<Count@> first) { auto made {make_unique<boxed_value<Count@>>(1)}; }", "Count@::Count@ runs scripts (Count@::Count@ -> Scripts), but a library may call it"),
        # Which constructor of an instance runs is known only from a body that names it
        ("constructor_of_instance_unseen", "template<typename T> struct Count@ { Count@(T) { } };\nvoid Job() { auto made {make_unique<Count@<int>>(1)}; }", "a constructor of Count@ that no body of make_unique shows"),
        ("constructor_of_class_unseen", "struct Count@ { Count@(int) { } };\nvoid Job() { auto made {make_unique<Count@>(1)}; }", ""),
        ("constructor_from_instance", "template<typename T> struct Base@ { Base@(T) { } };\nstruct Task@ : Base@<int> { using Base@<int>::Base@; };\nvoid Job() { Task@ task {1}; }", "a constructor that Task@ takes from an instance of a template"),
        ("constructor_from_instance_written_out", "template<typename T> struct Base@ { Base@(T) { } };\nstruct Task@ : Base@<int> { Task@(int count) : Base@<int> {count} { } };\nvoid Job() { Task@ task {1}; }", ""),
        ("comparison", "struct Key@ { bool operator==(const Key@& other) const { Scripts(); return true; } };", "Key@::operator== runs scripts"),
        ("comparison_of_entities", "struct Mine@ : Critter { };\nstatic bool operator<(const Mine@& one, const Mine@& two) { return one.GetValue() < two.GetValue(); }", "operator< needs a lock for Entity::GetValue, but a library may call it"),
        ("comparison_outside", "struct Key@ { int Value {}; };\nstatic bool operator<(const Key@& one, const Key@& two) { Scripts(); return true; }", "operator< runs scripts"),
        ("swap_outside", "struct Key@ { int Value {}; };\nstatic void swap(Key@& one, Key@& two) { Scripts(); }\nvoid Job() { sorted_list<Key@, int> known {}; known.contains({}); }", "swap runs scripts"),
    ]),
    # What a library keeps runs in the middle of any other code
    "between": (LIFE_RULES | REFUSED, [
        ("callback", "void Job() { set_callback([]() FO_DEFERRED { Scripts(); }); }", "when set_callback runs a callback that runs scripts"),
        ("callback_in_ban", "void Job() { set_callback([]() FO_DEFERRED { WorldChangeBan ban {}; Scripts(); }); }", "when set_callback runs a callback that runs scripts"),
        ("callback_quiet", "void Job() { set_callback([]() FO_DEFERRED { }); }", ""),
        ("callback_empty", "void Job() { set_callback({}); }", ""),
        ("callback_with_locks", "void Job(ptr<Server> server) { set_callback([server]() FO_DEFERRED { ScopedSyncContext locks {}; server->SyncWholeWorld(); }); }", "when set_callback runs a callback that takes or gives away locks"),
        ("callback_by_name", "static void Step@() { Scripts(); }\nvoid Job() { set_callback(Step@); }", "when set_callback runs a callback that runs scripts"),
        ("callback_of_others", "void Keep@(function<void()> done) { set_callback(std::move(done)); }", "when set_callback runs a callback that nobody here knows"),
        # A container asks for its order at every use, and calls nothing that is in it
        ("order_by_name", "static bool Less@(int one, int two) { Scripts(); return one < two; }\nvoid Job() { set<int, bool (*)(int, int)> sorted {Less@}; }", "when set runs a callback that runs scripts"),
        ("order_by_name_quiet", "static bool Less@(int one, int two) { return one < two; }\nvoid Job() { set<int, bool (*)(int, int)> sorted {Less@}; }", ""),
        ("order_by_name_in_function_object", "static bool Less@(int one, int two) { Scripts(); return one < two; }\nvoid Job() { set<int, function<bool(int, int)>> sorted {Less@}; }", "when set runs a callback that runs scripts"),
        ("order_by_name_for_factory", "static bool Less@(int one, int two) { Scripts(); return one < two; }\nvoid Job() { auto sorted {make_unique<set<int, bool (*)(int, int)>>(Less@)}; }", "when make_unique runs a callback that runs scripts"),
        ("order_by_name_for_list", "static bool Less@(int one, int two) { Scripts(); return one < two; }\nvoid Job() { vector<set<int, bool (*)(int, int)>> all {}; all.emplace_back(Less@); }", "when emplace_back runs a callback that runs scripts"),
        ("order_by_name_for_list_quiet", "static bool Less@(int one, int two) { return one < two; }\nvoid Job() { vector<set<int, bool (*)(int, int)>> all {}; all.emplace_back(Less@); }", ""),
        ("order_by_name_in_field", "static bool Less@(int one, int two) { Scripts(); return one < two; }\nstruct Desk@ { set<int, bool (*)(int, int)> Sorted {Less@}; };", "when set runs a callback that runs scripts"),
        ("order_by_name_in_field_quiet", "static bool Less@(int one, int two) { return one < two; }\nstruct Desk@ { set<int, bool (*)(int, int)> Sorted {Less@}; };", ""),
        ("order_by_name_in_place", "static bool Less@(int one, int two) { Scripts(); return one < two; }\nvoid Job() { optional<set<int, bool (*)(int, int)>> sorted {in_place_t {}, Less@}; }", "when optional runs a callback that runs scripts"),
        ("order_by_name_in_place_quiet", "static bool Less@(int one, int two) { return one < two; }\nvoid Job() { optional<set<int, bool (*)(int, int)>> sorted {in_place_t {}, Less@}; }", ""),
        ("handlers_for_list", "void Job(const set<function<void()>, bool (*)(int, int)>& steps) { vector<set<function<void()>, bool (*)(int, int)>> all {}; all.emplace_back(steps); }", ""),
        ("order_of_others", "void Job(bool (*order)(int, int)) { set<int, bool (*)(int, int)> sorted {order}; }", "when set runs a callback that nobody here knows"),
        ("order_of_copy", "void Job(const set<int, bool (*)(int, int)>& other) { set<int, bool (*)(int, int)> sorted {other}; }", ""),
        ("elements_by_name", "static void Step@() { Scripts(); }\nstatic bool Less@(void (*one)(), void (*two)()) { return false; }\nvoid Job() { set<void (*)(), bool (*)(void (*)(), void (*)())> steps {{&Step@}, Less@}; }", ""),
        ("deleter", "void Job(ptr<Critter> cr) { auto held {make_unique_del_ptr(cr.get(), [](Critter* who) { Scripts(); })}; }", "when make_unique_del_ptr runs a callback that runs scripts"),
        ("job", "void Job() { run_thread([]() FO_DEFERRED { Scripts(); }); }", ""),
        # What came before is called in the middle of other code as well, and whoever put it there has answered for it
        ("chained", "void Job() { FO_LTA_NO_SCRIPTS auto previous {get_callback()}; set_callback([previous]() FO_DEFERRED { if (previous) { previous(); } }); }", ""),
        ("chained_unknown", "void Job() { auto previous {get_callback()}; set_callback([previous]() FO_DEFERRED { if (previous) { previous(); } }); }", "when set_callback runs a callback that runs scripts"),
        ("given_to_function_object", "class Timer@ { public: void Later() { _delay([]() FO_DEFERRED { Scripts(); }); } FO_LTA_NO_SCRIPTS function<void(function<void()>)> _delay {}; };", ""),
    ]),
    # The same calls may be what uses the entity
    "hidden_uses": (LOCK_RULES, [
        ("implicit_copy", "void Job(ptr<Server> server) { $FIND Properties copy {cr->_props}; }", FOUND),
        ("inherited_constructor", "struct Base@ { Base@(nptr<Critter> cr) { cr->Move(); } };\nstruct Task@ : Base@ { using Base@::Base@; };\nvoid Job(ptr<Server> server) { $FIND Task@ task {cr}; }", FOUND),
        ("operator_of_entity", "static bool operator<(const Critter& left, const Item& right) { return left.GetValue() < right.GetValue(); }\nbool Job(ptr<Server> server, ptr<Item> item) { nptr<Critter> cr {server->FindCritter(1)}; return *cr.get() < *item; }", FOUND),
        ("element_built_in_place", "struct Task@ { Task@(nptr<Critter> cr) { cr->Move(); } };\nvoid Job(ptr<Server> server) { $FIND vector<Task@> all {}; all.emplace_back(cr); }", FOUND),
        ("element_built_in_place_quiet", "struct Task@ { Task@(nptr<Critter> cr) { cr->Move(); } };\nvoid Job(ptr<Server> server) { $FIND $LOCK vector<Task@> all {}; all.emplace_back(cr); }", ""),
    ]),
    # A conversion reads the object that it stands behind, like any other method
    "conversions": (LOCK_RULES | LIFE_RULES, [
        ("of_data", "class FO_LTA_ENTITY_STORAGE Meter@ { public: operator int() const { return _value; } int _value {}; };\nclass Zone@ : public ServerEntity { public: Meter@ _meter {}; };\nvoid Job(ptr<Server> server) { $ZONE int value = zone->_meter; }", FOUND_ANY),
        ("of_data_held", "class FO_LTA_ENTITY_STORAGE Meter@ { public: operator int() const { return _value; } int _value {}; };\nclass Zone@ : public ServerEntity { public: Meter@ _meter {}; };\nvoid Job(ptr<Server> server) { $ZONE $ENTER int value = zone->_meter; }", ""),
        ("of_data_asked", "class FO_LTA_ENTITY_STORAGE Meter@ { public: explicit operator bool() const { return _value != 0; } int _value {}; };\nclass Zone@ : public ServerEntity { public: Meter@ _meter {}; };\nvoid Job(ptr<Server> server) { $ZONE if (zone->_meter) { return; } }", FOUND_ANY),
        ("of_data_in_getter", "class FO_LTA_ENTITY_STORAGE Meter@ { public: operator int() const { return _value; } int _value {}; };\nclass Zone@ : public ServerEntity { public: int Total() const { return _meter; } Meter@ _meter {}; };\nvoid Job(ptr<Server> server) { $ZONE zone->Total(); }", FOUND_ANY),
        ("of_entity", "class Zone@ : public ServerEntity { public: operator int() const { return _count; } int _count {}; };\nvoid Job(ptr<Server> server) { $ZONE int value = *zone.get(); }", FOUND_ANY),
        ("of_entity_after_scripts", "class Zone@ : public ServerEntity { public: operator int() const { return _count; } int _count {}; };\nint Job(ptr<Zone@> zone) { Scripts(); return *zone; }", "zone may be destroyed meanwhile"),
    ]),
    # Braces show only what the source writes, not what the compiler makes of a value for the place that gets it
    "braces": (LOCK_RULES | LIFE_RULES | REFUSED, [
        ("field", "$MOVER\n$ROW\nvoid Job(ptr<Server> server) { $FIND Row@ row {cr.take_not_null(), 1}; }", FOUND),
        ("field_held", "$MOVER\n$ROW\nvoid Job(ptr<Server> server) { $FIND $LOCK Row@ row {cr.take_not_null(), 1}; }", ""),
        ("field_with_name", "$MOVER\n$ROW\nvoid Job(ptr<Server> server) { $FIND Row@ row {.First {cr.take_not_null()}, .Count = 1}; }", FOUND),
        ("field_of_inner_record", "$MOVER\n$ROW\nstruct Page@ { Row@ Top; int Count {}; };\nvoid Job(ptr<Server> server) { $FIND Page@ page {{cr.take_not_null(), 1}, 2}; }", FOUND),
        ("field_of_new_object", "$MOVER\n$ROW\nvoid Job(ptr<Server> server) { $FIND auto row {make_unique<Row@>(cr.take_not_null(), 1)}; }", FOUND),
        ("base", "$MOVER\nstruct Row@ : Mover@ { int Count {}; };\nvoid Job(ptr<Server> server) { $FIND Row@ row {{cr.take_not_null()}, 1}; }", FOUND),
        ("element", "$MOVER\nvoid Job(ptr<Server> server) { $FIND Mover@ movers[1] {cr.take_not_null()}; }", FOUND),
        ("argument", "$MOVER\n$ROW\nstatic void Take@(const Row@& row) { }\nvoid Job(ptr<Server> server) { $FIND Take@({cr.take_not_null(), 1}); }", FOUND),
        ("result", "$MOVER\n$ROW\nstatic Row@ Make@(ptr<Critter> cr) { return {cr, 1}; }\nvoid Job(ptr<Server> server) { $FIND Make@(cr.take_not_null()); }", FOUND),
        ("capture", "$MOVER\n$ROW\nvoid Job(ptr<Server> server) { $FIND auto keep {[row = Row@ {cr.take_not_null(), 1}]() { }}; }", FOUND),
        ("conversion", "$KEY\nvoid Job(ptr<Critter> cr, const Key@& key) { int value {key}; cr->Move(); }", "Key@::operator int -> Scripts at line"),
        ("conversion_for_field", "$KEY\nstruct Row@ { int First; int Count {}; };\nvoid Job(ptr<Critter> cr, const Key@& key) { Row@ row {key, 1}; cr->Move(); }", "Key@::operator int -> Scripts at line"),
        ("conversion_of_base", "$KEY\nstruct Lock@ : Key@ { };\nvoid Job(ptr<Critter> cr, const Lock@& key) { int value {key}; cr->Move(); }", "Key@::operator int -> Scripts at line"),
        ("conversion_of_class_template", "template<typename T> struct Held@ { operator int() const { return 1; } T Value {}; };\nvoid Job(const Held@<int>& held) { int value {held}; }", "a conversion of Held@, a class template, that braces call"),
        ("value_in_template", "template<typename T> struct Held@ { operator int() const { return 1; } T Value {}; };\ntemplate<typename T> static int Ask@(T value) { auto held {Held@<T> {value}}; return held.Value; }\nint Job(int start) { return Ask@(start); }", ""),
        ("data", "$CELL\nvoid Job(ptr<Server> server) { $ZONE Cell@ copy {zone->_cell}; }", FOUND_ANY),
        ("data_for_field", "$CELL\nstruct Row@ { Cell@ First; int Count {}; };\nvoid Job(ptr<Server> server) { $ZONE Row@ row {zone->_cell, 1}; }", FOUND_ANY),
        ("data_for_capture", "$CELL\nvoid Job(ptr<Server> server) { $ZONE auto keep {[cell {zone->_cell}]() { return cell.Count; }}; }", FOUND_ANY),
        ("data_named", "$CELL\nstruct Row@ { const Cell@& First; int Count {}; };\nvoid Job(ptr<Server> server) { $ZONE const auto& cell {zone->_cell}; Row@ row {zone->_cell, 1}; }", ""),
        ("data_with_own_way_to_copy", "struct FO_LTA_ENTITY_STORAGE Cell@ { Cell@() { } Cell@(const Cell@& other) : Count {other.Count} { } int Count {}; };\nclass Zone@ : public ServerEntity { public: Cell@ _cell {}; };\nstruct Row@ { Cell@ First; int Count {}; };\nvoid Job(ptr<Server> server) { $ZONE Row@ row {zone->_cell, 1}; }", FOUND_ANY),
        ("same_class", "struct Note@ { int Count {}; int Kind {}; };\nvoid Job(ptr<Critter> cr) { Note@ note {cr->GetId(), 1}; Note@ copy {note}; const auto& same {copy}; cr->Move(); }", ""),
        # Then one value more or less moves all others to other fields
        ("inner_pair_left_out", "$MOVER\n$ROW\nstruct Page@ { Row@ Top; int Count {}; };\nvoid Job(ptr<Critter> cr) { Page@ page {cr, 1, 2}; }", "braces that leave out the inner pair for one of the fields"),
        ("inner_pair_left_out_of_numbers", "struct Point@ { int X {}; int Y {}; };\nstruct Line@ { Point@ From; Point@ To; };\nvoid Job(int start) { Line@ line {start, 2, 3, 4}; }", ""),
    ]),
    # Nobody has read what a library does with a whole object, but it reads all data in it and may replace them
    "whole": (LOCK_RULES | LIFE_RULES, [
        ("swapped", "$CELL\nvoid Job(ptr<Server> server) { $ZONE Cell@ other {}; swap(zone->_cell, other); }", FOUND_ANY),
        ("swapped_held", "$CELL\nvoid Job(ptr<Server> server) { $ZONE $ENTER Cell@ other {}; swap(zone->_cell, other); }", ""),
        ("swapped_after_scripts", "$CELL\nvoid Job(ptr<Zone@> zone) { Cell@ other {}; Scripts(); swap(other, zone->_cell); }", "zone may be destroyed meanwhile"),
        ("exchanged", "$CELL\nvoid Job(ptr<Server> server) { $ZONE exchange(zone->_cell, Cell@ {}); }", FOUND_ANY),
        ("in_optional", "$CELL\nvoid Job(ptr<Server> server) { $ZONE optional<Cell@> copy {zone->_cell}; }", FOUND_ANY),
        ("in_new_object", "$CELL\nvoid Job(ptr<Server> server) { $ZONE auto copy {make_unique<Cell@>(zone->_cell)}; }", FOUND_ANY),
        ("in_list", "$CELL\nvoid Job(ptr<Server> server) { $ZONE vector<Cell@> all {}; all.emplace_back(zone->_cell); }", FOUND_ANY),
        ("as_key", "$CELL\nbool Job(ptr<Server> server, const sorted_list<Cell@, int>& all) { nptr<Zone@> zone {server->FindEntity(1).dyn_cast<Zone@>()}; return zone && all.contains(zone->_cell); }", FOUND_ANY),
        ("as_key_held", "$CELL\nvoid Job(ptr<Server> server, const sorted_list<Cell@, int>& all) { $ZONE $ENTER if (all.contains(zone->_cell)) { return; } }", ""),
        ("read_as_bytes", "$CELL\nvoid Job(ptr<Server> server) { $ZONE Cell@ copy {}; copy_bytes(&copy, &zone->_cell, 8); }", FOUND_ANY),
        ("written_as_bytes", "$CELL\nvoid Job(ptr<Server> server) { $ZONE Cell@ copy {}; copy_bytes(&zone->_cell, &copy, 8); }", FOUND_ANY),
        ("read_as_bytes_held", "$CELL\nvoid Job(ptr<Server> server) { $ZONE $ENTER Cell@ copy {}; copy_bytes(&copy, &zone->_cell, 8); }", ""),
        ("only_named", "$CELL\nvoid Job(ptr<Server> server) { $ZONE auto* place = &zone->_cell; auto&& same {std::move(zone->_cell)}; }", ""),
        ("of_nobody", "$CELL\nvoid Job(int start) { Cell@ one {start, 1}; Cell@ two {}; swap(one, two); optional<Cell@> copy {one}; }", ""),
    ]),
    # A copy of data is no part of the entity any more, but what it names is an entity still
    "copies": (LOCK_RULES, [
        ("used_after_lock", "$CELL\nvoid Job(ptr<Server> server) { $ZONE Cell@ copy {}; { $ENTER copy = zone->_cell; } copy.Count++; }", ""),
        ("made_by_function", "$CELL\nstatic Cell@ Take@(ptr<Zone@> zone) { ScopedSyncContext locks {}; locks.Sync(zone.get()); if (zone->IsDestroyed()) { return Cell@ {}; } return zone->_cell; }\nvoid Job(ptr<Server> server) { $ZONE Cell@ copy {Take@(zone.take_not_null())}; copy.Count++; }", ""),
        ("without_name", "$CELL\nstatic Cell@ Take@(ptr<Zone@> zone) { ScopedSyncContext locks {}; locks.Sync(zone.get()); if (zone->IsDestroyed()) { return Cell@ {}; } return zone->_cell; }\nint Job(ptr<Zone@> zone) { return Take@(zone).Count; }", ""),
        ("captured", "$CELL\nvoid Job(ptr<Zone@> zone) { Post([cell = zone->_cell]() FO_DEFERRED { if (cell.Count > 0) { return; } }); }", ""),
        ("made_without_lock", "$CELL\nvoid Job(ptr<Server> server) { $ZONE Cell@ copy {}; copy = zone->_cell; copy.Count++; }", FOUND_ANY),
        ("of_element_after_lock", "$CELLS\nvoid Job(ptr<Server> server) { $ZONE Cell@ copy {}; { $ENTER copy = zone->Get(1); } copy.Count++; }", ""),
        ("of_element_without_lock", "$CELLS\nvoid Job(ptr<Server> server) { $ZONE Cell@ copy {zone->Get(1)}; copy.Count++; }", FOUND_ANY),
        ("made_by_other_name", "$CELL\nvoid Job(ptr<Server> server) { $ZONE Cell@ copy {}; Cell@& cell {zone->_cell}; copy = cell; copy.Count++; }", FOUND_ANY),
        ("names_of_parts", "struct FO_LTA_ENTITY_STORAGE Dot@ { int Count {}; };\nstruct FO_LTA_ENTITY_STORAGE Cell@ { Dot@ First {}; Dot@ Second {}; };\nclass Zone@ : public ServerEntity { public: Cell@ _cell {}; };\nvoid Job(ptr<Server> server) { $ZONE auto& [first, second] {zone->_cell}; first.Count++; }", FOUND_ANY),
        ("no_copy", "$CELL\nint Job(ptr<Server> server) { nptr<Zone@> zone {server->FindEntity(1).dyn_cast<Zone@>()}; if (!zone) { return 0; } nptr<Cell@> cell {}; { ScopedSyncContext locks {}; locks.Sync(zone.get()); cell = &zone->_cell; } return cell->Count; }", NESTED),
        ("names_entity", "struct FO_LTA_ENTITY_STORAGE Cell@ { nptr<Critter> Who {}; int Kind {}; };\nclass Zone@ : public ServerEntity { public: Cell@ _cell {}; };\nvoid Job(ptr<Server> server) { $ZONE $ENTER Cell@ copy {zone->_cell}; if (copy.Who) { copy.Who->Move(); } }", "field Who"),
        ("names_covered_entity", "struct FO_LTA_ENTITY_STORAGE Cell@ { FO_LTA_PROVIDES_COVER nptr<Critter> Who {}; int Kind {}; };\nclass Zone@ : public ServerEntity { public: Cell@ _cell {}; };\nstatic void Go@(const Cell@& cell) { if (cell.Who) { cell.Who->Move(); } }\nvoid Job(ptr<Server> server) { $ZONE $ENTER Cell@ copy {zone->_cell}; Go@(copy); }", ""),
        ("names_covered_entity_after_lock", "struct FO_LTA_ENTITY_STORAGE Cell@ { FO_LTA_PROVIDES_COVER nptr<Critter> Who {}; int Kind {}; };\nclass Zone@ : public ServerEntity { public: Cell@ _cell {}; };\nstatic void Go@(const Cell@& cell) { if (cell.Who) { cell.Who->Move(); } }\nvoid Job(ptr<Server> server) { $ZONE Cell@ copy {}; { $ENTER copy = zone->_cell; } Go@(copy); }", NESTED),
    ]),
    # A constructor runs where its object is made, whoever makes it
    "factories": (LOCK_RULES, [
        ("made_by_new", "struct Task@ { explicit Task@(nptr<Critter> cr) { cr->Move(); } };\nvoid Job(ptr<Server> server) { $FIND Task@* made {new Task@ {cr}}; delete made; }", FOUND),
        ("made_by_factory", "struct Task@ { explicit Task@(nptr<Critter> cr) { cr->Move(); } };\nvoid Job(ptr<Server> server) { $FIND auto made {make_unique<Task@>(cr)}; }", FOUND),
        ("made_by_factory_held", "struct Task@ { explicit Task@(nptr<Critter> cr) { cr->Move(); } };\nvoid Job(ptr<Server> server) { $FIND $LOCK auto made {make_unique<Task@>(cr)}; }", ""),
        ("made_by_template", "struct Task@ { explicit Task@(nptr<Critter> cr) { cr->Move(); } };\ntemplate<typename T, typename A> static void Build@(A from) { T made {from}; }\nvoid Job(ptr<Server> server) { $FIND Build@<Task@>(cr); }", FOUND),
        ("made_by_raw_factory", "struct Task@ { explicit Task@(nptr<Critter> cr) { cr->Move(); } };\nvoid Job(ptr<Server> server) { $FIND auto made {make_raw<Task@>(cr)}; }", FOUND),
        ("virtual_method_of_base", "class Base@ { public: explicit Base@(nptr<Critter> cr) { Go(cr); } virtual void Go(nptr<Critter> cr) { } };\nclass Task@ : public Base@ { public: explicit Task@(nptr<Critter> cr) : Base@ {cr} { } void Go(nptr<Critter> cr) override { cr->Move(); } };\nvoid Job(ptr<Server> server) { $FIND Task@ task {cr}; }", FOUND),
        ("found_by_itself", "class Shown@ : public Critter { public: explicit Shown@(ptr<Server> server) { server->RegisterCritter(this); } };\nvoid Job(ptr<Server> server) { make_refcounted<Shown@>(server); }", "this is used by Server::RegisterCritter, but it is not locked yet"),
        ("found_in_registry", "class Registry@ { public: void Add(ptr<Critter> cr) { scoped_lock locker {_locker}; _last = cr; } mutex _locker {}; nptr<Critter> _last FO_TSA_GUARDED_BY(_locker) {}; };\nvoid Job(Registry@& registry) { ptr<Critter> cr {make_refcounted<Critter>()}; registry.Add(cr); }", "cr is used by Registry@::Add, but it is not locked yet"),
        ("made_and_locked_by_function", "static ptr<Critter> Make@(ptr<Server> server) { ptr<Critter> cr {make_refcounted<Critter>()}; EnsureFreshEntitySynced(cr.get()); server->RegisterCritter(cr); return cr; }\nvoid Job(ptr<Server> server) { Make@(server)->Move(); }", ""),
        # A function of the project is not the library function whose name it has
        ("named_like_cast", "struct Near@ { static nptr<Critter> cast(ptr<Critter> cr, ptr<Server> server) { return server->FindCritter(1); } };\nvoid Job(ptr<Server> server, ptr<Critter> mine) { Near@::cast(mine, server)->Move(); }", "the result of Near@::cast()"),
        ("named_like_getter", "class Host@ : public ServerEntity { public: nptr<Critter> get(ptr<Server> server) const { return server->FindCritter(1); } };\nvoid Job(ptr<Server> server, ptr<Host@> host) { host->get(server)->Move(); }", "the result of Host@::get()"),
    ]),
    # A template is read as the instance that a call uses
    "templates": (LOCK_RULES | REFUSED, [
        ("class_of_entities", "template<typename T> struct Box@ { void Go(nptr<T> who) { who->Move(); } };\nvoid Job(ptr<Server> server) { $FIND Box@<Critter> box {}; box.Go(cr); }", FOUND),
        ("class_of_entities_held", "template<typename T> struct Box@ { void Go(nptr<T> who) { who->Move(); } };\nvoid Job(ptr<Server> server) { $FIND $LOCK Box@<Critter> box {}; box.Go(cr); }", ""),
        ("base_knows_heir", "template<typename T> struct Base@ { void Go(nptr<Critter> who) { static_cast<T*>(this)->Do(who); } };\nstruct Heir@ : Base@<Heir@> { void Do(nptr<Critter> who) { who->Move(); } };\nvoid Job(ptr<Server> server) { $FIND Heir@ heir {}; heir.Go(cr); }", FOUND),
        ("special_class", "template<typename T> struct Traits@ { static void Go(nptr<T> who) { } };\ntemplate<> struct Traits@<Critter> { static void Go(nptr<Critter> who) { who->Move(); } };\nvoid Job(ptr<Server> server) { $FIND Traits@<Critter>::Go(cr); }", FOUND),
        ("chosen_by_requirement", "template<typename T> requires(sizeof(T) == 4) static void Peek@(nptr<Critter> who, T number) { who->GetValue(); }\ntemplate<typename T> requires(sizeof(T) != 4) static void Peek@(nptr<Critter> who, T number) { }\nvoid Job(ptr<Server> server) { $FIND Peek@(cr, 1); }", FOUND),
        ("requirement_in_body", "template<typename T> static void Go@(nptr<T> who) { if constexpr (requires { who->Move(); }) { who->Move(); } }\nvoid Job(ptr<Server> server) { $FIND Go@(cr); }", FOUND),
        ("pack", "template<typename... A> static void Both@(A... args) { [](int steps, nptr<Critter> who) { who->Move(); }(args...); }\nvoid Job(ptr<Server> server) { $FIND Both@(5, cr); }", FOUND),
        # Here nobody says for which type the code is meant
        ("open_call_with_entity", "template<typename T> class Sink@ { public: virtual void Show(ptr<Critter> cr) { T sink {}; sink.Take(cr); } };", "only an instance of the template knows what Take does with an entity"),
        ("object_of_lambda", "class Stop@ { public: explicit Stop@(function<void()> job) : _job {job} { } function<void()> _job; };\ntemplate<typename T> class Observer@ { public: virtual Stop@ Add(T value) { return Stop@([value]() FO_DEFERRED { Scripts(); }); } };", ""),
        ("destructor", "template<typename T> struct Last@ { ~Last@() { _who->Move(); } nptr<T> _who {}; };", "only an instance of the template knows whose Move this is"),
        ("generic_lambda", "template<typename F> static void Each@(ptr<Server> server, F&& step) { $FIND step(cr); }\nvoid Job(ptr<Server> server) { Each@(server, [](auto who) { who->Move(); }); }", "only an instance of the template knows whose Move this is"),
        ("lambda_in_variable", "template<typename T> inline constexpr auto Move@ = [](T* who) { };\nvoid Job() { Move@<Critter>(nullptr); }", "an instance of operator(), whose template is not found"),
        ("value_of_field", "template<typename T> struct Slot@ { int Count@ {[]() { return T {}.Size(); }()}; };", "a value that only an instance of a template knows: Count@"),
    ]),
    # Whoever has a pointer to a function calls it when no caller is to be seen
    "by_name": (LOCK_RULES, [
        ("table", "static void Step@(ptr<Critter> cr) { cr->Move(); }\nstatic void (*const Table@)(ptr<Critter>) {Step@};", "whoever holds a pointer to this function may call it without the lock of cr"),
        ("table_that_needs_no_lock", "static int Ask@(ptr<Critter> cr) { return cr->GetId(); }\nstatic int (*const Table@)(ptr<Critter>) {Ask@};", ""),
        ("value_of_field", "struct Host@ { static void Step(ptr<Critter> cr) { cr->Move(); } void (*Run)(ptr<Critter>) {&Host@::Step}; };", "whoever holds a pointer to this function"),
        ("template_argument_of_function", "static void Step@(ptr<Critter> cr) { cr->Move(); }\ntemplate<void (*Run)(ptr<Critter>)> static void Through@(int value) { }\nvoid Job() { Through@<&Step@>(1); }", "whoever holds a pointer to this function"),
        ("method", "struct Walker@ { void Go(ptr<Critter> cr) { cr->Move(); } };\nvoid Job(Walker@& walker, ptr<Critter> mine) { void (Walker@::*call)(ptr<Critter>) {&Walker@::Go}; (walker.*call)(mine); }", "whoever holds a pointer to this function"),
        ("method_of_entity", "class Host@ : public ServerEntity { public: void Turn() { _turns++; } int _turns {}; };\nvoid Job(ptr<Host@> host) { void (Host@::*call)() {&Host@::Turn}; (host.get()->*call)(); }", "without the lock of the receiver"),
        ("holder", "static void Step@(ptr<Item> item) { nptr<Critter> cr {item->GetParent().dyn_cast<Critter>()}; if (cr) { cr->Move(); } }\nstatic void (*const Table@)(ptr<Item>) {Step@};", "without the lock of the holder of item"),
        ("game_lock", "static void Step@(ptr<Server> server) { server->SetValue(1); }\nstatic void (*const Table@)(ptr<Server>) {Step@};", NO_GAME_LOCK),
        ("whole_world", "FO_LTA_WORLD_LOCKED static void Step@(ptr<Server> server) { $FIND if (!cr->IsDestroyed()) { cr->Move(); } }\nstatic void (*const Table@)(ptr<Server>) {Step@};", "it relies on a lock of the whole world"),
    ]),
    # What a callback gets is what the function that runs it has at hand
    "given": (LOCK_RULES, [
        ("by_template", "template<typename F> static void Each@(ptr<Server> server, F&& step) { $FIND step(cr); }\nvoid Job(ptr<Server> server) { Each@(server, [](nptr<Critter> who) { who->Move(); }); }", "what Each@ passes"),
        ("by_template_covered", "template<typename F> static void Each@(ptr<Critter> cr, F&& step) { step(cr); }\nvoid Job(ptr<Critter> mine) { Each@(mine, [](nptr<Critter> who) { who->Move(); }); }", ""),
        ("by_function_pointer", "static void Each@(ptr<Server> server, void (*step)(nptr<Critter>)) { $FIND step(cr); }\nvoid Job(ptr<Server> server) { Each@(server, [](nptr<Critter> who) { who->Move(); }); }", "what Each@ passes"),
        ("chosen_on_one_way", "static void Each@(ptr<Server> server, const function<void(nptr<Critter>)>& step) { $FIND step(cr); }\nvoid Job(ptr<Server> server, bool flag) { function<void(nptr<Critter>)> step {}; if (flag) { step = [](nptr<Critter> who) { }; } else { step = [](nptr<Critter> who) { who->Move(); }; } Each@(server, step); }", "what Each@ passes"),
        ("made_by_function", "static void Each@(ptr<Server> server, const function<void(nptr<Critter>)>& step) { $FIND step(cr); }\nstatic function<void(nptr<Critter>)> Make@() { return [](nptr<Critter> who) { who->Move(); }; }\nvoid Job(ptr<Server> server) { Each@(server, Make@()); }", "is used by the callback function object"),
    ]),
    # Whatever can be called may run scripts
    "callables": (LIFE_RULES | REFUSED, [
        ("template_runs_lambda", "template<typename F> static void With@(ptr<Critter> cr, F&& step) { step(); cr->Move(); }\nvoid Job(ptr<Critter> cr) { With@(cr, []() { Scripts(); }); }", "cr may be destroyed meanwhile"),
        ("template_runs_quiet_lambda", "template<typename F> static void With@(ptr<Critter> cr, F&& step) { step(); cr->Move(); }\nvoid Job(ptr<Critter> cr) { With@(cr, [&]() { cr->Move(); }); }", ""),
        ("two_templates", "template<typename F> static void Inner@(F&& step) { step(); }\ntemplate<typename F> static void Outer@(F&& step) { Inner@(step); }\nvoid Job(ptr<Critter> cr) { Outer@([]() { Scripts(); }); cr->Move(); }", "Outer@ -> Inner@ -> Scripts at line"),
        ("made_by_function", "static auto Make@() { return []() { Scripts(); }; }\nvoid Job(ptr<Critter> cr) { Make@()(); cr->Move(); }", "cr may be destroyed meanwhile"),
        ("moved", "void Job(ptr<Critter> cr) { function<void()> step {[]() { Scripts(); }}; function<void()> other {std::move(step)}; other(); cr->Move(); }", "cr may be destroyed meanwhile"),
        ("algorithm_with_function", "static bool Test@(int value) { Scripts(); return false; }\nvoid Job(ptr<Critter> cr, vector<int>& list) { any_of(list, Test@); cr->Move(); }", "any_of at line"),
        ("algorithm_with_unknown", "void Job(ptr<Critter> cr, vector<int>& list, const function<bool(int)>& test) { any_of(list, test); cr->Move(); }", "any_of at line"),
        ("algorithm_with_promise", "void Job(ptr<Critter> cr, vector<int>& list, FO_LTA_NO_SCRIPTS const function<bool(int)>& test) { any_of(list, test); cr->Move(); }", ""),
        # What these run is not to be seen
        ("object", "struct Step@ { void operator()() const { } };\nvoid Job(Queue& queue) { queue.Add(Step@ {}); }", "an object of the class Step@, which is called like a function"),
        ("object_in_a_thread", "struct Step@ { void operator()() const { } };\nvoid Job() { run_thread(Step@ {}); }", "an object of the class Step@, which is called like a function"),
        ("guard_with_unknown", "void Job(ptr<Critter> cr, FO_LTA_NO_SCRIPTS const function<void()>& step) { scope_exit done {step}; cr->Move(); }", "what a scope_exit runs, unless it is a lambda of this function"),
        ("adapter", "static void Quiet@() { }\nvoid Job(ptr<Critter> cr) { invoke(&Quiet@); }", "a function that invoke runs, or makes another one of"),
        ("method", "struct Step@ { void Close() { } };\nvoid Job(Step@& step) { make_unique_del_ptr(&step, &Step@::Close); }", "a function that make_unique_del_ptr runs, or makes another one of"),
        ("lazy_view", "void Job(ptr<Critter> cr, vector<int>& list) { filter_view view {list, [&](int value) { return value > cr->GetId(); }}; }", "which calls a lambda only when somebody goes through the view"),
        ("two_in_one_macro", "#define Verify@(...) (void)(__VA_ARGS__)\nvoid Job(vector<int>& list) { Verify@(any_of(list, [](int value) { return value > 0; }) && any_of(list, [](auto value) { return value > 0; })); }", "a generic lambda beside another lambda in one macro call"),
        ("in_instances_of_method_outside", "template<int Size> struct Steps@ { bool Test(vector<int>& list) const; };\ntemplate<int Size> bool Steps@<Size>::Test(vector<int>& list) const { return any_of(list, [](auto value) { return value > Size; }); }\nvoid Job(vector<int>& list) { Steps@<1> one {}; Steps@<2> two {}; one.Test(list); two.Test(list); }", ""),
    ]),
    # A callback that has promised to stay quiet does nothing that others would have to know
    "loud": (QUIET_RULES, [
        ("function", "static void Loud@() { Scripts(); }\nvoid Job(Queue& queue) { queue.Run(Loud@); }", "Loud@ -> Scripts"),
        ("runtime", "static void Enter@() { mono_runtime_invoke(nullptr); }\nvoid Job(Queue& queue) { queue.Run([]() { Enter@(); }); }", "Enter@ -> mono_runtime_invoke"),
        ("made_by_function", "static function<void()> Make@() { return []() { }; }\nvoid Job(Queue& queue) { queue.Run(Make@()); }", "has no FO_LTA_NO_SCRIPTS"),
        ("ends_entity", "void Job(Queue& queue, ptr<Critter> cr) { queue.Run([&]() { cr->MarkAsDestroyed(); }); }", "ends an entity"),
        ("changes_locks", "void Job(Queue& queue, ScopedSyncContext& locks) { queue.Run([&]() { locks.GetContext().YieldLocks(); }); }", "takes or gives away locks"),
        ("changes_holder", "void Job(Queue& queue, ptr<Item> item) { queue.Run([&]() { item->SetParent(nullptr); }); }", "gives an entity another holder"),
        ("quiet", "void Job(Queue& queue, ptr<Critter> cr) { queue.Run([&]() { cr->Move(); }); }", ""),
    ]),
    # Whatever gets into a place with the promise has to keep it, on every way there
    "promises": (QUIET_RULES | REFUSED, [
        ("list_gets_unknown", "$DESK\nvoid Job(Desk@& desk, function<void()>& given) { desk.All.emplace_back(given); }", "All is FO_LTA_NO_SCRIPTS, but the callback given to it can run scripts (given has no FO_LTA_NO_SCRIPTS)"),
        ("list_gets_loud", "$DESK\nvoid Job(Desk@& desk) { desk.All.emplace_back($LOUD); }", "All is FO_LTA_NO_SCRIPTS, but the callback given to it can run scripts (Scripts)"),
        ("list_gets_promise", "$DESK\nvoid Job(Desk@& desk, FO_LTA_NO_SCRIPTS function<void()> given) { desk.All.emplace_back(given); }", ""),
        ("list_called", "$DESK\nvoid Job(Desk@& desk, ptr<Critter> cr) { for (const auto& job : desk.All) { job(); } cr->Move(); }", ""),
        ("list_filled_in_loop", "$DESK\nvoid Job(Desk@& desk, function<void()>& given) { for (auto& job : desk.All) { job = given; } }", "job is FO_LTA_NO_SCRIPTS, but"),
        ("list_or_other_called", "$DESK\nvoid Job(Desk@& desk, vector<function<void()>>& others, bool flag) { for (auto& job : flag ? desk.All : others) { job(); } }", "a way to change All, which promises callbacks without scripts"),
        ("list_replaced", "$DESK\nvoid Job(Desk@& desk, vector<function<void()>>& others) { desk.All = others; }", "All is FO_LTA_NO_SCRIPTS, but"),
        ("list_swapped", "$DESK\nvoid Job(Desk@& desk, vector<function<void()>>& others) { others.swap(desk.All); }", "All is FO_LTA_NO_SCRIPTS, but"),
        ("list_sorted", "$DESK\nvoid Job(Desk@& desk) { sort(desk.All.begin(), desk.All.end()); }", "All is FO_LTA_NO_SCRIPTS, and nothing tells what sort puts there"),
        ("element", "$DESK\nvoid Job(Desk@& desk, function<void()>& given) { desk.All[1] = given; }", "All is FO_LTA_NO_SCRIPTS, but"),
        ("swapped", "$DESK\nvoid Job(Desk@& desk, function<void()>& given) { swap(desk.Step, given); }", "Step is FO_LTA_NO_SCRIPTS, but"),
        ("exchanged", "$DESK\nvoid Job(Desk@& desk) { exchange(desk.Step, $LOUD); }", "Step is FO_LTA_NO_SCRIPTS, but"),
        ("in_condition", "$DESK\nvoid Job(Desk@& desk, Desk@& other, function<void()>& given, bool one, bool two) { (one ? given : (two ? desk.Step : given)) = given; }", "Step is FO_LTA_NO_SCRIPTS, but"),
        ("in_braces", "$ORDER\nvoid Job(function<void()>& given) { Order@ order {given}; }", "Step is FO_LTA_NO_SCRIPTS, but"),
        ("in_named_braces", "$ORDER\nvoid Job() { Order@ order {.Step = $LOUD}; }", "Step is FO_LTA_NO_SCRIPTS, but"),
        ("in_braces_for_base", "$ORDER\nstruct LongOrder@ : Order@ { int More {}; };\nvoid Job(function<void()>& given) { LongOrder@ order {{given, 1}, 2}; }", "Step is FO_LTA_NO_SCRIPTS, but"),
        ("in_braces_without_inner_pair", "$ORDER\nstruct LongOrder@ : Order@ { int More {}; };\nvoid Job(function<void()>& given) { LongOrder@ order {given, 1, 2}; }", "braces that leave out the inner pair for one of the fields"),
        ("in_parentheses", "$ORDER\nvoid Job(function<void()>& given) { Order@ order(given); }", "Step is FO_LTA_NO_SCRIPTS, but"),
        ("in_factory", "$ORDER\nvoid Job(function<void()>& given) { auto order {make_unique<Order@>(given)}; }", "argument 1 of make_unique is FO_LTA_NO_SCRIPTS, but"),
        ("in_new_element", "$ORDER\nvoid Job(vector<Order@>& orders, function<void()>& given) { orders.emplace_back(given); }", "argument 1 of Order@ is FO_LTA_NO_SCRIPTS, but"),
        ("whole_record", "$ORDER\nvoid Job(vector<Order@>& orders, const Order@& order) { orders.emplace_back(order); }", ""),
        ("in_constructor", "class Desk@ { public: explicit Desk@(function<void()> job) : _job {job} { } FO_LTA_NO_SCRIPTS function<void()> _job; };", "_job is FO_LTA_NO_SCRIPTS, but"),
        ("in_heir", "$DESK\nclass Table@ : public Desk@ { public: void Put(function<void()>& given) { Step = given; } };", "Step is FO_LTA_NO_SCRIPTS, but"),
        ("in_class_template", "template<typename T> class Desk@ { public: void Put(const T& given) { _job = given; } FO_LTA_NO_SCRIPTS T _job {}; };\nvoid Job(Desk@<function<void()>>& desk, function<void()>& given) { desk.Put(given); }", "_job is FO_LTA_NO_SCRIPTS, but"),
        ("in_static", "FO_LTA_NO_SCRIPTS static thread_local function<void()> Step@ {};\nvoid Job(function<void()>& given) { Step@ = given; }", "Step@ is FO_LTA_NO_SCRIPTS, but"),
        ("in_table", "static void Loud@() { Scripts(); }\nclass Desk@ { public: FO_LTA_NO_SCRIPTS void (*_table[2])() {&Loud@, nullptr}; };", "_table is FO_LTA_NO_SCRIPTS, but the callback given to it can run scripts (Loud@ -> Scripts)"),
        ("default_of_field", "struct Order@ { FO_LTA_NO_SCRIPTS function<void()> Step@ {$LOUD}; };", "Step@ is FO_LTA_NO_SCRIPTS, but"),
        ("default_of_parameter", "static void Run@(FO_LTA_NO_SCRIPTS function<void()> step = $LOUD) { step(); }", "step is FO_LTA_NO_SCRIPTS, but"),
        ("own_parameter", "static void Run@(FO_LTA_NO_SCRIPTS function<void()> step, function<void()>& given) { step = given; step(); }", "step is FO_LTA_NO_SCRIPTS, but"),
        ("result", "$DESK\nstatic function<void()> Make@() { return $LOUD; }\nvoid Job(Desk@& desk) { desk.Step = Make@(); }", "Step is FO_LTA_NO_SCRIPTS, but the callback given to it can run scripts (Make@ has no FO_LTA_NO_SCRIPTS)"),
        ("override", "class Base@ { public: virtual void Go(function<void()> step) { } };\nclass Heir@ : public Base@ { public: void Go(FO_LTA_NO_SCRIPTS function<void()> step) override { step(); } };\nvoid Job(Base@& base, function<void()>& given) { base.Go(given); }", "argument 1 of Go is FO_LTA_NO_SCRIPTS, but"),
        ("function_by_pointer", "static void Go@(FO_LTA_NO_SCRIPTS function<void()> step) { step(); }\nvoid Job() { void (*go)(function<void()>) {&Go@}; }", "Go@ has a parameter with FO_LTA_NO_SCRIPTS, so only a call by its name shows what the parameter gets"),
        # Another name of the place has the promise as well
        ("other_name", "$DESK\nvoid Job(Desk@& desk, function<void()>& given) { function<void()>& place {desk.Step}; place = given; }", "place is FO_LTA_NO_SCRIPTS, but"),
        ("other_name_called", "$DESK\nvoid Job(Desk@& desk, ptr<Critter> cr, bool flag) { const auto& place {flag ? desk.Step : desk.All[0]}; place(); cr->Move(); }", ""),
        ("structured_binding", "$ORDER\nvoid Job(Order@& order, function<void()>& given) { auto& [step, count] = order; step = given; }", "step is FO_LTA_NO_SCRIPTS, but"),
        ("capture", "$DESK\nvoid Job(Desk@& desk, function<void()>& given) { auto put {[&place = desk.Step, &given]() { place = given; }}; }", "place is FO_LTA_NO_SCRIPTS, but"),
        ("capture_called", "$DESK\nvoid Job(Desk@& desk, ptr<Critter> cr) { auto call {[step = desk.Step]() { step(); }}; call(); cr->Move(); }", ""),
        ("iterator_called", "$DESK\nvoid Job(Desk@& desk, ptr<Critter> cr) { const auto* place = desk.All.begin(); (*place)(); cr->Move(); }", ""),
        ("iterator_in_head", "$DESK\nvoid Job(Desk@& desk, ptr<Critter> cr) { if (const auto* place = desk.All.begin(); place != nullptr) { FO_LTA_NO_SCRIPTS const auto& step {*place}; step(); } cr->Move(); }", ""),
        # Whoever has one of these may put any callback there later
        ("name_of_one_of_two", "$DESK\nvoid Job(Desk@& desk, function<void()>& given, bool flag) { function<void()>& place {flag ? desk.Step : given}; }", "a way to change Step, which promises callbacks without scripts"),
        ("pointer", "$DESK\nvoid Job(Desk@& desk) { auto* place = &desk.Step; }", "a way to change Step"),
        ("pointer_assigned", "$DESK\nvoid Job(Desk@& desk) { function<void()>* place {}; place = desk.All.begin(); }", "a way to change All"),
        ("iterator", "$DESK\nvoid Job(Desk@& desk) { auto* place = desk.All.begin(); }", "a way to change All"),
        ("iterator_in_capture", "$DESK\nvoid Job(Desk@& desk, function<void()>& given) { auto put {[place = desk.All.begin(), &given]() { *place = given; }}; }", "a way to change All"),
        ("pointer_to_field", "$DESK\nvoid Job() { auto field {&Desk@::Step}; }", "a pointer to the field Step, which promises callbacks without scripts"),
        ("returned", "class Desk@ { public: function<void()>& Place() { return _job; } FO_LTA_NO_SCRIPTS function<void()> _job {}; };", "a way to change _job"),
        ("returned_by_lambda", "$DESK\nvoid Job(Desk@& desk) { auto place {[&desk]() -> function<void()>& { return desk.Step; }}; }", "a way to change Step"),
        ("reference_in_record", "$DESK\nstruct Way@ { function<void()>& Place; };\nvoid Job(Desk@& desk) { Way@ way {desk.Step}; }", "a way to change Step"),
        ("given_by_reference", "$DESK\nstatic void Fill@(function<void()>& place) { place = []() { }; }\nvoid Job(Desk@& desk) { Fill@(desk.Step); }", "Step is FO_LTA_NO_SCRIPTS, but Fill@ may put any callback there; give its parameter the same mark"),
        ("given_to_promise", "$DESK\nstatic void Fill@(FO_LTA_NO_SCRIPTS function<void()>& place) { place = []() { }; }\nvoid Job(Desk@& desk) { Fill@(desk.Step); }", ""),
        ("given_to_be_read", "$DESK\nstatic bool IsSet@(const function<void()>& place) { return static_cast<bool>(place); }\nvoid Job(Desk@& desk) { IsSet@(desk.Step); }", ""),
        # A promise that nobody could keep
        ("of_class", "struct Orders@ { function<void()> Step {}; };\nclass Desk@ { public: FO_LTA_NO_SCRIPTS Orders@ _orders {}; };", "a promise of _orders, which is neither a function object nor a container of some"),
        ("of_pointer", "class Desk@ { public: FO_LTA_NO_SCRIPTS function<void()>* _job {}; };", "a promise of _job, which is neither a function object nor a container of some"),
        ("of_parameter_of_lambda", "void Job() { auto call {[](FO_LTA_NO_SCRIPTS function<void()>& step) { step(); }}; }", "a promise of a parameter of a lambda"),
    ]),
    # Nobody knows any more which lambda a variable has when others could put one there
    "exposed": (LIFE_RULES, [
        ("by_function", "static void Fill@(function<void()>& place) { place = $LOUD; }\nvoid Job(ptr<Critter> cr) { $STEP Fill@(step); step(); cr->Move(); }", "cr may be destroyed meanwhile"),
        ("by_function_with_pointer", "static void Fill@(function<void()>* place) { *place = $LOUD; }\nvoid Job(ptr<Critter> cr) { $STEP Fill@(&step); step(); cr->Move(); }", "cr may be destroyed meanwhile"),
        ("by_function_that_gives_it_back", "static function<void()>& Pick@(function<void()>& place) { return place; }\nvoid Job(ptr<Critter> cr) { $STEP Pick@(step) = $LOUD; step(); cr->Move(); }", "cr may be destroyed meanwhile"),
        ("by_pointer", "void Job(ptr<Critter> cr) { $STEP auto* place = &step; *place = $LOUD; step(); cr->Move(); }", "cr may be destroyed meanwhile"),
        ("by_name_of_one_of_two", "void Job(ptr<Critter> cr, bool flag) { $STEP function<void()> other {[]() { }}; function<void()>& place {flag ? step : other}; place = $LOUD; step(); cr->Move(); }", "cr may be destroyed meanwhile"),
        ("by_record", "struct Way@ { function<void()>& Place; };\nvoid Job(ptr<Critter> cr) { $STEP Way@ way {step}; way.Place = $LOUD; step(); cr->Move(); }", "cr may be destroyed meanwhile"),
        ("by_object", "class Way@ { public: explicit Way@(function<void()>& place) : _place {place} { } void Put() { _place = $LOUD; } function<void()>& _place; };\nvoid Job(ptr<Critter> cr) { $STEP Way@ way {step}; way.Put(); step(); cr->Move(); }", "cr may be destroyed meanwhile"),
        ("by_name", "void Job(ptr<Critter> cr) { $STEP auto& place {step}; place = $LOUD; step(); cr->Move(); }", "cr may be destroyed meanwhile"),
        ("by_name_in_head", "void Job(ptr<Critter> cr, bool flag) { $STEP if (auto& place {step}; flag) { place = $LOUD; } step(); cr->Move(); }", "cr may be destroyed meanwhile"),
        ("only_read", "static bool IsSet@(const function<void()>& place) { return static_cast<bool>(place); }\nvoid Job(ptr<Critter> cr) { $STEP if (IsSet@(step)) { step(); } const auto& place {step}; place(); cr->Move(); }", ""),
        # Nothing but the lambda itself has the type of such a variable
        ("lambda", "static void Run@(FO_LTA_NO_SCRIPTS const function<void()>& step) { step(); }\nvoid Job(ptr<Critter> cr) { auto step {[]() { }}; Run@(step); Run@(step); step(); cr->Move(); }", ""),
        ("lambda_with_state", "static void Run@(FO_LTA_NO_SCRIPTS const function<void()>& step) { step(); }\nvoid Job(ptr<Critter> cr) { auto step {[count = 0]() mutable { count++; }}; Run@(step); step(); cr->Move(); }", ""),
        ("lambda_and_pointer", "void Job(ptr<Critter> cr) { auto step {[]() { }}; auto* place = &step; (*place)(); step(); cr->Move(); }", ""),
        ("lambda_with_scripts", "static void Run@(FO_LTA_NO_SCRIPTS const function<void()>& step) { step(); }\nvoid Job(ptr<Critter> cr) { auto step {$LOUD}; Run@(step); cr->Move(); }", "cr may be destroyed meanwhile"),
    ]),
    # A script runtime runs scripts, although no function with the mark says so
    "runtime": (LOCK_RULES, [
        ("entered_here", "FO_SCRIPT_API void Job(ptr<Critter> self) { $ITEM mono_runtime_invoke(nullptr); if (item->IsDestroyed()) { return; } item->Use(); }", "mono_runtime_invoke at line"),
        ("entered_here_in_ban", "FO_SCRIPT_API void Job(ptr<Critter> self) { $ITEM WorldChangeBan ban {}; mono_runtime_invoke(nullptr); item->Use(); }", ""),
        ("method", "FO_SCRIPT_API void Job(ptr<Critter> self, asIScriptContext* context) { $ITEM context->Execute(); if (item->IsDestroyed()) { return; } item->Use(); }", "Execute at line"),
        ("method_of_its_class", "FO_SCRIPT_API void Job(ptr<Critter> self, asCScriptEngine* engine) { $ITEM engine->CreateScriptObject(nullptr); if (item->IsDestroyed()) { return; } item->Use(); }", "CreateScriptObject at line"),
        ("method_with_ban_of_its_own", "FO_SCRIPT_API void Job(ptr<Critter> self, asIScriptEngine* engine) { $ITEM engine->ReleaseScriptObject(nullptr); item->Use(); }", ""),
        ("entered", "static void Pump@() { mono_runtime_invoke(nullptr); }\nFO_SCRIPT_API void Job(ptr<Critter> self) { $ITEM Pump@(); if (item->IsDestroyed()) { return; } item->Use(); }", "Pump@ at line"),
        ("entered_by_override", "struct Backend@ { virtual ~Backend@() = default; virtual void Process() { } };\nstruct Managed@ final : Backend@ { void Process() override { mono_runtime_invoke(nullptr); } };\nFO_SCRIPT_API void Job(ptr<Critter> self, Backend@& backend) { $ITEM backend.Process(); if (item->IsDestroyed()) { return; } item->Use(); }", "Process at line"),
        ("entered_in_ban", "static void Pump@() { WorldChangeBan ban {}; mono_runtime_invoke(nullptr); }\nFO_SCRIPT_API void Job(ptr<Critter> self) { $ITEM Pump@(); item->Use(); }", ""),
    ]),
    # Some code has no place in the trees that the proofs read
    "refused": (REFUSED, [
        ("label", "void Job(ptr<Critter> cr) { done: cr->Move(); }", "a statement that no proof can follow (label_stmt)"),
        ("loop_of_macro", "#define Repeat@(count) for (int i = 0; i < (count); i++)\nvoid Job(ptr<Critter> cr) { Repeat@(3) { cr->Move(); } }", "a loop that a macro makes"),
        ("variable_template", "template<typename T> static thread_local nptr<T> Last@ {};\nvoid Job(ptr<Critter> cr) { Last@<Critter> = cr; }", "the variable template Last@"),
        ("variable_template_of_numbers", "template<typename T> static constexpr int Size@ {sizeof(T)};\nint Job(ptr<Critter> cr) { return cr->GetId() + Size@<int>; }", ""),
        ("question_of_compiler", "void Job(ptr<Critter> cr) { if consteval { } else { cr->Move(); } }", "a condition of an unknown shape"),
        ("coroutine", "struct Task@ { struct promise_type { Task@ get_return_object() { return {}; } Never initial_suspend() { return {}; } Never final_suspend() noexcept { return {}; } void return_void() { } void unhandled_exception() { } }; };\nTask@ Job(ptr<Critter> cr) { cr->Move(); co_return; }", "a function whose body no proof can follow"),
        ("constructor_with_try", "struct Task@ { int Count; explicit Task@(ptr<Critter> cr) try : Count {cr->GetValue()} { } catch (...) { } };", "a constructor with a try block around its initializers"),
        ("pointer_to_field", "void Job(ptr<Critter> cr) { int Critter::* field {&Critter::_steps}; cr.get()->*field = 1; }", "a pointer to the field Critter::_steps, through which anybody may use it"),
        ("list_filled_by_iterator", "void Job(vector<ptr<Critter>>& all) { auto end {back_inserter(all)}; }", "what back_inserter puts into a list of entities"),
        ("written_behind_field", "struct Finder@ { void Go(ptr<Server> server) { *Where = server->FindCritter(1); } nptr<Critter>* Where; };", "a new entity for the variable that a field leads to"),
        ("written_into_copy", "void Job(ptr<Server> server, nptr<Critter> cr) { auto find {[cr, server]() mutable { cr = server->FindCritter(1); }}; }", "a new entity for the copy of cr that a lambda has"),
        ("written_beside_reference", "struct Trace@ { nptr<Critter> Hit; };\nvoid Job(ptr<Server> server, nptr<Critter> mine) { Trace@ trace {mine}; nptr<Critter>& hit {trace.Hit}; trace = Trace@ {server->FindCritter(1)}; }", "a new entity for trace while hit leads to it or to a part of it"),
        ("written_later", "void Job(ptr<Server> server, nptr<Critter> mine) { nptr<Critter> cr {mine}; Post([&cr, server]() FO_DEFERRED { cr = server->FindCritter(1); }); }", "the change of cr by a callback that runs later"),
    ]),
    # An object that only the unnamed result of a call keeps ends with the statement, and a way into it must not stay any longer
    "fleeting": (REFUSED, [
        ("loop", "$NOTES\nvoid Job() { for (int line : Capture@()->Lines) { } }", FLEETING),
        ("loop_with_name", "$NOTES\nvoid Job() { const auto notes {Capture@()}; for (int line : notes->Lines) { } }", ""),
        ("loop_by_getter", "$NOTES\nvoid Job() { for (int line : Capture@()->Get()) { } }", FLEETING),
        ("loop_over_copy", "$NOTES\nvoid Job() { for (int line : Capture@()->Copy()) { } }", ""),
        ("loop_by_lasting_handle", "$NOTES\nconst shared_ptr<Notes@>& Last@();\nvoid Job() { for (int line : Last@()->Lines) { } }", ""),
        ("reference", "$NOTES\nvoid Job() { const int& line {Capture@()->Lines[0]}; }", FLEETING),
        ("copy", "$NOTES\nvoid Job() { const int line {Capture@()->Lines[0]}; }", ""),
        ("pointer_to_next", "$NOTES\nvoid Job() { const int* line {&Capture@()->Lines[0] + 1}; }", FLEETING),
        ("sum", "$NOTES\nvoid Job() { const int line {Capture@()->Lines[0] + 1}; }", ""),
        ("behind_comma", "$NOTES\nvoid Job(int count) { const Notes@& notes {(count++, *Capture@())}; }", FLEETING),
        ("before_comma", "$NOTES\nvoid Job(const Notes@& own) { const Notes@& notes {(Capture@()->Copy(), own)}; }", ""),
        ("second_argument", "$NOTES\nstatic const Notes@& Pick@(bool flag, const Notes@& notes) { return notes; }\nvoid Job() { const Notes@& notes {Pick@(true, *Capture@())}; }", FLEETING),
        ("second_argument_copied", "$NOTES\nstatic Notes@ Pick@(bool flag, const Notes@& notes) { return notes; }\nvoid Job() { const Notes@& notes {Pick@(true, *Capture@())}; }", ""),
        ("argument_of_method", "$NOTES\nstruct Chooser@ { const Notes@& Pick(const Notes@& notes) const { return notes; } };\nvoid Job(const Chooser@& chooser) { const Notes@& notes {chooser.Pick(*Capture@())}; }", FLEETING),
        ("argument_of_method_copied", "$NOTES\nstruct Chooser@ { Notes@ Pick(const Notes@& notes) const { return notes; } };\nvoid Job(const Chooser@& chooser) { const Notes@& notes {chooser.Pick(*Capture@())}; }", ""),
        ("argument_for_new_object", "$NOTES\nstruct Reader@ { const Notes@* Inner; };\nReader@* Make@(int kind, const Notes@& notes);\nvoid Job() { Reader@* reader {Make@(1, *Capture@())}; }", FLEETING),
        ("argument_for_other_object", "$NOTES\nstruct Reader@ { int Kind; };\nReader@* Make@(int kind, const Notes@& notes);\nvoid Job() { Reader@* reader {Make@(1, *Capture@())}; }", ""),
        ("argument_of_library", "$NOTES\nvoid Job(const int& own) { const int& most {max(own, Capture@()->Lines[0])}; }", FLEETING),
        ("argument_of_library_copied", "$NOTES\nvoid Job(const int& own) { const int most {max(own, Capture@()->Lines[0])}; }", ""),
        # An object may keep the handle that its method takes over, but nobody can tell where a function leaves it
        ("handle_taken_over_by_function", "$NOTES\nNotes@* Keep@(shared_ptr<Notes@> notes);\nvoid Job() { Notes@* notes {Keep@(Capture@())}; }", FLEETING),
        ("handle_taken_over_by_object", "$NOTES\nstruct Desk@ { Notes@* Keep(shared_ptr<Notes@> notes); };\nvoid Job(Desk@& desk) { Notes@* notes {desk.Keep(Capture@())}; }", ""),
        ("handle_taken_over_by_own_object", "$NOTES\nstruct Desk@ { Notes@* Keep(shared_ptr<Notes@> notes); Notes@* Open() { return Keep(Capture@()); } };\nvoid Job(Desk@& desk) { Notes@* notes {desk.Open()}; }", ""),
        # A type tells what is in its objects, but not what an heir adds to them
        ("by_method_of_class_with_heirs", "$NOTES\nstruct Shelf@ { virtual ~Shelf@() = default; const Notes@& Get() const; };\nshared_ptr<Shelf@> Open@();\nvoid Job() { const Notes@& notes {Open@()->Get()}; }", "a way into an object that only the unnamed result of Open@() keeps"),
        ("by_method_of_class_without_heirs", "$NOTES\nstruct Shelf@ { const Notes@& Get() const; };\nshared_ptr<Shelf@> Open@();\nvoid Job() { const Notes@& notes {Open@()->Get()}; }", ""),
        ("argument_known_by_its_base", "struct Paper@ { int Size; };\nstruct Notes@ : public Paper@ { vector<int> Lines; };\nshared_ptr<Notes@> Capture@();\nconst vector<int>& Get@(const Paper@& paper);\nvoid Job() { const vector<int>& lines {Get@(*Capture@())}; }", FLEETING),
        ("argument_that_is_the_base", "struct Paper@ { int Size; };\nshared_ptr<Paper@> Capture@();\nconst vector<int>& Get@(const Paper@& paper);\nvoid Job() { const vector<int>& lines {Get@(*Capture@())}; }", ""),
        ("bytes_of_record", "struct Notes@ { int Size; };\nshared_ptr<Notes@> Capture@();\nconst unsigned char* GetBytes@(const Notes@& notes);\nvoid Job() { const unsigned char* bytes {GetBytes@(*Capture@())}; }", FLEETING),
        ("bits_of_a_number", "struct Notes@ { int Size; };\nstatic Notes@* Open@(unsigned long long place) { unsigned long long own {place}; return bit_cast<Notes@*>(own); }\nvoid Job() { Notes@* notes {Open@(5)}; }", ""),
        ("bytes_of_record_with_name", "struct Notes@ { int Size; };\nshared_ptr<Notes@> Capture@();\nconst unsigned char* GetBytes@(const Notes@& notes);\nvoid Job() { const auto notes {Capture@()}; const unsigned char* bytes {GetBytes@(*notes)}; }", ""),
        ("reference_to_copy", "$NOTES\nvoid Job() { const vector<int>& lines {vector<int> {Capture@()->Lines}}; }", ""),
        ("range", "$NOTES\nvoid Job() { span<int> lines {Capture@()->Lines}; }", FLEETING),
        ("range_of_copy", "$NOTES\nvoid Job() { vector<int> copy {Capture@()->Lines}; span<int> lines {copy}; }", ""),
        ("two_ends", "$NOTES\nvoid Job() { const pair<const int*, const int*> ends {Capture@()->Lines.begin(), Capture@()->Lines.end()}; }", FLEETING),
        ("two_numbers", "$NOTES\nvoid Job() { const pair<int, int> ends {Capture@()->Lines[0], Capture@()->Lines[1]}; }", ""),
        ("names_of_insertion", "$SIGN\nvoid Job() { const auto [page, is_new] {Capture@()->Pages.try_emplace(1)}; }", FLEETING),
        ("names_of_numbers", "$SIGN\nvoid Job() { const auto [width, height] {Capture@()->Size}; }", ""),
        ("view_of_text", "$SIGN\nvoid Job() { const basic_string_view name = Capture@()->Name; }", FLEETING),
        ("copy_of_text", "$SIGN\nvoid Job() { const basic_string name = Capture@()->Name; }", ""),
        # The text of a hashed name stays for the whole session
        ("view_of_hashed_text", "$SIGN\nvoid Job() { const basic_string_view id = Capture@()->Id; }", ""),
        ("foreign_text", "$SIGN\nvoid Job() { const ForeignText& title {Capture@()->Title}; }", FLEETING),
        ("copy_of_foreign_text", "$SIGN\nvoid Job() { const ForeignText title {Capture@()->Title}; }", ""),
        ("copy_of_foreign_record", "$SIGN\nvoid Job() { const ForeignRect place {Capture@()->Place}; }", ""),
        # A pointer leads out of the object that has it
        ("reference_to_pointer", "$SIGN\nvoid Job() { const char* const& text {Capture@()->Text}; }", FLEETING),
        ("copy_of_pointer", "$SIGN\nvoid Job() { const char* text {Capture@()->Text}; }", ""),
        # A destructor may free what is behind the pointers
        ("copy_of_pointer_with_destructor", "struct Wire@ { ~Wire@(); const char* Text; };\nshared_ptr<Wire@> Capture@();\nvoid Job() { const char* text {Capture@()->Text}; }", FLEETING),
        ("copy_of_pointer_with_empty_destructor", "struct Wire@ { ~Wire@() = default; const char* Text; };\nshared_ptr<Wire@> Capture@();\nvoid Job() { const char* text {Capture@()->Text}; }", ""),
        ("pointer_by_method_with_destructor", "struct Wire@ { ~Wire@(); int* Get() const { return Count; } int* Count; };\nshared_ptr<Wire@> Capture@();\nvoid Job() { int* count {Capture@()->Get()}; }", FLEETING),
        ("pointer_by_method", "struct Wire@ { float* Get() const { return Count; } float* Count; };\nshared_ptr<Wire@> Capture@();\nvoid Job() { float* count {Capture@()->Get()}; }", ""),
        ("guard_of_mutex", "$SIGN\nvoid Job() { unique_lock locker {Capture@()->Locker}; }", FLEETING),
        ("guard_of_mutex_with_name", "$SIGN\nvoid Job() { const auto sign {Capture@()}; unique_lock locker {sign->Locker}; }", ""),
        ("one_of_two", "$NOTES\nvoid Job(const Notes@& own, bool flag) { const Notes@& notes {flag ? own : *Capture@()}; }", FLEETING),
        ("one_of_two_with_name", "$NOTES\nvoid Job(const Notes@& own, bool flag) { const auto last {Capture@()}; const Notes@& notes {flag ? own : *last}; }", ""),
        ("one_of_two_handles", "$NOTES\nvoid Job(const shared_ptr<Notes@>& own, bool flag) { const shared_ptr<Notes@>& notes {flag ? own : Capture@()}; }", ""),
        # A new handle lives as long as the reference to it, but not one that it leads to
        ("reference_to_handle", "$NOTES\nvoid Job() { const shared_ptr<Notes@>& notes {Capture@()}; }", ""),
        ("reference_to_next_handle", "$NOTES\nvoid Job() { const shared_ptr<Notes@>& next {Capture@()->Next}; }", FLEETING),
        ("copy_of_next_handle", "$NOTES\nvoid Job() { const shared_ptr<Notes@> next {Capture@()->Next}; }", ""),
        ("reference_to_plain_handle", "$SIGN\nvoid Job() { const ptr<Critter>& leader {Capture@()->Leader}; }", FLEETING),
        ("handle_in_new_record", "$NOTES\nstruct Kept@ { shared_ptr<Notes@> Own; };\nKept@ Make@();\nvoid Job() { const Notes@& notes {*Make@().Own}; }", "a way into an object that only the unnamed result of Make@() keeps"),
        ("handle_in_lasting_record", "$NOTES\nstruct Kept@ { shared_ptr<Notes@> Own; };\nconst Kept@& Last@();\nvoid Job() { const Notes@& notes {*Last@().Own}; }", ""),
        ("part_of_new_list", "$NOTES\nvector<Notes@> GetAll@();\nvoid Job() { const Notes@& notes {GetAll@()[0]}; }", "a way into an object that only the unnamed result of GetAll@() keeps"),
        ("part_of_lasting_list", "$NOTES\nconst vector<Notes@>& GetAll@();\nvoid Job() { const Notes@& notes {GetAll@()[0]}; }", ""),
        ("optional_handle", "$NOTES\noptional<shared_ptr<Notes@>> Find@();\nvoid Job() { const Notes@& notes {**Find@()}; }", "a way into an object that only the unnamed result of Find@() keeps"),
        ("optional_handle_with_name", "$NOTES\noptional<shared_ptr<Notes@>> Find@();\nvoid Job() { const auto found {Find@()}; const Notes@& notes {**found}; }", ""),
        ("written_to_pointer", "$NOTES\nvoid Job() { const Notes@* notes {}; notes = &*Capture@(); }", FLEETING),
        ("written_to_plain_handle", "$NOTES\nvoid Job() { nptr<const Notes@> notes {}; notes = &*Capture@(); }", FLEETING),
        ("written_to_handle", "$NOTES\nvoid Job() { shared_ptr<Notes@> notes {}; notes = Capture@(); }", ""),
        ("written_in_record", "$NOTES\nstruct Reader@ { const Notes@* Inner; };\nvoid Job(Reader@& reader) { reader = Reader@ {&*Capture@()}; }", FLEETING),
        # References in a tuple, like those of std::tie, get copies
        ("written_to_two_names", "$NOTES\nvoid Job(const Notes@* notes, int count) { tuple<const Notes@*&, int&> both {notes, count}; both = pair<const Notes@*, int> {&*Capture@(), 1}; }", FLEETING),
        ("numbers_written_to_two_names", "$NOTES\nvoid Job(int line, int count) { tuple<int&, int&> both {line, count}; both = pair<int, int> {Capture@()->Lines[0], 1}; }", ""),
        ("written_by_exchange", "$NOTES\nvoid Job(const Notes@* notes) { exchange(notes, &*Capture@()); }", FLEETING),
        ("handle_written_by_exchange", "$NOTES\nvoid Job(shared_ptr<Notes@> notes) { exchange(notes, Capture@()); }", ""),
        ("put_into_list", "$NOTES\nvoid Job(vector<const Notes@*>& all) { all.emplace_back(&*Capture@()); }", FLEETING),
        ("handle_put_into_list", "$NOTES\nvoid Job(vector<shared_ptr<Notes@>>& all) { all.emplace_back(Capture@()); }", ""),
        ("array", "$NOTES\nvoid Job() { const Notes@* all[2] {&*Capture@(), nullptr}; }", FLEETING),
        ("array_of_handles", "$NOTES\nvoid Job() { const shared_ptr<Notes@> all[2] {Capture@(), Capture@()}; }", ""),
        ("optional_pointer", "$NOTES\nvoid Job() { const optional<const Notes@*> notes {&*Capture@()}; }", FLEETING),
        ("returned", "$NOTES\nconst vector<int>& Job() { return Capture@()->Lines; }", FLEETING),
        ("returned_copy", "$NOTES\nvector<int> Job() { return Capture@()->Lines; }", ""),
        ("returned_by_lambda", "$NOTES\nvoid Job() { auto find {[]() -> const Notes@& { return *Capture@(); }}; }", FLEETING),
        ("returned_in_record", "$NOTES\nstruct Reader@ { const Notes@* Inner; };\nReader@ Job() { return Reader@ {&*Capture@()}; }", FLEETING),
        ("returned_handle_in_record", "$NOTES\nstruct Reader@ { shared_ptr<Notes@> Inner; };\nReader@ Job() { return Reader@ {Capture@()}; }", ""),
        # A name helps only as long as the function runs
        ("returned_from_own_handle", "$NOTES\nconst Notes@& Job() { const shared_ptr<Notes@> notes {Capture@()}; return *notes; }", "a way into notes, which ends with the function"),
        ("returned_own_handle", "$NOTES\nshared_ptr<Notes@> Job() { const shared_ptr<Notes@> notes {Capture@()}; return notes; }", ""),
        ("returned_from_given_handle", "$NOTES\nconst Notes@& Job(shared_ptr<Notes@> notes) { return *notes; }", "a way into notes, which ends with the function"),
        ("returned_from_handle_of_caller", "$NOTES\nconst Notes@& Job(const shared_ptr<Notes@>& notes) { return *notes; }", ""),
        ("returned_after_release", "$NOTES\nNotes@* Job() { unique_ptr<Notes@> notes {make_unique<Notes@>()}; return notes.release(); }", ""),
        ("returned_through_arrow_in_template", "template<typename T> struct Links@ { struct Link { T Value; }; const T& Last() const { nptr<const Link> link {_last}; return link->Value; } nptr<const Link> _last; };\nint Job(const Links@<int>& links) { return links.Last(); }", ""),
        ("returned_by_own_lambda", "$NOTES\nconst Notes@& Job(const Notes@& own) { const auto find {[&own]() -> const Notes@& { return own; }}; return find(); }", ""),
        ("returned_box_of_number", "struct Box@;\nBox@* Wrap@(const void* data);\nBox@* Job(int count) { return Wrap@(&count); }", ""),
        ("returned_from_head_of_if", "$NOTES\nconst Notes@* Job() { if (const auto notes {Capture@()}) { return notes.get(); } return nullptr; }", "a way into notes, which ends with the function"),
        ("returned_copy_from_head_of_if", "$NOTES\nint Job() { if (const auto notes {Capture@()}) { return notes->Lines[0]; } return 0; }", ""),
        ("field", "$NOTES\nstruct Reader@ { Reader@() : Inner {*Capture@()} { } const Notes@& Inner; };", FLEETING),
        ("field_that_keeps", "$NOTES\nstruct Reader@ { Reader@() : Inner {Capture@()} { } shared_ptr<Notes@> Inner; };", ""),
        ("field_from_given_handle", "$NOTES\nstruct Reader@ { explicit Reader@(shared_ptr<Notes@> notes) : Inner {*notes} { } const Notes@& Inner; };", "a way into notes, which ends with the function"),
        ("first_value_of_field", "$NOTES\nstruct Reader@ { const Notes@& Inner {*Capture@()}; };", FLEETING),
        ("first_value_of_field_that_keeps", "$NOTES\nstruct Reader@ { shared_ptr<Notes@> Inner {Capture@()}; };", ""),
        ("of_file", "$NOTES\nstatic thread_local const Notes@& Shared@ {*Capture@()};", FLEETING),
        ("handle_of_file", "$NOTES\nstatic thread_local const shared_ptr<Notes@> Shared@ {Capture@()};", ""),
        ("record", "$NOTES\nstruct Reader@ { const Notes@& Inner; };\nvoid Job() { Reader@ reader {*Capture@()}; }", FLEETING),
        ("record_that_keeps", "$NOTES\nstruct Reader@ { shared_ptr<Notes@> Inner; };\nvoid Job() { Reader@ reader {Capture@()}; }", ""),
        ("constructor", "$NOTES\nstruct Reader@ { explicit Reader@(const Notes@& notes) : Inner {notes} { } const Notes@& Inner; };\nvoid Job() { Reader@ reader {*Capture@()}; }", FLEETING),
        ("constructor_that_copies", "$NOTES\nstruct Reader@ { explicit Reader@(const Notes@& notes) : Inner {notes} { } const Notes@ Inner; };\nvoid Job() { Reader@ reader {*Capture@()}; }", ""),
        ("capture", "$NOTES\nvoid Job() { auto use {[&notes = *Capture@()]() { return notes.Lines[0]; }}; }", FLEETING),
        ("capture_that_keeps", "$NOTES\nvoid Job() { auto use {[notes = Capture@()]() { return notes->Lines[0]; }}; }", ""),
        ("new_object", "$NOTES\nvoid Job() { Notes@* notes {make_unique<Notes@>().get()}; }", "a way into an object that only the unnamed result of make_unique() keeps"),
        ("new_handle", "$NOTES\nvoid Job() { const Notes@& notes {*shared_ptr<Notes@> {}}; }", "a way into an object that only the unnamed result of shared_ptr() keeps"),
        ("new_handle_with_name", "$NOTES\nvoid Job() { const shared_ptr<Notes@> own {}; const Notes@& notes {*own}; }", ""),
        # Whatever is called, its variable is what the reader finds in the code
        ("by_pointer", "$NOTES\nvoid Job(shared_ptr<Notes@> (*capture)()) { const Notes@& notes {*capture()}; }", "a way into an object that only the unnamed result of capture() keeps"),
        ("by_pointer_to_lasting_handle", "$NOTES\nvoid Job(const shared_ptr<Notes@>& (*capture)()) { const Notes@& notes {*capture()}; }", ""),
        ("by_pointer_to_method", "$NOTES\nstruct Desk@ { shared_ptr<Notes@> Capture() const; };\nvoid Job(const Desk@& desk) { const auto capture {&Desk@::Capture}; const Notes@& notes {*(desk.*capture)()}; }", "a way into an object that only the unnamed result of capture() keeps"),
        ("by_lambda", "$NOTES\nvoid Job() { const auto capture {[]() { return Capture@(); }}; const Notes@& notes {*capture()}; }", "a way into an object that only the unnamed result of capture() keeps"),
        # Somebody else keeps an entity and a prototype, but not a static item: it is one of a class whose others end
        ("of_entity", "static refcount_ptr<Critter> Hold@(ptr<Critter> cr) { return refcount_ptr<Critter> {cr.get()}; }\nvoid Job(ptr<Critter> cr) { Critter* same {Hold@(cr).get()}; same->Move(); }", ""),
        ("way_to_entity", "struct Group@ { ptr<Critter> Leader; };\nshared_ptr<Group@> Capture@();\nint Job() { ptr<Critter> leader {Capture@()->Leader}; return leader->GetId(); }", ""),
        ("data_of_entity", "$SIGN\nvoid Job() { const int& id {Capture@()->Leader->_id}; }", ""),
        ("of_object_at_hand", "struct Desk@ : public enable_shared_from_this<Desk@> { void Do() const { for (int line : shared_from_this()->Lines) { } } vector<int> Lines; };", ""),
        ("of_prototype", "class FO_LTA_NEVER_DESTROYED Proto@ : public Entity { public: vector<int> Lines {}; };\nshared_ptr<Proto@> Capture@();\nvoid Job() { for (int line : Capture@()->Lines) { } }", ""),
        ("of_static_item", "class FO_LTA_NEVER_DESTROYED Proto@ : public Item { public: vector<int> Lines {}; };\nshared_ptr<Proto@> Capture@();\nvoid Job() { for (int line : Capture@()->Lines) { } }", FLEETING),
    ]),
    # Data of an entity is what its lock protects, and so it has to say whose it is
    "data": (REFUSED, [
        ("behind_pointer", "struct Meter@ { int Count {}; };\nclass Host@ : public ServerEntity { public: ptr<Meter@> _meter; };", "Meter@::Count, data behind Host@::_meter with neither a lock of their own nor FO_LTA_ENTITY_STORAGE"),
        ("behind_atomic_pointer", "struct Meter@ { int Count {}; };\nclass Host@ : public ServerEntity { public: atomic<Meter@*> _meter; };", "Meter@::Count, data behind Host@::_meter with neither a lock of their own nor FO_LTA_ENTITY_STORAGE"),
        ("behind_list", "struct Meter@ { int Count {}; };\nclass Host@ : public ServerEntity { public: vector<ptr<Meter@>> _meters; };", "Meter@::Count, data behind Host@::_meters"),
        ("behind_array", "struct Meter@ { int Count {}; };\nclass Host@ : public ServerEntity { public: ptr<Meter@> _meters[2]; };", "Meter@::Count, data behind Host@::_meters"),
        ("behind_array_with_mark", "struct FO_LTA_ENTITY_STORAGE Meter@ { int Count {}; };\nclass Host@ : public ServerEntity { public: ptr<Meter@> _meters[2]; };", ""),
        ("behind_array_of_parts", "struct Meter@ { int Count {}; };\nstruct Part@ { ptr<Meter@> const Own; };\nclass Host@ : public ServerEntity { public: Part@ _parts[2]; };", "Meter@::Count, data behind Host@::_parts"),
        ("behind_view", "struct Meter@ { int Count {}; };\nclass Host@ : public ServerEntity { public: span<Meter@> _meters; };", "Meter@::Count, data behind Host@::_meters"),
        ("behind_view_of_constants", "struct Meter@ { int Count {}; };\nclass Host@ : public ServerEntity { public: span<const Meter@> _meters; };", ""),
        ("behind_reference", "struct Meter@ { int Count {}; };\nclass Host@ : public ServerEntity { public: reference_wrapper<Meter@> _meter; };", "Meter@::Count, data behind Host@::_meter"),
        ("in_union", "union Meter@ { int Count; float Share; };\nclass Host@ : public ServerEntity { public: ptr<Meter@> _meter; };", "Meter@::Count, data behind Host@::_meter"),
        ("in_union_that_never_changes", "union Meter@ { const int Count; const float Share; };\nclass Host@ : public ServerEntity { public: ptr<Meter@> _meter; };", ""),
        ("number", "class Host@ : public ServerEntity { public: ptr<int> _count; };", "no proof can follow a plain int, data behind Host@::_count"),
        ("number_that_never_changes", "class Host@ : public ServerEntity { public: ptr<const int> _count; };", ""),
        ("number_of_only_handle", "class Host@ : public ServerEntity { public: unique_ptr<int> _count; };", ""),
        ("number_of_shared_handle", "class Host@ : public ServerEntity { public: shared_ptr<int> _count; };", "a plain int, data behind Host@::_count"),
        ("list_of_numbers", "class Host@ : public ServerEntity { public: ptr<vector<int>> _lines; };", "a plain int, data behind Host@::_lines"),
        ("behind_two_pointers", "struct Meter@ { int Count {}; };\nstruct Part@ { ptr<Meter@> const Own; };\nclass Host@ : public ServerEntity { public: ptr<Part@> const _part; };", "Meter@::Count, data behind Host@::_part"),
        ("behind_guarded_pointer", "struct Meter@ { int Count {}; };\nclass Host@ : public ServerEntity { public: mutex _locker; ptr<Meter@> _meter FO_TSA_GUARDED_BY(_locker); };", "Meter@::Count, data behind Host@::_meter"),
        ("behind_pointer_to_guarded_object", "#define FO_TSA_PT_GUARDED_BY(...)\nstruct Meter@ { int Count {}; };\nclass Host@ : public ServerEntity { public: mutex _locker; ptr<Meter@> _meter FO_TSA_PT_GUARDED_BY(_locker); };", "the mark FO_TSA_PT_GUARDED_BY of _meter"),
        ("of_base", "struct Notes@ { int Count {}; };\nclass Host@ : public ServerEntity, public Notes@ { };", "Notes@::Count, data of a base of Host@"),
        ("with_mark", "struct FO_LTA_ENTITY_STORAGE Meter@ { int Count {}; };\nclass Host@ : public ServerEntity { public: ptr<Meter@> _meter; };", ""),
        ("under_other_names", "struct FO_LTA_ENTITY_STORAGE Meter@ { int Count {}; };\nclass Host@ : public ServerEntity { public: Meter@ _meter {}; vector<Meter@> _meters {}; };\nFO_SCRIPT_API void Job(ptr<Host@> self) { auto& [count] {self->_meter}; count++; }", "names for the parts of a storage object"),
        ("under_other_names_in_loop", "struct FO_LTA_ENTITY_STORAGE Meter@ { int Count {}; };\nclass Host@ : public ServerEntity { public: Meter@ _meter {}; vector<Meter@> _meters {}; };\nFO_SCRIPT_API void Job(ptr<Host@> self) { for (auto& [count] : self->_meters) { count++; } }", "names for the parts of a storage object"),
        ("names_of_a_copy", "struct FO_LTA_ENTITY_STORAGE Meter@ { int Count {}; };\nclass Host@ : public ServerEntity { public: Meter@ _meter {}; vector<Meter@> _meters {}; };\nFO_SCRIPT_API void Job(ptr<Host@> self) { auto [count] {self->_meter}; count++; }", ""),
        ("part_by_value", "struct Part@ { int Count {}; };\nclass Host@ : public ServerEntity { public: Part@ _part; };", ""),
        ("that_never_changes", "struct Meter@ { const int Count {}; };\nclass Host@ : public ServerEntity { public: ptr<Meter@> _meter; };", ""),
        ("with_lock_of_its_own", "struct Meter@ { atomic<int> Count; ptr<Meter@> const Next; };\nclass Host@ : public ServerEntity { public: ptr<Meter@> _meter; };", ""),
        ("in_array_with_locks", "struct Meter@ { atomic<int> Counts[2]; };\nclass Host@ : public ServerEntity { public: ptr<Meter@> _meter; };", ""),
        ("in_array_of_library_with_locks", "struct Meter@ { array<atomic<int>, 2> Counts; };\nclass Host@ : public ServerEntity { public: ptr<Meter@> _meter; };", ""),
        ("in_array_without_locks", "struct Meter@ { int Counts[2]; };\nclass Host@ : public ServerEntity { public: ptr<Meter@> _meter; };", "Meter@::Counts, data behind Host@::_meter"),
        ("array_with_locks", "class Host@ : public ServerEntity { public: int Get() const { return _counts[0].load(); } atomic<int> _counts[2]; };\nFO_SCRIPT_API int Job(ptr<Critter> self, ptr<Host@> host) { return host->Get(); }", ""),
        ("of_record_without_name", "struct Meter@ { struct { int Count {}; } Inner; };\nclass Host@ : public ServerEntity { public: ptr<Meter@> _meter; };", "no proof can follow Meter@::Inner, data behind Host@::_meter"),
        ("of_union_without_name", "struct Meter@ { union { int Count; float Share; }; };\nclass Host@ : public ServerEntity { public: ptr<Meter@> _meter; };", "no proof can follow Meter@::Count, data behind Host@::_meter"),
        ("of_derived_class", "class Meter@ { public: virtual int Read() = 0; };\nclass Host@ : public ServerEntity { public: unique_ptr<Meter@> _meter; };\nclass RealMeter@ : public Meter@ { public: int Read() override { return ++_count; } int _count {}; };", "RealMeter@::_count, data behind Host@::_meter"),
        ("of_derived_class_with_lock", "class Meter@ { public: virtual int Read() = 0; };\nclass Host@ : public ServerEntity { public: unique_ptr<Meter@> _meter; };\nclass RealMeter@ : public Meter@ { public: int Read() override { return _count.load(); } atomic<int> _count {}; };", ""),
        ("of_derived_class_elsewhere", "class Meter@ { public: virtual int Read() = 0; };\nclass Host@ : public ServerEntity { public: unique_ptr<Meter@> _meter; };\n$ELSEWHERE\nclass Meter@ { public: virtual int Read() = 0; };\nclass RealMeter@ : public Meter@ { public: int Read() override { return ++_count; } int _count {}; };", "RealMeter@::_count, data behind Host@::_meter"),
        ("of_derived_class_in_function", "class Meter@ { public: virtual int Read() = 0; };\nclass Host@ : public ServerEntity { public: unique_ptr<Meter@> _meter; };\nvoid Job() { class RealMeter@ : public Meter@ { public: int Read() override { return ++_count; } int _count {}; }; }", "RealMeter@::_count, data behind Host@::_meter"),
        ("of_derived_class_by_value", "class Meter@ { public: virtual int Read() { return 0; } };\nclass Host@ : public ServerEntity { public: Meter@ _meter; };\nclass RealMeter@ : public Meter@ { public: int Read() override { return ++_count; } int _count {}; };", ""),
        ("of_derived_class_with_mark", "class Meter@ { public: virtual int Read() = 0; };\nclass Host@ : public ServerEntity { public: unique_ptr<Meter@> _meter; };\nclass FO_LTA_ENTITY_STORAGE RealMeter@ : public Meter@ { public: int Read() override { return ++_count; } int _count {}; };", "RealMeter@ as a Meter@, data behind Host@::_meter"),
        ("of_derived_class_with_marked_base", "class FO_LTA_ENTITY_STORAGE Meter@ { public: virtual int Read() = 0; };\nclass Host@ : public ServerEntity { public: unique_ptr<Meter@> _meter; };\nclass RealMeter@ : public Meter@ { public: int Read() override { return ++_count; } int _count {}; };", ""),
        ("of_derived_class_beside_mutex", "class Meter@ { public: virtual int Read() = 0; mutex _locker; };\nclass Host@ : public ServerEntity { public: unique_ptr<Meter@> _meter; };\nclass RealMeter@ : public Meter@ { public: int Read() override { return ++_count; } int _count {}; };", ""),
        ("in_common", "class FO_LTA_ENTITY_STORAGE Meter@ { public: static inline int Total {}; };", "the static variable Total, which every Meter@ has in common"),
        ("of_unknown_type", "struct Veil@;\nclass Host@ : public ServerEntity { public: ptr<Veil@> _veil; };", "the field Host@::_veil, whose type does not tell which entities it leads to"),
        ("of_unknown_type_under_mutex", "struct Veil@;\nclass Host@ : public ServerEntity { public: mutex _locker; unique_ptr<Veil@> _veil FO_TSA_GUARDED_BY(_locker); };", "the field Host@::_veil, whose type does not tell which entities it leads to"),
        ("of_no_type", "class Host@ : public ServerEntity { public: void* _data {}; };", "the field Host@::_data, whose type does not tell which entities it leads to"),
        ("of_no_type_for_comparing", "class Host@ : public ServerEntity { public: atomic<const void*> _data; };", ""),
        ("of_any_type", "class Host@ : public ServerEntity { public: any _data; };", "the field Host@::_data, whose type does not tell which entities it leads to"),
        ("of_type_from_elsewhere", "struct Meter@;\nclass Host@ : public ServerEntity { public: unique_ptr<Meter@> _meter; };\n$ELSEWHERE\nstruct Meter@ { int Count {}; };", "Meter@::Count, data behind Host@::_meter"),
        ("of_type_from_elsewhere_with_lock", "struct Meter@;\nclass Host@ : public ServerEntity { public: unique_ptr<Meter@> _meter; };\n$ELSEWHERE\nstruct Meter@ { atomic<int> Count {}; };", ""),
        ("of_type_from_elsewhere_under_mutex", "struct Meter@;\nclass Host@ : public ServerEntity { public: mutex _locker; unique_ptr<Meter@> _meter FO_TSA_GUARDED_BY(_locker); };\n$ELSEWHERE\nstruct Meter@ { int Count {}; };", ""),
        ("of_type_from_elsewhere_that_shares", "struct Part@;\nclass Host@ : public ServerEntity { public: mutex _locker; unique_ptr<Part@> _part FO_TSA_GUARDED_BY(_locker); };\n$ELSEWHERE\nstruct Meter@ { int Count {}; };\nstruct Part@ { shared_ptr<Meter@> Own; };", "Meter@::Count, data behind Host@::_part"),
        ("of_constant_from_elsewhere", "struct Meter@;\nclass Host@ : public ServerEntity { public: ptr<const Meter@> _meter; };\n$ELSEWHERE\nstruct Meter@ { int Count {}; };", ""),
        ("of_union_from_elsewhere", "union Meter@;\nclass Host@ : public ServerEntity { public: ptr<Meter@> _meter; };\n$ELSEWHERE\nunion Meter@ { int Count; float Share; };", "Meter@::Count, data behind Host@::_meter"),
        ("of_template_from_elsewhere", "template<typename T> struct Meter@;\nclass Host@ : public ServerEntity { public: unique_ptr<Meter@<int>> _meter; };\n$ELSEWHERE\ntemplate<typename T> struct Meter@ { T Count {}; };", "Meter@::Count, data behind Host@::_meter"),
        ("of_template_from_elsewhere_with_lock", "template<typename T> struct Meter@;\nclass Host@ : public ServerEntity { public: unique_ptr<Meter@<int>> _meter; };\n$ELSEWHERE\ntemplate<typename T> struct Meter@ { atomic<T> Count {}; };", ""),
        ("of_specialization_from_elsewhere", "template<typename T> struct Meter@;\nclass Host@ : public ServerEntity { public: unique_ptr<Meter@<int>> _meter; };\n$ELSEWHERE\ntemplate<typename T> struct Meter@ { atomic<T> Count {}; };\ntemplate<> struct Meter@<int> { int Total {}; };", "Meter@::Total, data behind Host@::_meter"),
        # Nothing here needs such an instance as a whole, and its template only knows the fields that have no argument in their types
        ("in_template", "struct Meter@ { int Count {}; };\ntemplate<typename T> class FO_LTA_ENTITY_STORAGE Grid@ { public: unique_ptr<T> _cells; ptr<Meter@> _meter; };\nclass Host@ : public ServerEntity { public: unique_ptr<Grid@<int>> _grid; };", "Meter@::Count, data behind Grid@::_meter"),
        ("of_argument_in_template", "template<typename T> class FO_LTA_ENTITY_STORAGE Grid@ { public: unique_ptr<T> _cells; };\nclass Host@ : public ServerEntity { public: unique_ptr<Grid@<int>> _grid; };", ""),
        ("of_base_from_elsewhere", "struct Meter@;\nstruct Notes@ { atomic<Meter@*> Own {}; };\nclass Host@ : public ServerEntity, public Notes@ { };\n$ELSEWHERE\nstruct Meter@ { int Count {}; };", "Meter@::Count, data of a base of Host@"),
        ("of_base_from_elsewhere_with_lock", "struct Meter@;\nstruct Notes@ { atomic<Meter@*> Own {}; };\nclass Host@ : public ServerEntity, public Notes@ { };\n$ELSEWHERE\nstruct Meter@ { atomic<int> Count {}; };", ""),
        ("of_storage_from_elsewhere", "struct Meter@;\nclass Host@ : public ServerEntity { public: unique_ptr<Meter@> _meter; };\n$ELSEWHERE\nstruct FO_LTA_ENTITY_STORAGE Meter@ { int Count {}; };", ""),
        ("of_entity_from_elsewhere", "class Guest@;\nclass Host@ : public ServerEntity { public: refcount_nptr<Guest@> _guest; };\n$ELSEWHERE\nclass Guest@ : public ServerEntity { public: int Count {}; };", ""),
        ("of_type_two_files_away", "struct Part@;\nclass Host@ : public ServerEntity { public: unique_ptr<Part@> _part; };\n$ELSEWHERE\nstruct Meter@;\nstruct Part@ { atomic<Meter@*> Own {}; };\n$ELSEWHERE\nstruct Meter@ { int Count {}; };", "Meter@::Count, data behind Host@::_part"),
        ("behind_constant_two_files_away", "struct Part@;\nclass Host@ : public ServerEntity { public: unique_ptr<Part@> _part; };\n$ELSEWHERE\nstruct Meter@;\nstruct Part@ { const unique_ptr<Meter@> Own; };\n$ELSEWHERE\nstruct Meter@ { int Count {}; };", "Meter@::Count, data behind Host@::_part"),
        ("behind_constant_two_files_away_with_lock", "struct Part@;\nclass Host@ : public ServerEntity { public: unique_ptr<Part@> _part; };\n$ELSEWHERE\nstruct Meter@;\nstruct Part@ { const unique_ptr<Meter@> Own; };\n$ELSEWHERE\nstruct Meter@ { atomic<int> Count {}; };", ""),
        ("of_unknown_type_two_files_away", "struct Part@;\nclass Host@ : public ServerEntity { public: unique_ptr<Part@> _part; };\n$ELSEWHERE\nstruct Meter@;\nstruct Part@ { atomic<Meter@*> Own {}; };", "the field Host@::_part, whose type does not tell which entities it leads to"),
        ("in_every_new_object", "struct Slot@ { ptr<Critter> Who {make_refcounted<Critter>()}; };", "an entity that every new Slot@ has in its field Who"),
    ]),
    # What all threads have in common needs a lock with a name, whomever it belongs to
    "common": (REFUSED, [
        ("number_of_function", "void Job() { static int calls {}; calls++; }", "the static variable calls, which all threads have in common"),
        ("constant_of_function", "int Job() { static const int calls {5}; return calls; }", ""),
        ("handle_of_function", "struct Notes@ { int Last {}; };\nvoid Job(int id) { static const shared_ptr<Notes@> notes {}; notes->Last = id; }", "the static variable notes, which all threads have in common, with Last in it"),
        ("handle_of_function_to_constant", "struct Notes@ { int Last {}; };\nint Job() { static const shared_ptr<const Notes@> notes {}; return notes->Last; }", ""),
        ("list_of_ways", "struct Notes@ { int Last {}; };\nvoid Job(int id) { static const vector<Notes@*> list {}; list[0]->Last = id; }", "the static variable list, which all threads have in common, with Last in it"),
        ("list_of_ways_to_constants", "struct Notes@ { int Last {}; };\nint Job() { static const vector<const Notes@*> list {}; return list[0]->Last; }", ""),
        ("number_of_thread", "void Job() { static thread_local int calls {}; calls++; }", ""),
        ("atomic_of_function", "void Job() { static atomic<int> calls {}; calls.store(1); }", ""),
        ("number_of_file", "static int Seen@ {};\nvoid Job() { Seen@ = 1; }", "the static variable Seen@, which all threads have in common"),
        ("number_of_file_with_mutex", "static mutex Locker@ {};\nstatic int Seen@ FO_TSA_GUARDED_BY(Locker@) {};\nvoid Job() { scoped_lock locker {Locker@}; Seen@ = 1; }", ""),
        ("global_data", "struct Desk@ { vector<int> Seen {}; };\nstatic global_data::instance<Desk@> TheDesk@ {};\nvoid Job(int id) { TheDesk@->Seen.emplace_back(id); }", "the static variable TheDesk@, which all threads have in common, with Seen in it; make it const, thread_local or atomic, or name its mutex with FO_TSA_GUARDED_BY"),
        ("global_data_with_mutex", "struct Desk@ { mutex Locker {}; vector<int> Seen FO_TSA_GUARDED_BY(Locker) {}; };\nstatic global_data::instance<Desk@> TheDesk@ {};\nvoid Job(int id) { scoped_lock locker {TheDesk@->Locker}; TheDesk@->Seen.emplace_back(id); }", ""),
        ("number_of_variable_template", "template<typename T> inline int Seen@ {};\nvoid Job() { Seen@<int>++; }", "the static variable Seen@, which all threads have in common"),
        ("number_of_variable_template_of_thread", "template<typename T> inline thread_local int Seen@ {};\nvoid Job() { Seen@<int>++; }", ""),
        ("names_for_parts", "struct Size@ { int Wide; int High; };\nvoid Job() { static auto [wide, high] {Size@ {1, 2}}; wide++; }", "the static variable [wide, high], which all threads have in common"),
        ("names_for_constant_parts", "struct Size@ { int Wide; int High; };\nint Job() { static const auto [wide, high] {Size@ {1, 2}}; return wide; }", ""),
        ("names_for_parts_of_thread", "struct Size@ { int Wide; int High; };\nvoid Job() { static thread_local auto [wide, high] {Size@ {1, 2}}; wide++; }", "names for the parts of a thread_local object"),
        ("object_without_data", "struct Quiet@ { int Get() const { return 5; } };\nint Job() { static Quiet@ quiet {}; return quiet.Get(); }", ""),
        ("object_with_data", "struct Loud@ { int Get() { return ++Calls; } int Calls {}; };\nint Job() { static Loud@ loud {}; return loud.Get(); }", "the static variable loud, which all threads have in common"),
        ("constant_object_that_remembers", "struct Table@ { int Find(int id) const { return Last = id; } mutable int Last {}; };\nint Job(int id) { static const Table@ table {}; return table.Find(id); }", "the static variable table, which all threads have in common, with Last in it"),
        ("constant_object_that_remembers_atomically", "struct Table@ { int Find(int id) const { Last.store(id); return id; } mutable atomic<int> Last {}; };\nint Job(int id) { static const Table@ table {}; return table.Find(id); }", ""),
        ("array_of_constants", "static const int Sizes@[] {1, 2, 3};\nint Job() { return Sizes@[1]; }", ""),
        ("array_of_file", "static int Sizes@[] {1, 2, 3};\nvoid Job() { Sizes@[1] = 5; }", "the static variable Sizes@, which all threads have in common"),
        ("object_with_own_mutex", "class Desk@ { public: void Add() { scoped_lock locker {_locker}; _count++; } private: mutex _locker {}; int _count FO_TSA_GUARDED_BY(_locker) {}; };\nvoid Job() { static Desk@ desk {}; desk.Add(); }", ""),
        ("object_with_half_a_mutex", "class Desk@ { public: void Add() { scoped_lock locker {_locker}; _count++; } int Seen {}; private: mutex _locker {}; int _count FO_TSA_GUARDED_BY(_locker) {}; };\nvoid Job() { static Desk@ desk {}; desk.Add(); }", "the static variable desk, which all threads have in common"),
        ("objects_with_own_mutex", "class Desk@ { public: void Add() { scoped_lock locker {_locker}; _count++; } private: mutex _locker {}; int _count FO_TSA_GUARDED_BY(_locker) {}; };\nstruct Room@ { Desk@ First {}; Desk@ Others[2] {}; };\nvoid Job() { static Room@ room {}; room.First.Add(); }", ""),
        ("objects_with_own_mutex_beside_number", "class Desk@ { public: void Add() { scoped_lock locker {_locker}; _count++; } private: mutex _locker {}; int _count FO_TSA_GUARDED_BY(_locker) {}; };\nstruct Room@ { Desk@ First {}; int Seen {}; };\nvoid Job() { static Room@ room {}; room.Seen++; }", "the static variable room, which all threads have in common, with Seen in it"),
        ("object_with_open_base", "struct Seat@ { int Seen {}; };\nclass Desk@ : public Seat@ { public: int Get() const { return 5; } };\nint Job() { static Desk@ desk {}; return desk.Get(); }", "the static variable desk, which all threads have in common"),
        ("constant_reference", "int Job(const int& given) { static const int& first {given}; return first; }", ""),
        ("reference", "void Job(int& given) { static int& first {given}; first = 1; }", "the static variable first, which all threads have in common"),
        ("member_of_class", "struct Book@ { static int Count; };\nint Book@::Count {};\nvoid Job() { Book@::Count++; }", "the static variable Count, which all threads have in common"),
        ("member_of_class_template", "struct Table@ { int Find(int id) const { return Last = id; } mutable int Last {}; };\ntemplate<typename T> struct Book@ { static inline const T Whole {}; };\nint Job(int id) { return Book@<Table@>::Whole.Find(id); }", "the static variable Whole, which all threads have in common, with Last in it"),
        ("constant_member_of_class_template", "struct Table@ { int Find(int id) const { return Last + id; } int Last {}; };\ntemplate<typename T> struct Book@ { static inline const T Whole {}; };\nint Job(int id) { return Book@<Table@>::Whole.Find(id); }", ""),
        ("list_of_function", "void Job() { static vector<int> list {}; list.emplace_back(1); }", "the static variable list, which all threads have in common"),
        ("union_without_name", "struct Slot@ { union { int Number; float Share; }; };\nstatic Slot@ Shared@ {};\nvoid Job() { Shared@.Number++; }", "the static variable Shared@, which all threads have in common"),
        ("record_without_name", "struct Slot@ { struct { int Wide; int High; }; };\nstatic Slot@ Shared@ {};\nvoid Job() { Shared@.Wide++; }", "the static variable Shared@, which all threads have in common"),
        # The mark says that the handle stays, but nothing about what it leads to
        ("marked_handle", "struct Notes@ { vector<int> Lines {}; };\nclass Desk@ { public: void Add(int id) { _notes->Lines.emplace_back(id); } FO_LTA_ANY_THREAD unique_ptr<Notes@> _notes {}; };\nstatic Desk@ Shared@ {};\nvoid Job(int id) { Shared@.Add(id); }", "the static variable Shared@, which all threads have in common, with _notes in it"),
        ("marked_handle_to_constant", "struct Notes@ { vector<int> Lines {}; };\nclass Desk@ { public: bool IsEmpty() const { return _notes->Lines.empty(); } FO_LTA_ANY_THREAD unique_ptr<const Notes@> _notes {}; };\nstatic Desk@ Shared@ {};\nbool Job() { return Shared@.IsEmpty(); }", ""),
        ("marked_number", "struct Desk@ { FO_LTA_ANY_THREAD int Limit {5}; };\nstatic Desk@ Shared@ {};\nint Job() { return Shared@.Limit; }", ""),
        # An heir that nobody sees here may have data that changes
        ("handle_to_open_class", "class Rule@ { public: virtual ~Rule@() = default; virtual int Pick() const = 0; };\nstatic const unique_ptr<const Rule@> Shared@ {};\nint Job() { return Shared@->Pick(); }", "with what it leads to; make all that it leads to const as well, and a class with virtual methods final"),
        ("handle_to_final_class", "class Rule@ { public: virtual ~Rule@() = default; virtual int Pick() const = 0; };\nclass Own@ final : public Rule@ { public: int Pick() const override { return 5; } };\nstatic const unique_ptr<const Own@> Shared@ {};\nint Job() { return Shared@->Pick(); }", ""),
        ("open_class_by_value", "class Rule@ { public: virtual ~Rule@() = default; virtual int Pick() const = 0; };\nclass Own@ : public Rule@ { public: int Pick() const override { return 5; } };\nstatic const Own@ Shared@ {};\nint Job() { return Shared@.Pick(); }", ""),
    ]),
    # The scripts of an event get its entity, which only the name of the field tells
    "events": (REFUSED, [
        ("by_field", "void Job(ptr<Critter> cr) { cr->OnMove.Fire(1); }", ""),
        ("by_reference", "void Job(ptr<Critter> cr) { auto& event {cr->OnMove}; event.Fire(1); }", "an event that has another name than that of its field"),
        ("by_pointer", "void Job(ptr<Critter> cr) { auto* event {&cr->OnMove}; event->Fire(1); }", "an event that has another name than that of its field"),
        ("by_template", "template<typename T> static void Tell@(T& event) { event.Fire(1); }\nvoid Job(ptr<Critter> cr) { Tell@(cr->OnMove); }", "an event that has another name than that of its field"),
    ]),
    # Any thread reads a field with this mark, so it gets its value before anybody else knows the object
    "settled": (REFUSED, [
        ("by_constructor", "class Rule@ { public: explicit Rule@(int limit) { _limit = limit; } FO_LTA_ANY_THREAD int _limit {}; };", ""),
        ("by_method", "class Rule@ { public: void Raise() { _limit++; } FO_LTA_ANY_THREAD int _limit {}; };", "a change of Rule@::_limit, which any thread reads without a lock"),
        ("by_function", "struct Rule@ { FO_LTA_ANY_THREAD int Limit {}; };\nstatic void Fill@(Rule@& rule) { rule.Limit = 7; }", "a change of Rule@::Limit"),
        ("of_own_object", "struct Rule@ { FO_LTA_ANY_THREAD int Limit {}; };\nstatic Rule@ Make@() { Rule@ rule {}; rule.Limit = 7; return rule; }", ""),
        ("of_shared_object", "struct Rule@ { FO_LTA_ANY_THREAD int Limit {}; };\nstatic int Load@() { static Rule@ rule {}; rule.Limit = 7; return rule.Limit; }", "a change of Rule@::Limit"),
        ("array", "class Rule@ { public: int Get(int index) const { return _limits[index]; } FO_LTA_ANY_THREAD int _limits[4] {}; };", "who changes the elements of Rule@::_limits, an array for all threads"),
        ("by_lambda_of_constructor", "class Rule@ { public: Rule@() { auto set {[this]() { _limit = 1; }}; set(); } FO_LTA_ANY_THREAD int _limit {}; };", "a change of Rule@::_limit"),
        ("behind_pointer", "struct Rule@ { FO_LTA_ANY_THREAD int Limit {}; };\nclass Host@ { public: explicit Host@(ptr<Rule@> rule) : _rule {rule} { _rule->Limit = 1; } ptr<Rule@> _rule; };", "a change of Rule@::Limit"),
    ]),
    # Any thread may change the link from a part to its owner, but only under the mutex of the owner
    "links": (LOCK_RULES, [
        ("read_under_shared_lock", "$HOST refcount_nptr<Guest@> Take() const { shared_lock locker {_locker}; return try_hold_ref(_guestOf@.load()); } void Cut() { unique_lock locker {_locker}; _guestOf@.store(nullptr); } $LINK\nvoid Job(FO_LTA_ACCEPTS_DESTROYED ptr<Host@> host) { Post([host]() FO_DEFERRED { if (refcount_nptr<Guest@> guest {host->Take()}) { guest->Tell(); } }); }", ""),
        ("cut_under_shared_lock", "$HOST refcount_nptr<Guest@> Take() const { shared_lock locker {_locker}; return try_hold_ref(_guestOf@.load()); } void Cut() { shared_lock locker {_locker}; _guestOf@.store(nullptr); } $LINK\nFO_SCRIPT_API void Job(ptr<Host@> self) { self->Cut(); }", "without the mutex that is held here"),
        ("cut_after_unlock", "$HOST refcount_nptr<Guest@> Take() const { shared_lock locker {_locker}; return try_hold_ref(_guestOf@.load()); } void Cut() { unique_lock locker {_locker}; locker.unlock(); _guestOf@.store(nullptr); } $LINK\nFO_SCRIPT_API void Job(ptr<Host@> self) { self->Cut(); }", "without the mutex that is held here"),
        ("cut_under_other_mutex", "$HOST refcount_nptr<Guest@> Take() const { shared_lock locker {_locker}; return try_hold_ref(_guestOf@.load()); } void Cut() { unique_lock locker {_other}; _guestOf@.store(nullptr); } mutable shared_mutex _other {}; $LINK\nFO_SCRIPT_API void Job(ptr<Host@> self) { self->Cut(); }", "without the mutex that is held here"),
        ("cut_under_mutex_of_other_object", "$HOST refcount_nptr<Guest@> Take() const { shared_lock locker {_locker}; return try_hold_ref(_guestOf@.load()); } void Cut(const Host@& other) { unique_lock locker {other._locker}; _guestOf@.store(nullptr); } $LINK\nFO_SCRIPT_API void Job(ptr<Host@> self, ptr<Host@> other) { self->Cut(*other); }", "without the mutex that is held here"),
        ("cut_under_mutex_of_former_object", "$HOST refcount_nptr<Guest@> Take() const { shared_lock locker {_locker}; return try_hold_ref(_guestOf@.load()); } $LINK\nFO_SCRIPT_API void Job(ptr<Host@> self, ptr<Host@> other) { nptr<Host@> host {other}; unique_lock locker {host->_locker}; host = self; host->_guestOf@.store(nullptr); }", "without the mutex that is held here"),
        ("given_by_reference", "$HOST $LINK\nstatic void Cut@(atomic<Guest@*>& link) { link.store(nullptr); }\nFO_SCRIPT_API void Job(ptr<Host@> self) { Cut@(self->_guestOf@); }", "it is a link, which only load, store and exchange may touch"),
    ]),
    # A part that has lost its holder has no lock but its own
    "holders": (LOCK_RULES, [
        ("cut_in_nested_scope", "FO_SCRIPT_API void Job(ptr<Critter> self) { $ITEM { ScopedSyncContext locks {}; EnsureEntitySynced(item.get()); item->SetParent(nullptr); } item->Use(); }", NESTED),
        ("cut_in_scope_of_callee", "static void Free@(ptr<Item> item) { ScopedSyncContext locks {}; EnsureEntitySynced(item.get()); item->SetParent(nullptr); }\nFO_SCRIPT_API void Job(ptr<Critter> self) { $ITEM Free@(item.take_not_null()); item->Use(); }", "what Free@ has left of its cover"),
        ("cut_by_other_name", "FO_SCRIPT_API void Job(ptr<Critter> self) { $ITEM nptr<Item> same {self->GetItem()}; { ScopedSyncContext locks {}; EnsureEntitySynced(same.get()); same->SetParent(nullptr); } item->Use(); }", NESTED),
        ("cut_in_list", "FO_SCRIPT_API void Job(ptr<Critter> self) { vector<ptr<Item>> all {self->GetItems()}; { ScopedSyncContext locks {}; if (nptr<Item> first {self->GetItem()}) { EnsureEntitySynced(first.get()); first->SetParent(nullptr); } } all[0]->Use(); }", NESTED),
        ("cut_and_locked_again", "FO_SCRIPT_API void Job(ptr<Critter> self) { $ITEM ScopedSyncContext locks {}; EnsureEntitySynced(item.get()); item->SetParent(nullptr); item->Use(); }", ""),
    ]),
    # A new entity belongs to its maker until somebody else can find it
    "new": (LOCK_RULES, [
        ("kept_in_record", "struct Keeper@ { nptr<Critter> Leader {}; };\nvoid Job() { Keeper@ keeper {}; ptr<Critter> cr {make_refcounted<Critter>()}; keeper.Leader = cr; cr->Move(); }", ""),
        ("kept_in_object", "struct Keeper@ { nptr<Critter> Leader {}; };\nvoid Job(ptr<Keeper@> keeper) { ptr<Critter> cr {make_refcounted<Critter>()}; keeper->Leader = cr; cr->Move(); }", "others can find it in Leader at line"),
        ("kept_in_list_of_caller", "static void Fill@(vector<ptr<Critter>>& crowd) { ptr<Critter> cr {make_refcounted<Critter>()}; crowd.emplace_back(cr); cr->Move(); }", "others can find it in crowd at line"),
        ("kept_in_global", "static nptr<Critter> Leader@ {};\nvoid Job() { ptr<Critter> cr {make_refcounted<Critter>()}; Leader@ = cr; cr->Move(); }", "others can find it in Leader@ at line"),
        ("kept_by_callback", "void Job(Queue& queue) { ptr<Critter> cr {make_refcounted<Critter>()}; queue.Add([held = cr]() { held->GetId(); }); cr->Move(); }", "others can find it in a callback that runs later at line"),
    ]),
    # Nobody knows who has written into a variable that all threads share, or what a function does that no file shows
    "unknown": (LOCK_RULES, [
        ("given_to_unread_function", "void Keep@(SyncContext& locks);\nvoid Job(SyncContext& locks) { Keep@(locks); }", "goes to a function whose body nobody has read"),
        ("global", "inline nptr<Critter> Last@ {};\nvoid Job() { if (Last@) { Last@->Move(); } }", "field Last@"),
        ("global_callback", "static function<void()> Later@ {};\nstatic void Keep@(ptr<Critter> cr) { Later@ = [cr]() { cr->Move(); }; }", "captured by a callback that runs later"),
        ("static_variable", "void Job(ptr<Critter> cr) { static nptr<Critter> last {}; if (last) { last->Move(); } last = cr; }", "field last"),
        ("engine", "extern ptr<Server> Engine@;\nint Job() { return Engine@->GetValue(); }", "no analyzed code calls it and could hold the Game lock"),
        ("settled_field", "class Tag@ : public ServerEntity { public: FO_LTA_ANY_THREAD ptr<Critter> Owner; };\nvoid Job(ptr<Tag@> tag) { tag->Owner->Move(); }", "field Owner"),
        ("initial_value", "static int Turn@(ptr<Critter> cr) { cr->Move(); return 1; }\nstruct Mover@ { ptr<Critter> Who; int Count {Turn@(Who)}; };", "field Who"),
        ("field_of_union", "class Slot@ : public ServerEntity { public: union { int _number; float _fraction; }; };\nint Job(ptr<Server> server) { nptr<Slot@> slot {server->FindEntity(1).dyn_cast<Slot@>()}; return slot ? slot->_number : 0; }", "the result of Server::FindEntity"),
        ("function_without_body", "void Hidden@(ptr<Critter> cr);\nvoid Job(ptr<Server> server) { $FIND Hidden@(cr.take_not_null()); }", FOUND),
        ("result_of_function_without_body", "nptr<Critter> Hidden@();\nvoid Job() { if (nptr<Critter> cr {Hidden@()}) { cr->Move(); } }", "the result of Hidden@"),
    ]),
    # An entity in something else ends like any other
    "kept": (LIFE_RULES, [
        ("optional", "void Job(optional<ptr<Critter>> chosen) { Scripts(); (*chosen)->Move(); }", "an element of chosen may be destroyed meanwhile"),
        ("tuple", "void Job(ptr<Critter> cr) { tuple<int, ptr<Critter>> both {1, cr}; Scripts(); get<1>(both)->Move(); }", "an element of both may be destroyed meanwhile"),
        ("iterator", "void Job(deque<ptr<Critter>>& line) { auto it {line.begin()}; Scripts(); (*it)->Move(); }", "an element of it may be destroyed meanwhile"),
        ("pair_taken_apart", "void Job(vector<pair<ptr<Critter>, int>>& list) { for (auto& [cr, count] : list) { Scripts(); cr->Move(); } }", "cr may be destroyed meanwhile"),
        ("record_without_name", "struct Note@ { ptr<Critter> Who; int Count {}; };\nstatic void Look@(const Note@& note) { note.Who->Move(); }\nvoid Job(ptr<Critter> cr) { Scripts(); Look@(Note@ {cr, 1}); }", "Who may be destroyed meanwhile"),
        ("record_without_name_checked", "struct Note@ { ptr<Critter> Who; int Count {}; };\nstatic void Look@(const Note@& note) { note.Who->Move(); }\nvoid Job(ptr<Critter> cr) { Scripts(); if (cr->IsDestroyed()) { return; } Look@(Note@ {cr, 1}); }", ""),
        ("ended_in_loop", "void Job(vector<ptr<Critter>> all, ptr<Critter> next) { for (int i = 0; i < 2; i++) { for (ptr<Critter> cr : all) { cr->Move(); cr->MarkAsDestroyed(); cr = next; } } }", "Entity::MarkAsDestroyed at line"),
        ("ended_once", "void Job(vector<ptr<Critter>> all, ptr<Critter> next) { for (ptr<Critter> cr : all) { cr->Move(); cr->MarkAsDestroyed(); cr = next; } }", ""),
    ]),
    # A ban holds as long as its variable, wherever that stands
    "bans": (LIFE_RULES, [
        ("only_statement", "void Job(ptr<Critter> cr, bool flag) { if (flag) WorldChangeBan ban {}; Scripts(); cr->Move(); }", "cr may be destroyed meanwhile"),
        ("in_head_of_if", "void Job(ptr<Critter> cr) { if (WorldChangeBan ban {}; true) { Scripts(); cr->Move(); } }", ""),
        ("in_head_of_if_ended", "void Job(ptr<Critter> cr) { if (WorldChangeBan ban {}; true) { cr->Move(); } Scripts(); cr->Move(); }", "cr may be destroyed meanwhile"),
        ("in_optional", "void Job(ptr<Critter> cr) { optional<WorldChangeBan> ban {}; Scripts(); cr->Move(); }", "cr may be destroyed meanwhile"),
        ("in_field_of_guard", "struct Calm@ { WorldChangeBan Ban {}; };\nvoid Job(ptr<Critter> cr) { { Calm@ calm {}; cr->Move(); } Scripts(); cr->Move(); }", "cr may be destroyed meanwhile"),
    ]),
    # A reason speaks for the line that it stands in or before, and for nothing else
    "reasons": (LIFE_RULES, [
        ("first_of_two_uses", "void Job(ptr<Critter> cr) { Scripts();\n    // FO_LTA_SUPPRESS: this method reads only what never changes\n    cr->Move();\n    cr->Move(); }", "cr may be destroyed meanwhile"),
        ("other_entity", "void Job(ptr<Critter> cr, ptr<Critter> other) { Scripts();\n    cr->Move(); // FO_LTA_SUPPRESS: the caller holds this one for good\n    other->Move(); }", "other may be destroyed meanwhile"),
        ("both_uses", "void Job(ptr<Critter> cr, ptr<Critter> other) { Scripts();\n    cr->Move(); // FO_LTA_SUPPRESS: the caller holds this one for good\n    // FO_LTA_SUPPRESS: and that one as well\n    other->Move(); }", ""),
    ]),
    # All names of an entity end together, also those that have got another value by now
    "ended": (LIFE_RULES, [
        ("under_other_name", "void Job(ptr<Critter> cr, ptr<Critter> two) { nptr<Critter> last {cr}; cr->MarkAsDestroyed(); cr = two; last->Move(); }", "last may be destroyed meanwhile"),
        ("under_second_name", "void Job(ptr<Critter> cr, ptr<Critter> two) { nptr<Critter> last {cr}; last->MarkAsDestroyed(); last = two; cr->Move(); }", "cr may be destroyed meanwhile"),
        ("element_of_last_pass", "void Job(vector<ptr<Critter>> all) { nptr<Critter> last {}; for (ptr<Critter> cr : all) { if (last) { last->Move(); } last = cr; cr->MarkAsDestroyed(); } }", "last may be destroyed meanwhile"),
        ("asked_after_end", "void Job(ptr<Critter> cr) { nptr<Critter> last {cr}; cr->MarkAsDestroyed(); if (last->IsDestroyed()) { return; } last->Move(); }", ""),
        ("once_in_each_pass", "void Job(vector<ptr<Critter>> all) { for (ptr<Critter> cr : all) { ptr<Critter> held {cr}; held->MarkAsDestroyed(); } }", ""),
    ]),
    # What a link leads to is covered only while the link is, whatever keeps it, and a link has only one name
    "led": (LOCK_RULES, [
        ("into_record", "$HOST Guest@* GetGuest() const { return _guestOf@.load(); } $LINK\nstruct Note@ { Guest@* Who; int Order; };\nFO_SCRIPT_API void Job(ptr<Host@> self) { Note@ note {self->GetGuest(), 1}; Scripts(); if (note.Who) { note.Who->Tell(); } }", "it may have lost its cover (Scripts"),
        ("into_record_used_at_once", "$HOST Guest@* GetGuest() const { return _guestOf@.load(); } $LINK\nstruct Note@ { Guest@* Who; int Order; };\nFO_SCRIPT_API void Job(ptr<Host@> self) { Note@ note {self->GetGuest(), 1}; if (note.Who) { note.Who->Tell(); } }", ""),
        ("into_record_later", "$HOST Guest@* GetGuest() const { return _guestOf@.load(); } $LINK\nstruct Note@ { nptr<Guest@> Who; int Order; };\nvoid Job(FO_LTA_ACCEPTS_DESTROYED ptr<Host@> host) { Post([host]() FO_DEFERRED { Note@ note {host->GetGuest(), 1}; if (note.Who) { note.Who->Tell(); } }); }", "captured by a callback that runs later"),
        ("asked_for_null", "$HOST $LINK\nvoid Job(FO_LTA_ACCEPTS_DESTROYED ptr<Host@> host) { Post([host]() FO_DEFERRED { nptr<Guest@> guest {host->_guestOf@.load()}; if (guest) { return; } }); }", ""),
        ("by_reference", "$HOST $LINK\nvoid Job(FO_LTA_ACCEPTS_DESTROYED ptr<Host@> host) { Post([host]() FO_DEFERRED { auto& link {host->_guestOf@}; link.store(nullptr); }); }", "it is a link, which only load, store and exchange may touch"),
        ("by_pointer", "$HOST $LINK\nvoid Job(FO_LTA_ACCEPTS_DESTROYED ptr<Host@> host) { Post([host]() FO_DEFERRED { atomic<Guest@*>* link {&host->_guestOf@}; link->store(nullptr); }); }", "it is a link, which only load, store and exchange may touch"),
        ("by_method", "$HOST atomic<Guest@*>& Link() { return _guestOf@; } $LINK", "it is a link, which only load, store and exchange may touch"),
    ]),
    # Who takes the holder of an entity away takes it from every name of the entity, also from those that he does not know
    "doubles": (LOCK_RULES, [
        ("list", "FO_SCRIPT_API void Job(ptr<Critter> self) { vector<ptr<Item>> all {self->GetItems()}; { ScopedSyncContext locks {}; if (nptr<Item> first {self->GetItem()}) { EnsureEntitySynced(first.get()); first->SetParent(nullptr); } } for (ptr<Item> item : all) { item->Use(); } }", NESTED),
        ("taken_by_callee", "static void Free@(ptr<Critter> cr) { if (nptr<Item> first {cr->GetItem()}) { ScopedSyncContext locks {}; EnsureEntitySynced(first.get()); first->SetParent(nullptr); } }\nFO_SCRIPT_API void Job(ptr<Critter> self) { $ITEM Free@(self); item->Use(); }", "what Free@ has left of others"),
        ("taken_by_callee_of_callee", "static void Inner@(ptr<Critter> cr) { if (nptr<Item> first {cr->GetItem()}) { ScopedSyncContext locks {}; EnsureEntitySynced(first.get()); first->SetParent(nullptr); } }\nstatic void Free@(ptr<Critter> cr) { Inner@(cr); }\nFO_SCRIPT_API void Job(ptr<Critter> self) { $ITEM Free@(self); item->Use(); }", "what Free@ has left of others"),
        ("taken_from_argument", "static void Free@(ptr<Critter> cr, ptr<Item> item) { item->Use(); if (nptr<Item> first {cr->GetItem()}) { ScopedSyncContext locks {}; EnsureEntitySynced(first.get()); first->SetParent(nullptr); } }\nFO_SCRIPT_API void Job(ptr<Critter> self) { $ITEM Free@(self, item.take_not_null()); item->Use(); }", "what Free@ has left of others"),
        ("taken_in_scope_of_caller", "static void Free@(ptr<Critter> cr) { if (nptr<Item> first {cr->GetItem()}) { EnsureEntitySynced(first.get()); first->SetParent(nullptr); } }\nFO_SCRIPT_API void Job(ptr<Critter> self) { $ITEM { ScopedSyncContext locks {}; Free@(self); } item->Use(); }", NESTED),
        ("taken_and_locked", "static void Free@(ptr<Critter> cr) { if (nptr<Item> first {cr->GetItem()}) { EnsureEntitySynced(first.get()); first->SetParent(nullptr); } }\nFO_SCRIPT_API void Job(ptr<Critter> self) { $ITEM Free@(self); item->Use(); }", ""),
        ("taken_before", "static void Free@(ptr<Critter> cr) { if (nptr<Item> first {cr->GetItem()}) { ScopedSyncContext locks {}; EnsureEntitySynced(first.get()); first->SetParent(nullptr); } }\nFO_SCRIPT_API void Job(ptr<Critter> self) { Free@(self); $ITEM item->Use(); self->Move(); }", ""),
        ("new_one_given", "static void Give@(ptr<Critter> cr) { ScopedSyncContext locks {}; ptr<Item> made {make_refcounted<Item>()}; made->SetParent(cr.get()); }\nFO_SCRIPT_API void Job(ptr<Critter> self) { $ITEM Give@(self); item->Use(); }", ""),
    ]),
    # A new entity goes to a place that has a name, or the proofs would go on with the old one
    "places": (REFUSED, [
        ("list_behind_a_handle", "FO_SCRIPT_API void Job(ptr<Critter> self) { auto all {make_unique<vector<ptr<Critter>>>()}; all->emplace_back(self); }", "a list of entities that only a handle names"),
        ("numbers_behind_a_handle", "FO_SCRIPT_API void Job(ptr<Critter> self) { auto all {make_unique<vector<int>>()}; all->emplace_back(self->GetValue()); }", ""),
        ("thrown_with_an_entity", "struct Note@ { ptr<Critter> Who; };\nFO_SCRIPT_API void Job(ptr<Critter> self) { throw Note@ {self}; }", "an exception that names an entity"),
        ("thrown_with_a_number", "struct Note@ { int Value {}; };\nFO_SCRIPT_API void Job(ptr<Critter> self) { throw Note@ {self->GetValue()}; }", ""),
        ("behind_iterator", "void Job(ptr<Server> server, ptr<Critter> mine) { vector<nptr<Critter>> all {}; all.emplace_back(mine); *all.begin() = server->FindCritter(1); if (all[0]) { all[0]->Move(); } }", "a new entity for what begin finds"),
        ("in_new_element", "void Job(ptr<Server> server) { vector<vector<nptr<Critter>>> rows {}; rows.emplace_back().emplace_back(server->FindCritter(1)); for (auto cr : rows[0]) { if (cr) { cr->Move(); } } }", "a new entity for what emplace_back finds"),
        ("behind_function", "static nptr<Critter>& Slot@(nptr<Critter>& cr) { return cr; }\nvoid Job(ptr<Server> server, nptr<Critter> cr) { Slot@(cr) = server->FindCritter(1); if (cr) { cr->Move(); } }", "a new entity for what Slot@ finds"),
        ("behind_function_with_name", "static nptr<Critter>& Slot@(nptr<Critter>& cr) { return cr; }\nvoid Job(ptr<Server> server, nptr<Critter> cr) { nptr<Critter>& place {Slot@(cr)}; place = server->FindCritter(1); if (cr) { cr->Move(); } }", "a new entity for what Slot@ finds"),
        ("behind_lambda", "void Job(ptr<Server> server, nptr<Critter> cr) { auto place {[&]() -> nptr<Critter>& { return cr; }}; place() = server->FindCritter(1); if (cr) { cr->Move(); } }", "a new entity for what a callback finds"),
        ("behind_handle", "void Job(ptr<Server> server, nptr<Critter> cr) { ptr<nptr<Critter>> place {&cr}; *place = server->FindCritter(1); if (cr) { cr->Move(); } }", "a new entity for what place stands for"),
        ("behind_handle_of_record", "struct Note@ { nptr<Critter> Who; };\nvoid Job(ptr<Server> server, nptr<Critter> mine) { Note@ note {mine}; ptr<Note@> same {&note}; same->Who = server->FindCritter(1); if (note.Who) { note.Who->Move(); } }", "a new entity for what same stands for"),
        ("behind_field_of_record", "struct Note@ { nptr<Critter>* Where; };\nstatic void Fill@(const Note@& note, nptr<Critter> cr) { *note.Where = cr; }\nvoid Job(ptr<Server> server, nptr<Critter> cr) { Note@ note {&cr}; Fill@(note, server->FindCritter(1)); if (cr) { cr->Move(); } }", "a new entity for the variable that a field leads to"),
        ("list_behind_field", "class Keep@ { public: void Add(nptr<Critter> cr) { _all->emplace_back(cr); } vector<nptr<Critter>>* _all; };", "a new entity for the variable that a field leads to"),
        ("behind_element", "void Job(ptr<Server> server, nptr<Critter> cr) { vector<nptr<Critter>*> places {}; places.emplace_back(&cr); *places[0] = server->FindCritter(1); if (cr) { cr->Move(); } }", "a new entity for the variable that an element leads to"),
        ("behind_view", "static void Fill@(span<nptr<Critter>> places, nptr<Critter> cr) { places[0] = cr; }\nvoid Job(ptr<Server> server, ptr<Critter> mine) { vector<nptr<Critter>> all {}; all.emplace_back(mine); Fill@(all, server->FindCritter(1)); }", "a new entity for what a view shows"),
        ("behind_search", "void Job(ptr<Server> server, ptr<Critter> mine) { vector<nptr<Critter>> all {}; all.emplace_back(mine); *search(all, mine) = server->FindCritter(1); if (all[0]) { all[0]->Move(); } }", "a new entity for what search finds"),
        ("behind_search_with_name", "void Job(ptr<Server> server, ptr<Critter> mine) { vector<nptr<Critter>> all {}; all.emplace_back(mine); auto it {search(all, mine)}; *it = server->FindCritter(1); if (all[0]) { all[0]->Move(); } }", "a new entity for what it stands for"),
        ("sorted_by_library", "void Job(ptr<Critter> mine) { vector<nptr<Critter>> all {}; all.emplace_back(mine); sort(all.begin(), all.end()); if (all[0]) { all[0]->Move(); } }", ""),
        ("list_of_object", "class Host@ : public ServerEntity { public: void Add(ptr<Critter> cr) { All().emplace_back(cr); } vector<refcount_ptr<Critter>>& All() { return _all; } vector<refcount_ptr<Critter>> _all {}; };", ""),
        ("raw_memory", "struct Call@ { void* Result; };\nstatic void Answer@(const Call@& call, nptr<Critter> cr) { void* result {call.Result}; *static_cast<nptr<Critter>*>(result) = cr; }", ""),
    ]),
    # A function may change what it gets in a handle, like behind a pointer
    "handles": (LOCK_RULES | REFUSED, [
        ("variable", "static void Fill@(ptr<nptr<Critter>> place, nptr<Critter> cr) { *place = cr; }\nvoid Job(ptr<Server> server, nptr<Critter> cr) { Fill@(&cr, server->FindCritter(1)); if (cr) { cr->Move(); } }", "cr is used by Critter::Move, but it has no proved cover"),
        ("record", "struct Note@ { nptr<Critter> Who; };\nstatic void Fill@(ptr<Note@> note, nptr<Critter> cr) { note->Who = cr; }\nvoid Job(ptr<Server> server, nptr<Critter> mine) { Note@ note {mine}; Fill@(&note, server->FindCritter(1)); if (note.Who) { note.Who->Move(); } }", "it has no proved cover (field Who)"),
        ("record_while_part_has_name", "struct Note@ { nptr<Critter> Who; };\nstatic void Fill@(ptr<Note@> note, nptr<Critter> cr) { note->Who = cr; }\nvoid Job(ptr<Server> server, nptr<Critter> mine) { Note@ note {mine}; nptr<Critter>& who {note.Who}; Fill@(&note, server->FindCritter(1)); if (who) { who->Move(); } }", "a new entity for note while who leads to it or to a part of it"),
        ("one_of_two_records", "struct Note@ { nptr<Critter> Who; };\nstatic void Fill@(ptr<Note@> note, nptr<Critter> cr) { note->Who = cr; }\nvoid Job(ptr<Server> server, bool flag) { Note@ one {}; Note@ two {}; Fill@(flag ? &one : &two, server->FindCritter(1)); }", "a new entity for one of several variables"),
        ("place_that_function_finds", "struct Note@ { nptr<Critter> Who; };\nstatic nptr<Critter>& Slot@(ptr<Note@> note) { return note->Who; }\nvoid Job(ptr<Server> server, nptr<Critter> mine) { Note@ note {mine}; Slot@(&note) = server->FindCritter(1); if (note.Who) { note.Who->Move(); } }", "a new entity for what Slot@ finds"),
        ("record_that_is_read", "struct Note@ { nptr<Critter> Who; };\nstatic bool Look@(ptr<const Note@> note) { return !!note->Who; }\nvoid Job(nptr<Critter> mine) { Note@ note {mine}; if (Look@(&note) && note.Who) { note.Who->Move(); } }", ""),
        ("part_of_record", "struct Part@ { nptr<Critter> Who; };\nstruct Note@ { unique_ptr<Part@> Rest; };\nstatic void Clear@(ptr<Part@> part) { part->Who = nullptr; }\nvoid Job() { Note@ note {}; auto& rest {note.Rest}; Clear@(rest.get()); }", ""),
    ]),
    # A list has what was put there last, and whoever locks it locks nothing else
    "replaced": (LOCK_RULES | REFUSED, [
        ("by_index", "void Job(ptr<Server> server) { $FIND $OTHER vector<ptr<ServerEntity>> list {}; list.emplace_back(cr.get()); list[0] = other.get(); $REQUEST cr->Move(); }", FOUND),
        ("by_index_on_one_way", "void Job(ptr<Server> server) { $FIND $OTHER vector<ptr<ServerEntity>> list {}; list.emplace_back(cr.get()); if (other->GetKind() > 0) { list[0] = other.get(); } $REQUEST cr->Move(); }", FOUND),
        ("by_the_right_one", "void Job(ptr<Server> server) { $FIND $OTHER vector<ptr<ServerEntity>> list {}; list.emplace_back(other.get()); list[0] = cr.get(); $REQUEST cr->Move(); }", ""),
        ("moved_away", "void Job(ptr<Server> server) { $FIND vector<ptr<ServerEntity>> list {}; list.emplace_back(cr.get()); vector<ptr<ServerEntity>> taken {std::move(list)}; $REQUEST cr->Move(); }", FOUND),
        ("moved_here", "void Job(ptr<Server> server) { $FIND vector<ptr<ServerEntity>> made {}; made.emplace_back(cr.get()); vector<ptr<ServerEntity>> list {std::move(made)}; $REQUEST cr->Move(); }", ""),
        ("filled", "void Job(ptr<Server> server) { $FIND $OTHER vector<ptr<ServerEntity>> list {}; list.emplace_back(cr.get()); fill(list.begin(), list.end(), ptr<ServerEntity>(other.get())); $REQUEST cr->Move(); }", "what fill writes along an iterator into a list of entities"),
        ("filled_between_objects", "FO_SCRIPT_API void Job(ptr<Critter> self, ptr<Critter> other) { deque<ptr<Critter>> all {}; all.emplace_back(self); fill(all.begin(), all.end(), other); all.front()->Move(); }", "what fill writes along an iterator into a list of entities"),
        ("filled_from_a_name", "FO_SCRIPT_API void Job(ptr<Critter> self, ptr<Critter> other) { deque<ptr<Critter>> all {}; all.emplace_back(self); auto place {all.begin()}; fill(place, place, other); all.front()->Move(); }", "what fill writes along an iterator into a list of entities"),
        ("sorted_between_objects", "FO_SCRIPT_API void Job(ptr<Critter> self) { deque<ptr<Critter>> all {}; all.emplace_back(self); sort(all.begin(), all.end()); all.front()->Move(); }", ""),
        ("filled_with_numbers", "FO_SCRIPT_API void Job(ptr<Critter> self) { deque<int> all {}; all.emplace_back(1); fill(all.begin(), all.end(), self->GetValue()); }", ""),
        ("tied", "void Job(ptr<Server> server) { $FIND $LOCK int count {}; tie(cr, count) = pair<nptr<Critter>, int> {server->FindCritter(2), 1}; if (cr) { cr->Move(); } }", "tie"),
        ("key", "FO_SCRIPT_API void Job(ptr<Critter> self, ptr<Critter> other) { unordered_map<ptr<Critter>, int> marks {}; marks[self] = 1; marks[other] = 1; for (auto& [cr, count] : marks) { cr->Move(); } }", "without the lock of other"),
        ("in_inner_list", "FO_SCRIPT_API void Job(ptr<Critter> self, ptr<Critter> other) { vector<vector<ptr<Critter>>> groups {}; groups[0][0] = self; groups[0][0] = other; for (auto& group : groups) { for (ptr<Critter> cr : group) { cr->Move(); } } }", "without the lock of other"),
        ("in_pair", "FO_SCRIPT_API void Job(ptr<Critter> self, ptr<Critter> other) { vector<pair<nptr<Critter>, int>> rows {}; rows[0].first = other; for (auto& [cr, count] : rows) { if (cr) { cr->Move(); } } }", "without the lock of other"),
        ("instead_of_nothing", "FO_SCRIPT_API void Job(ptr<Critter> self, ptr<Critter> other) { optional<ptr<Critter>> pick {}; if (self->GetValue() > 0) { pick = self; } ptr<Critter> cr {pick.value_or(other)}; cr->Move(); }", "without the lock of other"),
        ("out_of_numbers", "FO_SCRIPT_API void Job(ptr<Critter> self, ptr<Critter> other) { ring<ptr<Critter>> all {}; all.add(other); (*(all.begin() + 1))->Move(); }", "the result of ring_iterator::operator+"),
    ]),
    # What a function gives back is as old as the last scripts or the last wait in it
    "aged": (LOCK_RULES, [
        ("result", "static nptr<Item> Pick@(SyncContext& locks, nptr<Item> from) { locks.YieldLocks(); if (!from || from->IsDestroyed()) { return nullptr; } return from; }\nFO_SCRIPT_API void Job(ptr<Critter> self) { ScopedSyncContext locks {}; locks.Sync(self.get()); if (self->IsDestroyed()) { return; } nptr<Item> item {Pick@(locks.GetContext(), self->GetItem())}; if (!item || item->IsDestroyed()) { return; } item->Use(); }", "item"),
        ("output", "static bool Pick@(SyncContext& locks, ptr<Item> from, nptr<Item>& out) { locks.YieldLocks(); if (from->IsDestroyed()) { return false; } out = from; return true; }\nFO_SCRIPT_API void Job(ptr<Critter> self) { ScopedSyncContext locks {}; locks.Sync(self.get()); if (self->IsDestroyed()) { return; } $ITEM nptr<Item> out {}; if (!Pick@(locks.GetContext(), item.take_not_null(), out) || out->IsDestroyed()) { return; } out->Use(); }", "out"),
        ("list", "static void Collect@(vector<nptr<Item>>& list, nptr<Item> item) { Scripts(); if (!item || item->IsDestroyed()) { return; } list.emplace_back(item); }\nFO_SCRIPT_API void Job(ptr<Critter> self) { EnsureEntitySynced(self.get()); $ITEM vector<nptr<Item>> list {}; Collect@(list, item); for (nptr<Item> each : list) { if (each && !each->IsDestroyed()) { each->Use(); } } }", "each"),
        ("record", "struct Note@ { nptr<Item> What; };\nstatic Note@ Write@(nptr<Item> item) { Scripts(); return Note@ {item}; }\nFO_SCRIPT_API void Job(ptr<Critter> self) { EnsureEntitySynced(self.get()); Note@ note {Write@(self->GetItem())}; if (!note.What || note.What->IsDestroyed()) { return; } note.What->Use(); }", "What"),
        ("record_made_among_scripts", "struct Note@ { nptr<Item> What; int Rate {}; };\nFO_SCRIPT_API void Job(ptr<Critter> self) { EnsureEntitySynced(self.get()); Note@ note {self->GetItem(), LoudValue()}; if (!note.What || note.What->IsDestroyed()) { return; } note.What->Use(); }", BESIDE),
        ("captures_made_among_scripts", "FO_SCRIPT_API void Job(ptr<Critter> self) { EnsureEntitySynced(self.get()); auto job {[item = self->GetItem(), rate = LoudValue()]() { if (item && !item->IsDestroyed()) { item->_uses += rate; } }}; job(); }", BESIDE),
        ("item_with_new_holder", "static void Give@(SyncContext& locks, ptr<Critter> cr, ptr<Item> item) { item->SetParent(cr.get()); cr->_item = item; locks.YieldLocks(); }\nFO_SCRIPT_API void Job(ptr<Critter> self) { ScopedSyncContext locks {}; locks.Sync(self.get()); if (self->IsDestroyed()) { return; } ptr<Item> item {make_refcounted<Item>()}; Give@(locks.GetContext(), self, item); if (item->IsDestroyed()) { return; } item->Use(); }", "item"),
        ("callback_of_another_round", "FO_SCRIPT_API void Job(ptr<Critter> self, const vector<ptr<Critter>>& all) { ScopedSyncContext locks {}; function<void()> first {}; for (ptr<Critter> cr : all) { locks.Sync(cr.get()); if (cr->IsDestroyed()) { continue; } if (!first) { first = [cr]() { cr->Move(); }; } first(); } }", "cr"),
        ("callback_of_this_round", "FO_SCRIPT_API void Job(ptr<Critter> self, const vector<ptr<Critter>>& all) { ScopedSyncContext locks {}; for (ptr<Critter> cr : all) { locks.Sync(cr.get()); if (cr->IsDestroyed()) { continue; } function<void()> move {[cr]() { cr->Move(); }}; move(); } }", ""),
        ("answer_overwritten_by_pointer", "void Job(ptr<Server> server) { $FIND bool open {IsEntityAccessValid(cr.get())}; bool* place {&open}; *place = true; if (!open) { return; } cr->Move(); }", FOUND),
    ]),
    # Others can find a new entity as soon as something that they can reach leads to it
    "published": (LOCK_RULES, [
        ("by_handle_of_entity", "class Host@ : public ServerEntity { public: refcount_nptr<Critter> _guest; };\nvoid Job(FO_LTA_ACCEPTS_DESTROYED ptr<Host@> host) { Post([host]() FO_DEFERRED { $NEW { ScopedSyncContext locks {}; locks.Sync(host.get()); if (host->IsDestroyed()) { return; } host->_guest = refcount_nptr<Critter>(cr.get()); } cr->Move(); }); }", NESTED),
        ("by_method_of_entity", "class Host@ : public ServerEntity { public: void Take(ptr<Critter> cr) { _guest = refcount_nptr<Critter>(cr.get()); } refcount_nptr<Critter> _guest; };\nvoid Job(FO_LTA_ACCEPTS_DESTROYED ptr<Host@> host) { Post([host]() FO_DEFERRED { $NEW { ScopedSyncContext locks {}; locks.Sync(host.get()); if (host->IsDestroyed()) { return; } host->Take(cr); } cr->Move(); }); }", NESTED),
        ("by_swap_of_lists", "$HALL\nvoid Job() { $NEW vector<refcount_nptr<Critter>> fresh {}; fresh.emplace_back(refcount_nptr<Critter>(cr.get())); { scoped_lock locker {TheHall@._locker}; fresh.swap(TheHall@._guests); } cr->Move(); }", "others can find it in _guests"),
        ("by_object_made_of_it", "class Note@ { public: explicit Note@(ptr<Critter> who) : _who {who.get()} { } refcount_nptr<Critter> _who; };\nclass Desk@ { public: vector<ptr<Note@>> _notes FO_TSA_GUARDED_BY(_locker) {}; mutex _locker {}; };\nstatic Desk@ TheDesk@ {};\nvoid Job() { $NEW ptr<Note@> note {make_refcounted<Note@>(cr)}; { scoped_lock locker {TheDesk@._locker}; TheDesk@._notes.emplace_back(note); } cr->Move(); }", "others can find it in _notes"),
        ("nowhere_yet", "class Note@ { public: explicit Note@(ptr<Critter> who) : _who {who.get()} { } refcount_nptr<Critter> _who; };\nvoid Job() { $NEW ptr<Note@> note {make_refcounted<Note@>(cr)}; cr->Move(); }", ""),
    ]),
    # An object without any way to others that a call has made of something new stays unknown when this becomes known
    "apart": (LOCK_RULES, [
        ("copy", "$PLAN\nFO_SCRIPT_API ptr<Plan@> Job(ptr<Host@> self) { ptr<Plan@> plan {make_refcounted<Plan@>()}; ptr<Plan@> copy {plan->Copy()}; self->Take(plan); copy->Steps++; return copy; }", ""),
        ("itself", "$PLAN\nFO_SCRIPT_API ptr<Plan@> Job(ptr<Host@> self) { ptr<Plan@> plan {make_refcounted<Plan@>()}; ptr<Plan@> copy {plan->Copy()}; self->Take(plan); copy->Steps++; return plan; }", "plan is used by the script, but it is a live part of an entity"),
        ("copy_with_heirs", "$PLAN_WITH_HEIRS\nFO_SCRIPT_API ptr<Plan@> Job(ptr<Host@> self) { ptr<Plan@> plan {make_refcounted<Plan@>()}; ptr<Plan@> copy {plan->Copy()}; self->Take(plan); copy->Steps++; return copy; }", "copy is used by the script, but it is a live part of an entity"),
        ("same_one_by_call", "$PLAN\nstatic ptr<Plan@> Same@(ptr<Plan@> plan) { return plan; }\nFO_SCRIPT_API ptr<Plan@> Job(ptr<Host@> self) { ptr<Plan@> plan {make_refcounted<Plan@>()}; ptr<Plan@> copy {Same@(plan)}; self->Take(plan); return copy; }", "copy is used by the script, but it is a live part of an entity"),
        ("copy_that_the_call_has_shown", "$PLAN\nstatic ptr<Plan@> Give@(ptr<Host@> host, ptr<Plan@> plan) { ptr<Plan@> copy {plan->Copy()}; host->Take(copy); return copy; }\nFO_SCRIPT_API ptr<Plan@> Job(ptr<Host@> self) { ptr<Plan@> plan {make_refcounted<Plan@>()}; ptr<Plan@> copy {Give@(self, plan)}; return copy; }", "copy is used by the script, but it is a live part of an entity"),
    ]),
    # A name that leads to one of several places leaves open which of them has got the entity
    "either": (REFUSED, [
        ("list", "void Job(vector<ptr<Critter>>& one, vector<ptr<Critter>>& two, bool flag) { vector<ptr<Critter>>* place {flag ? &one : &two}; for (ptr<Critter> each : *place) { each->Move(); } }", "which of several variables"),
        ("list_chosen_later", "void Job(ptr<Critter> cr, vector<ptr<Critter>>& one, bool flag) { vector<ptr<Critter>>* place {}; if (flag) { place = &one; } if (place != nullptr) { place->emplace_back(cr); } }", "place"),
        ("record", "struct Note@ { nptr<Critter> Who; };\nvoid Job(ptr<Critter> cr, ptr<Critter> other, bool flag) { Note@ one {cr}; Note@ two {other}; ptr<Note@> note {flag ? &one : &two}; if (note->Who) { note->Who->Move(); } }", "which of several variables"),
        ("reference_after_lambda", "struct Note@ { ptr<Critter> Who; };\nvoid Job(ptr<Critter> cr, ptr<Critter> other) { Note@ note {cr}; auto set {[&]() { note.Who = other; }}; ptr<Critter>& who {note.Who}; set(); who->Move(); }", "while a lambda written before puts other entities there"),
        ("found_by_library", "void Job(vector<ptr<Critter>>& all, ptr<Critter> cr) { auto it {search(all, cr)}; if (it != all.end()) { (*it)->Move(); } }", ""),
        ("found_by_callback", "void Job(deque<ptr<Critter>>& all, ptr<Critter> mine) { auto it {search_if(all, [&mine](ptr<Critter> cr) { return cr.get() == mine.get(); })}; (*it)->Move(); }", ""),
        ("place_of_entity_taken_later", "struct FO_LTA_ENTITY_STORAGE Note@ { nptr<Critter> Who; };\nclass Host@ : public ServerEntity { public: Note@ _note {}; };\nvoid Job(ptr<Host@> host, bool flag) { nptr<const Note@> note {}; if (flag) { note = &host->_note; } if (note) { Check(); } }", ""),
        ("record_made_later", "struct Note@ { ptr<Critter> Who; };\nvoid Job(ptr<Critter> cr, bool flag) { unique_ptr<Note@> note {}; if (flag) { note = make_unique<Note@>(cr); } if (note) { Check(); } }", ""),
        ("own_list_of_lambda", "struct Note@ { nptr<Critter> Who; int Count {}; };\nvoid Job() { Post([]() FO_DEFERRED { deque<Note@> notes {}; for (int i {}; i < 3; i++) { notes.emplace_back(Note@ {}); Note@& note {notes.front()}; note.Count++; } }); }", ""),
        ("only_one", "void Job(ptr<Critter> cr, vector<ptr<Critter>>& one) { vector<ptr<Critter>>* place {&one}; for (ptr<Critter> each : *place) { each->Move(); } }", ""),
    ]),
    # With another step the same words name another entity
    "steps": (REFUSED, [
        ("next", "void Job(vector<ptr<Critter>>& all) { auto it {all.begin()}; ++it; (*it)->Move(); }", "goes on from one entity to another"),
        ("offset", "void Job(vector<ptr<Critter>>& all) { (*(all.begin() + 1))->Move(); }", "goes on from one entity to another"),
        ("index", "void Job(vector<ptr<Critter>>& all) { auto it {all.begin()}; it[1]->Move(); }", "goes on from one entity to another"),
        ("function", "void Job(vector<ptr<Critter>>& all) { (*next(all.begin()))->Move(); }", "goes on from one entity to another"),
        ("numbers", "int Job(vector<int>& all) { auto it {all.begin()}; ++it; return *it + it[1]; }", ""),
    ]),
    # A loop that asks proves only what it has asked about
    "rows": (LOCK_RULES, [
        ("one_side", "FO_SCRIPT_API void Job(ptr<Critter> self, vector<pair<ptr<Critter>, ptr<Critter>>> rows) { for (auto& [one, two] : rows) { ValidateEntityAccess(one.get()); } for (auto& [one, two] : rows) { two->Move(); } }", "without the lock of rows"),
        ("both_sides", "FO_SCRIPT_API void Job(ptr<Critter> self, vector<pair<ptr<Critter>, ptr<Critter>>> rows) { for (auto& [one, two] : rows) { ValidateEntityAccess(one.get()); ValidateEntityAccess(two.get()); } for (auto& [one, two] : rows) { two->Move(); } }", ""),
        ("until_the_first", "FO_SCRIPT_API void Job(ptr<Critter> self, vector<ptr<Critter>> all) { for (ptr<Critter> cr : all) { ValidateEntityAccess(cr.get()); break; } for (ptr<Critter> cr : all) { cr->Move(); } }", "without the lock of all"),
    ]),
    # What only an instance of a template knows is no answer, wherever the call stands
    "open_answers": (LOCK_RULES | REFUSED, [
        ("returned", "int Job(vector<ptr<Critter>>& all) { return count_if(all, [](const auto& cr) { return cr->GetValue(); }); }", "only an instance of the template knows"),
        ("in_condition", "int Job(vector<ptr<Critter>>& all) { return count_if(all, [](const auto& cr) { if (cr->GetValue()) { return true; } return false; }); }", "only an instance of the template knows"),
        ("with_type", "int Job(ptr<Server> server) { nptr<Critter> cr {server->FindCritter(1)}; if (!cr) { return 0; } vector<ptr<Critter>> all {}; all.emplace_back(cr.take_not_null()); return count_if(all, [](const ptr<Critter>& each) { return each->GetValue(); }); }", FOUND),
    ]),
    # A callback that needs the whole world locked runs where it is
    "world": (LOCK_RULES, [
        ("other_callback", "static void ForBoth@(ptr<Server> server, FO_LTA_WORLD_LOCKED const function<void()>& one, FO_LTA_NO_SCRIPTS const function<void()>& two) { two(); server->SyncWholeWorld(); one(); }\nvoid Job(ptr<Server> server) { $FIND ForBoth@(server, []() { }, [&cr]() { if (cr->IsDestroyed()) { return; } cr->Move(); }); }", FOUND),
        ("handed_on", "static void Pass@(const function<void()>& one) { one(); }\nstatic void Hand@(FO_LTA_WORLD_LOCKED const function<void()>& one) { Pass@(one); }\nvoid Job(ptr<Server> server) { $FIND Hand@([&cr]() { if (cr->IsDestroyed()) { return; } cr->Move(); }); }", "one"),
    ]),
    # An entity without a name ends as well, and nobody expects an ended one in a field
    "unnamed": (LIFE_RULES, [
        ("behind_iterator", "void Job(ptr<Critter> cr) { deque<ptr<Critter>> all {}; all.emplace_back(cr); Scripts(); (*all.begin())->Move(); }", "what begin leads to may be destroyed meanwhile"),
        ("behind_iterator_returned", "ptr<Critter> Job(ptr<Critter> cr) { deque<ptr<Critter>> all {}; all.emplace_back(cr); Scripts(); return *all.begin(); }", "the result may be destroyed meanwhile"),
        ("in_braces", "static void Each@(std::initializer_list<ptr<Critter>> all) { for (ptr<Critter> cr : all) { cr->Move(); } }\nvoid Job(ptr<Critter> cr) { Scripts(); Each@({cr}); }", "may be destroyed meanwhile"),
        ("in_list_of_braces", "void Job(ptr<Critter> cr) { std::initializer_list<ptr<Critter>> all {cr}; Scripts(); for (ptr<Critter> each : all) { each->Move(); } }", "each may be destroyed meanwhile"),
        ("in_braces_checked", "static void Each@(std::initializer_list<ptr<Critter>> all) { for (ptr<Critter> cr : all) { cr->Move(); } }\nvoid Job(ptr<Critter> cr) { Scripts(); if (cr->IsDestroyed()) { return; } Each@({cr}); }", ""),
        ("put_into_field", "void Job(ptr<Critter> cr, ptr<Item> item) { Scripts(); if (cr->IsDestroyed()) { return; } cr->_item = item; }", "item may be destroyed meanwhile"),
        ("put_into_list_of_entity", "void Job(ptr<Critter> cr, ptr<Item> item) { Scripts(); if (cr->IsDestroyed()) { return; } cr->_items.emplace_back(item); }", "item may be destroyed meanwhile"),
        ("put_into_field_checked", "void Job(ptr<Critter> cr, ptr<Item> item) { Scripts(); if (cr->IsDestroyed() || item->IsDestroyed()) { return; } cr->_item = item; }", ""),
        # Whoever reads a list without a rule asks, but nobody takes an ended entity out of it
        ("ended_put_into_registry", "$HALL\nvoid Job(ptr<Critter> cr) { Scripts(); scoped_lock locker {TheHall@._locker}; TheHall@._guests.emplace_back(refcount_nptr<Critter>(cr.get())); }", "cr may be destroyed meanwhile"),
        ("unknown_put_into_registry", "$HALL\nvoid Job(ptr<Server> server) { nptr<Critter> cr {server->FindCritter(1)}; scoped_lock locker {TheHall@._locker}; TheHall@._guests.emplace_back(refcount_nptr<Critter>(cr.get())); }", ""),
        ("accepted_put_into_registry", "$HALL\nvoid Job(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr) { scoped_lock locker {TheHall@._locker}; TheHall@._guests.emplace_back(refcount_nptr<Critter>(cr.get())); }", ""),
        ("unknown_put_into_believed_field", "class Shelf@ : public ServerEntity { public: nptr<Item> _seen {}; };\nvoid Job(ptr<Shelf@> shelf, ptr<Critter> cr) { cr->_item = shelf->_seen; }", "_seen comes from field _seen, which may lead to a destroyed entity"),
        ("asked_by_choice", "void Job(ptr<Critter> cr, bool flag) { Scripts(); if (flag ? cr->IsDestroyed() : cr->IsDestroying()) { return; } cr->Move(); }", ""),
        ("asked_on_one_side_of_choice", "void Job(ptr<Critter> cr, bool flag) { Scripts(); if (flag ? cr->IsDestroyed() : false) { return; } cr->Move(); }", "cr may be destroyed meanwhile"),
        ("hook_of_other_library", "void Job(ptr<Critter> cr, const std::function<void()>& hook) { hook(); cr->Move(); }", "cr may be destroyed meanwhile"),
    ]),
}


def expand(topic: str, name: str, text: str) -> str:
    """The text of a case with its pieces written out and with names that no other case has: all cases are one program."""

    for piece, code in PIECES.items():
        text = text.replace(piece, code)

    return text.replace("@", f"{topic}_{name}".title().replace("_", "")).replace(" Job(", f" Job_{topic}_{name}(")


def server_header() -> str:
    """The header of the lock tests with the other lock functions of the engine."""

    header = LOCKS_HEADER

    for line, functions in LOCK_FUNCTIONS.items():
        assert header.count(line) == 1, line
        header = header.replace(line, line + functions)

    return header


@pytest.fixture(scope="module")
def shape_findings(tooling, tmp_path_factory) -> dict[tuple[str, str], list[dict[str, str]]]:  # noqa: F811
    root = tmp_path_factory.mktemp("entity-shapes")
    files: list[list[str]] = [['#include "Shapes.h"'] for _index in range(FILES)]
    owners: dict[tuple[str, int], tuple[str, str]] = {}

    for index, (topic, (_rules, cases)) in enumerate(TOPICS.items()):
        for name, code, _expected in cases:
            # What a case has elsewhere stands in the next file
            for place, part in enumerate(expand(topic, name, code).split("\n$ELSEWHERE\n"), index):
                lines = files[place % FILES]

                for line in part.split("\n"):
                    lines.append(line)
                    owners[f"Shapes{place % FILES}", len(lines)] = topic, name

    write_tree(root, {
        "Essentials/Containers.h": CONTAINERS, "Essentials/Library.h": LIBRARY, "../ThirdParty/Foreign.h": FOREIGN, "Server/ServerEntity.h": server_header(),
        "Server/Shapes.h": SHAPES, **{f"Server/Shapes{index}.cpp": "\n".join([*lines, ""]) for index, lines in enumerate(files)},
    })
    code, rows = run_audit(root)
    assert code == 1

    result: dict[tuple[str, str], list[dict[str, str]]] = {(topic, name): [] for topic, (_rules, cases) in TOPICS.items() for name, _code, _expected in cases}
    outside: list[dict[str, str]] = []

    for row in without_unread(rows, UNREAD):
        if row["rule"] in PROOFS:
            result.get(owners.get((Path(row["path"]).stem, int(row["line"])), ("", "")), outside).append(row)

    assert outside == []
    return result


SHAPE_CASES = [(topic, name, expand(topic, name, expected)) for topic, (_rules, cases) in TOPICS.items() for name, _code, expected in cases]


@pytest.mark.parametrize("topic, name, expected", SHAPE_CASES, ids=[f"{topic}-{name}" for topic, name, _expected in SHAPE_CASES])
def test_shape(shape_findings, topic: str, name: str, expected: str) -> None:
    rows = shape_findings[topic, name]

    if expected:
        messages = [row["message"] for row in rows if row["rule"] in TOPICS[topic][0]]
        assert len(messages) == 1 and expected in messages[0], messages
    else:
        assert [f"{row['rule']}: {row['message']}" for row in rows] == []


def test_project_file_is_read_where_it_can_get_an_entity(tmp_path) -> None:
    """Every form of writing is worth something only in a file that the audit opens: a project may know an entity without its class on the server."""

    write_tree(tmp_path, {"Common/Entity.h": '#include "Base.h"\n', "Client/ClientEntity.h": '#include "Entity.h"\n'})
    (tmp_path / "SourceExt").mkdir()

    for name, header in (("Common", "Entity.h"), ("Client", "ClientEntity.h"), ("Plain", "Base.h")):
        (tmp_path / f"SourceExt/{name}Extension.cpp").write_text(f'#include "{header}"\n', encoding="utf-8")

    context = build_context(
        "entity-lifetime", root=tmp_path, scopes=["Engine/Source", "SourceExt"], excludes=[], baselines=[], config_path=None,
        use_engine_baseline=False, engine_root=tmp_path / "Engine",
    )
    assert [path.name for path in entity_lifetime.select_units(context)] == ["CommonExtension.cpp"]


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, "-q"]))
