"""Tests for the lock proof of the entity-lifetime audit: every use of entity data needs a lock that is proved to be held.

The cases work like those of ``test_native_source_audit_entity_lifetime.py``, with entities that keep data of their own.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path
from typing import Collection

import pytest

from test_native_source_audit_entity_lifetime import ENTITIES, run_audit, tooling, without_unread, write_tree  # noqa: F401


LOCK_RULES = {"UnprovenEntityLock", "RedundantEntityAccessCheck"}

CONTAINERS = r'''
#pragma once
struct mutex { };
struct scoped_lock { explicit scoped_lock(mutex& locked); ~scoped_lock(); };
template<typename T> struct refcount_nptr
{
    explicit refcount_nptr(T* pointer);
    refcount_nptr(const refcount_nptr& other);
    ~refcount_nptr();
    explicit operator bool() const;
    T* get() const;
    T* operator->() const;
};
template<typename T> refcount_nptr<T> try_hold_ref(T* pointer);
template<typename T> struct atomic_refcount_nptr
{
    atomic_refcount_nptr();
    atomic_refcount_nptr(const atomic_refcount_nptr&) = delete;
    T* load() const;
    refcount_nptr<T> try_hold_ref() const;
    template<typename V> void store(V value);
    template<typename V> refcount_nptr<T> exchange(V value);
};
template<typename T> struct atomic
{
    T load() const;
    void store(T value);
};
template<typename First, typename Second> struct pair
{
    First first;
    Second second;
};
template<typename Key, typename Value> struct unordered_map
{
    bool empty() const;
    int count(Key key) const;
    pair<Key, Value>* find(Key key) const;
    void erase(Key key);
    void erase(pair<Key, Value>* position);
    void swap(unordered_map& other);
    pair<Key, Value>* begin() const;
    pair<Key, Value>* end() const;
    void emplace(Key key, Value value);
    Value& operator[](Key key);
};
struct _Find_fn
{
    template<typename Range, typename Value> auto operator()(Range&& range, const Value& value) const { return range.begin(); }
};
inline constexpr _Find_fn find {};
template<typename List, typename Value> void vec_add_unique_value(List& list, Value value) { }
template<typename List, typename Value> void vec_remove_unique_value(List& list, Value value) { }
template<typename List, typename Position> void erase_at(List& list, Position position) { }
template<typename List, typename Callback> bool any_of(const List& list, Callback&& callback)
{
    for (auto&& item : list) {
        if (callback(item)) {
            return true;
        }
    }

    return false;
}
'''

LOCKS_HEADER = ENTITIES[:ENTITIES.index("class FO_LTA_ENTITY_STORAGE Entity\n")] + r'''
#include "Containers.h"
#define FO_LTA_REQUIRES_COVER [[clang::annotate("fo::requires_cover")]]
#define FO_LTA_PROVIDES_COVER __attribute__((annotate("fo::provides_cover")))
#define FO_LTA_HOLDER_COVER __attribute__((annotate("fo::holder_cover")))
#define FO_LTA_ANY_THREAD [[clang::annotate("fo::any_thread")]]
#define FO_LTA_FIXED_HOLDER [[clang::annotate("fo::fixed_holder")]]
#define FO_LTA_WORLD_LOCKED [[clang::annotate("fo::world_locked")]]
#define FO_LTA_LOCKS_ITSELF [[clang::annotate("fo::locks_itself")]]
#define FO_TSA_GUARDED_BY(...)
#define FO_TSA_NO_ANALYSIS
template<int Size> struct fixed_string
{
    consteval fixed_string(const char (&text)[Size]) { for (int i = 0; i < Size; i++) { Text[i] = text[i]; } }
    char Text[Size] {};
};
class Entity;
class EntityLock { };
class FO_LTA_ENTITY_STORAGE Properties
{
public:
    Entity* GetEntity() const { return _entity; }
    int GetValue() const { return _value; }
    int GetCached() const { return _cache; }
    void SetValue(int value) { _value = value; }
    FO_LTA_ANY_THREAD FO_LTA_PROVIDES_COVER Entity* _entity {};
    int _value {};
    mutable int _cache {};
};
class FO_LTA_ENTITY_STORAGE Entity
{
public:
    bool IsDestroyed() const noexcept { return _destroyed.load(); }
    bool IsDestroying() const noexcept { return _destroying.load(); }
    void MarkAsDestroying() noexcept { _destroying.store(true); }
    void MarkAsDestroyed() noexcept { _destroyed.store(true); }
    void ValidateAccess() const;
    int GetValue() const { return _props.GetValue(); }
    int GetCached() const { return _props.GetCached(); }
    void SetValue(int value) { _props.SetValue(value); }
    FO_LTA_PROVIDES_COVER nptr<Entity> GetInner() const { return _inner; }
    virtual void RetainAccess() { }
    virtual void LockForPropertyAccess() { }
    virtual void UnlockForPropertyAccess() noexcept { }
    Properties _props {};
    FO_LTA_PROVIDES_COVER nptr<Entity> _inner {};
    atomic<bool> _destroyed {};
    atomic<bool> _destroying {};
};
class ServerEntity : public Entity
{
public:
    int GetId() const { return _id; }
    int GetKind() const { return _kind; }
    void SetKind(int kind) { _kind = kind; }
    void RetainAccess() override;
    ptr<EntityLock> GetEntityLock() const;
    void SetEntityLock(ptr<EntityLock> lock);
    void SetParent(nptr<ServerEntity> parent) { _parent.store(parent); }
    FO_LTA_HOLDER_COVER nptr<ServerEntity> GetParent() const { return _parent.load(); }
    const int _id {};
    FO_LTA_ANY_THREAD int _kind {};
    FO_LTA_HOLDER_COVER atomic<nptr<ServerEntity>> _parent {};
};
template<fixed_string Name, typename... Args> class EntityEventWrapper
{
public:
    FO_LTA_RUNS_SCRIPTS void Fire(FO_LTA_ACCEPTS_DESTROYED Args... args);
};
class SyncContext
{
public:
    void SyncEntity(nptr<ServerEntity> entity);
    void Release();
    void YieldLocks();
};
class ScopedSyncContext
{
public:
    ScopedSyncContext();
    ~ScopedSyncContext();
    SyncContext& GetContext();
    void Sync(nptr<ServerEntity> entity);
};
class WorldChangeBan
{
public:
    WorldChangeBan();
    ~WorldChangeBan();
    static void VerifyInactive();
};
void ValidateEntityAccess(FO_LTA_ACCEPTS_DESTROYED nptr<const Entity> entity);
bool IsEntityAccessValid(FO_LTA_ACCEPTS_DESTROYED nptr<const ServerEntity> entity);
void EnsureEntitySynced(FO_LTA_ACCEPTS_DESTROYED nptr<ServerEntity> entity);
void EnsureFreshEntitySynced(ptr<ServerEntity> entity);
FO_LTA_RUNS_SCRIPTS void Scripts();
FO_LTA_RUNS_SCRIPTS void TellScripts(FO_LTA_ACCEPTS_DESTROYED nptr<ServerEntity> entity);
template<typename... Args> class ScriptFunc
{
public:
    FO_LTA_RUNS_SCRIPTS bool CallWithCompletion(function<void(bool)> complete, Args... args) { Scripts(); complete(true); return true; }
};
class Item;
class Critter;
class FO_LTA_FIXED_HOLDER Map : public ServerEntity
{
public:
    void Update() { _size++; }
    int GetSize() const { return _size; }
    FO_LTA_PROVIDES_COVER nptr<Critter> GetCritter(int id) const;
    int _size {};
    int _hits FO_TSA_GUARDED_BY(_hitsLocker) {};
    int CountHits() const { scoped_lock locker {_hitsLocker}; return _hits; }
    mutable mutex _hitsLocker {};
    atomic<int> _visits {};
    int GetVisits() const { return _visits.load(); }
};
struct ident_t
{
    explicit operator bool() const;
    friend bool operator==(ident_t left, ident_t right);
    friend bool operator==(ident_t left, int right);
};
class CritterProperties
{
public:
    ident_t GetMapId() const;
};
class Critter : public ServerEntity, public CritterProperties
{
public:
    void Move() { _steps++; }
    FO_LTA_HOLDER_COVER nptr<Map> GetMap() const;
    FO_LTA_PROVIDES_COVER nptr<Item> GetItem() const { return _item; }
    FO_LTA_PROVIDES_COVER vector<ptr<Item>> GetItems() const { return _items; }
    FO_LTA_PROVIDES_COVER const unordered_map<int, ptr<Item>>& GetSlots() const { return _slots; }
    void AddItem(ptr<Item> item);
    int _steps {};
    FO_LTA_PROVIDES_COVER nptr<Item> _item {};
    FO_LTA_PROVIDES_COVER vector<ptr<Item>> _items {};
    FO_LTA_PROVIDES_COVER unordered_map<int, ptr<Item>> _slots {};
    FO_LTA_HOLDER_COVER vector<ptr<Critter>> _friends {};
    EntityEventWrapper<"OnMove", int> OnMove {};
};
class Item : public ServerEntity
{
public:
    void Use() { _uses++; }
    int _uses {};
};
inline void Critter::AddItem(ptr<Item> item) { item->SetParent(this); _item = item; }
class FO_LTA_NEVER_DESTROYED FO_LTA_LOCKS_ITSELF Server : public Entity
{
public:
    nptr<Critter> FindCritter(int id);
    nptr<Entity> FindEntity(int id);
    void RegisterCritter(ptr<Critter> cr) { scoped_lock locker {_allLocker}; _all.emplace(cr->GetId(), cr); }
    void SyncWholeWorld();
    void LockForPropertyAccess() override;
    void LockForPropertyAccessShared();
    void UnlockForPropertyAccess() noexcept override;
    void UnlockForPropertyAccessShared() noexcept;
    FO_LTA_RUNS_SCRIPTS void ForWorld(FO_LTA_WORLD_LOCKED const function<void()>& callback) { SyncWholeWorld(); callback(); }
    int GetMark() const { return _mark; }
    void SetMark(int mark) { _mark = mark; }
    int GetPlain() const { return _plain; }
    unordered_map<int, ptr<Critter>> _all FO_TSA_GUARDED_BY(_allLocker) {};
    mutex _allLocker {};
    FO_LTA_ENTITY_STORAGE int _mark {};
    int _plain {};
    EntityEventWrapper<"OnCritter", ptr<Critter>> OnCritter {};
};
inline thread_local function<void()> Posted {};
inline void Post(function<void()> callback) { Posted = callback; }
'''


def with_counted_registry(header: str) -> str:
    """The registry of the fixture counts no references and hides what it does, which rules refuse, so a test that wants no finding at all needs another one."""

    changes = {
        "nptr<Critter> FindCritter(int id);": "nptr<Critter> FindCritter(int id) { scoped_lock locker {_allLocker}; return _all[id].get(); }",
        "unordered_map<int, ptr<Critter>> _all": "unordered_map<int, refcount_nptr<Critter>> _all",
        "_all.emplace(cr->GetId(), cr);": "_all.emplace(cr->GetId(), try_hold_ref(cr.get()));",
    }

    for before, after in changes.items():
        assert header.count(before) == 1
        header = header.replace(before, after)

    return header


# An entity names its guest through a link, which keeps the guest in memory only until somebody cuts it under the mutex
HOST = r'''
class @Guest : public ServerEntity { public: void Tell() const { _told.load(); } atomic<int> _told {}; };
void Look(const @Guest* guest);
class @Host : public ServerEntity
{
public:
    @Guest* GetGuest() const { return _guestOf@.load(); }
    refcount_nptr<@Guest> TakeGuest() const { scoped_lock locker {_locker}; return try_hold_ref(_guestOf@.load()); }
    void TellGuest() const { if (@Guest* guest {_guestOf@.load()}) { guest->Tell(); } }
    void Part() { scoped_lock locker {_locker}; _guestOf@.store(nullptr); }
    FO_LTA_PROVIDES_COVER atomic<@Guest*> _guestOf@ {};
    mutable mutex _locker {};
};
'''


# The same link without a mutex: this atomic counts the guest itself and gives every thread a reference of its own
COUNTING_HOST = r'''
class @Guest : public ServerEntity { public: void Tell() const { _told.load(); } atomic<int> _told {}; };
class @Host : public ServerEntity
{
public:
    @Guest* GetGuest() const { return _guestOf@.load(); }
    refcount_nptr<@Guest> TakeGuest() const { return _guestOf@.try_hold_ref(); }
    void TellGuest() const { if (@Guest* guest {_guestOf@.load()}) { guest->Tell(); } }
    void Part() { _guestOf@.store(nullptr); }
    FO_LTA_PROVIDES_COVER atomic_refcount_nptr<@Guest> _guestOf@ {};
};
'''


def link_case(name: str, code: str, expected: str, host: str = HOST) -> tuple[str, str, str]:
    """A case with classes of its own: classes of one name are one class to the audit, whatever file they are in."""

    prefix = name.title().replace("_", "")
    later = "void Job(FO_LTA_ACCEPTS_DESTROYED ptr<@Host> host) { Post([host]() FO_DEFERRED { " + code + " }); }"
    return name, (host + (later if "Job(" not in code else code)).replace("@", prefix), expected


FIND = "nptr<Critter> cr {server->FindCritter(1)}; if (!cr) { return; }"
FIND_ANY = "nptr<Entity> any {server->FindEntity(1)}; if (!any) { return; } ScopedSyncContext locks {};"
# Functions of the library that run a callback once: one swallows what its callback throws, one runs only one of its two, and one runs it only the first time
RUNNERS = r'''
template<typename T> void safe_call(const T& body) noexcept { try { body(); } catch (...) { } }
template<typename T> void invoke(const T& body) { body(); }
template<typename First, typename Second> void visit(bool which, const First& first, const Second& second) { if (which) { first(); } else { second(); } }
struct once_flag { bool done {}; };
template<typename T> void call_once(once_flag& flag, const T& body) { if (!flag.done) { flag.done = true; body(); } }
'''

NOT_TAKEN = "is not taken on every way to here, or given back already"
# Two items that scripts may have destroyed before the code of the case starts
CHOOSE = "FO_SCRIPT_API nptr<Item> Job(ptr<Critter> self) {{ auto item {{self->GetItem()}}; auto other {{self->GetItem()}}; if (!item || !other) {{ return nullptr; }} Scripts(); {} }}"

# A function that Clang does not look at has to take the mutex where the proof sees it
DEN = (
    "class {0}Den : public ServerEntity {{\npublic:\n    int Count() const FO_TSA_NO_ANALYSIS {{ {1} }}\n    int _uses FO_TSA_GUARDED_BY(_locker) {{}};\n    mutable mutex _locker {{}};\n}};\n"
    "void Job(FO_LTA_ACCEPTS_DESTROYED ptr<{0}Den> den) {{ Post([den]() FO_DEFERRED {{ den->Count(); }}); }}"
)
GAME_LOCK = re.compile(r"(\w+)->LockForPropertyAccess(Shared)?\(\);")


def given_back(code: str) -> str:
    """Whoever takes the lock of the engine has to give it back, which a case about something else need not write down."""

    guard = r"\g<0> scope_exit give_back {[&]() noexcept { \1->UnlockForPropertyAccess\2(); }};"
    return code if "UnlockForPropertyAccess" in code else GAME_LOCK.sub(guard, code)


# Name of the case, functions of its file, text that the only expected finding must contain (empty for a clean file)
LOCK_CASES = [
    # Where a lock comes from
    ("registry", f"void Job(ptr<Server> server) {{ {FIND} cr->Move(); }}\nstatic void Start(ptr<Server> server) {{ Post([server]() FO_DEFERRED {{ Job(server); }}); }}",
     "the result of Server::FindCritter"),
    ("registry_field", f"void Job(ptr<Server> server) {{ {FIND} cr->_steps++; }}", "the result of Server::FindCritter"),
    ("registry_checked", f"void Job(ptr<Server> server) {{ {FIND} ValidateEntityAccess(cr.get()); cr->Move(); }}", ""),
    ("registry_probed", f"void Job(ptr<Server> server) {{ {FIND} if (!IsEntityAccessValid(cr.get())) {{ return; }} cr->Move(); }}", ""),
    ("registry_locked", f"void Job(ptr<Server> server) {{ {FIND} ScopedSyncContext locks {{}}; locks.Sync(cr.get()); cr->Move(); }}", ""),
    ("other_locked", f"void Job(ptr<Server> server, nptr<Critter> other) {{ {FIND} ScopedSyncContext locks {{}}; locks.Sync(other); cr->Move(); }}", "FindCritter"),
    ("lock_scope_ended", f"void Job(ptr<Server> server) {{ {FIND} {{ ScopedSyncContext locks {{}}; locks.Sync(cr.get()); }} cr->Move(); }}", "the end of the nested lock scope"),
    ("lock_released", f"void Job(ptr<Server> server) {{ {FIND} ScopedSyncContext locks {{}}; locks.Sync(cr.get()); locks.GetContext().Release(); cr->Move(); }}", "Release at line"),
    ("lock_replaced", f"void Job(ptr<Server> server, nptr<Critter> other) {{ {FIND} ScopedSyncContext locks {{}}; locks.Sync(cr.get()); locks.Sync(other); cr->Move(); }}", "Sync at line"),
    ("locks_yielded", f"void Job(ptr<Server> server) {{ {FIND} ScopedSyncContext locks {{}}; locks.Sync(cr.get()); locks.GetContext().YieldLocks(); cr->Move(); }}", ""),
    ("null_branch", "void Job(nptr<Critter> cr) { ScopedSyncContext locks {}; locks.Sync(cr); if (!cr) { return; } cr->Move(); }", ""),
    ("one_branch", f"void Job(ptr<Server> server, bool flag) {{ {FIND} if (flag) {{ ValidateEntityAccess(cr.get()); }} cr->Move(); }}", "FindCritter"),
    ("choice", f"void Job(ptr<Server> server, nptr<Critter> mine, bool flag) {{ {FIND} (flag ? mine : cr)->Move(); }}", "the result of Server::FindCritter"),
    ("choice_exchanged", f"void Job(ptr<Server> server, nptr<Critter> mine, bool flag) {{ {FIND} (flag ? cr : mine)->Move(); }}", "the result of Server::FindCritter"),
    ("choice_checked", f"void Job(ptr<Server> server, nptr<Critter> mine, bool flag) {{ {FIND} ValidateEntityAccess(cr.get()); (flag ? mine : cr)->Move(); }}", ""),
    ("choice_checked_as_one", f"void Job(ptr<Server> server, nptr<Critter> mine, bool flag) {{ {FIND} ValidateEntityAccess((flag ? mine : cr).get()); cr->Move(); }}", "the result of Server::FindCritter"),
    ("raw_cast", "FO_SCRIPT_API void Job(ptr<Map> self, void* value) { ptr<Critter> cr {reinterpret_cast<Critter*>(value)}; cr->Move(); }", "raw cast"),
    ("created", "void Job() { ptr<Critter> cr {make_refcounted<Critter>()}; cr->Move(); }", ""),
    ("published", "void Job(ptr<Server> server) { ptr<Critter> cr {make_refcounted<Critter>()}; server->RegisterCritter(cr); cr->Move(); }", "is not locked yet"),
    ("adopted", "FO_SCRIPT_API void Job(ptr<Critter> self) { ptr<Item> item {make_refcounted<Item>()}; self->AddItem(item); item->Use(); }", ""),
    # What needs no lock of the entity
    ("constant_field", f"int Job(ptr<Server> server) {{ nptr<Critter> cr {{server->FindCritter(1)}}; return cr ? cr->GetId() : 0; }}", ""),
    ("constant_field_that_remembers", "struct Gauge1 { int Find(int id) const { return Last = id; } mutable int Last {}; };\nclass Meter1 : public ServerEntity { public: const Gauge1 _gauge {}; };\n"
        "FO_SCRIPT_API int Job(ptr<Critter> self, ptr<Meter1> other) { return other->_gauge.Find(5); }", "without the lock of other, which Meter1::_gauge needs"),
    ("constant_field_with_data", "struct Gauge2 { int Find(int id) const { return Last + id; } int Last {}; };\nclass Meter2 : public ServerEntity { public: const Gauge2 _gauge {}; };\n"
        "FO_SCRIPT_API int Job(ptr<Critter> self, ptr<Meter2> other) { return other->_gauge.Find(5); }", ""),
    ("atomic_field", "void Job(FO_LTA_ACCEPTS_DESTROYED ptr<Map> map) { Post([map]() FO_DEFERRED { map->GetVisits(); }); }", ""),
    ("mutex_field", "void Job(FO_LTA_ACCEPTS_DESTROYED ptr<Map> map) { Post([map]() FO_DEFERRED { map->CountHits(); }); }", ""),
    ("mutex_field_unwatched", DEN.format("Unwatched", "return _uses;"), "it needs _locker, which nothing holds here"),
    ("mutex_field_unwatched_locked", DEN.format("Watched", "scoped_lock locker {_locker}; return _uses;"), ""),
    # A link may be compared without a lock, but whoever changes it or uses the entity behind it needs the one of its owner
    link_case("link_compared", "if (!host->GetGuest()) { return; }", ""),
    link_case("link_used", "host->TellGuest();", "captured by a callback"),
    link_case("link_used_from_getter", "if (@Guest* guest {host->GetGuest()}) { guest->Tell(); }", "captured by a callback"),
    link_case("link_used_as_argument", "Look(host->GetGuest());", "captured by a callback"),
    link_case("link_checked", "ValidateEntityAccess(host->GetGuest());", "captured by a callback"),
    link_case("link_cut", "host->Part();", "captured by a callback"),
    link_case("link_taken", "if (refcount_nptr<@Guest> guest {host->TakeGuest()}) { guest->Tell(); }", ""),
    link_case("link_taken_without_mutex", "if (refcount_nptr<@Guest> guest {try_hold_ref(host->_guestOf@.load())}) { guest->Tell(); }", "captured by a callback"),
    link_case("link_cut_without_mutex", "FO_SCRIPT_API void Job(ptr<@Host> self) { self->_guestOf@.store(nullptr); }", "without the mutex that is held here"),
    link_case("link_of_receiver", "FO_SCRIPT_API void Job(ptr<@Host> self) { self->TellGuest(); self->Part(); }", ""),
    link_case("link_after_scripts", "FO_SCRIPT_API void Job(ptr<@Host> self) { @Guest* guest {self->GetGuest()}; Scripts(); if (guest) { guest->Tell(); } }", "Scripts at line"),
    link_case("link_held_over_scripts", "FO_SCRIPT_API void Job(ptr<@Host> self) { refcount_nptr<@Guest> guest {self->GetGuest()}; Scripts(); if (guest) { guest->Tell(); } }", ""),
    # One that counts its guest may be taken from any thread, and everything else about it stays the same
    link_case("counting_link_compared", "if (!host->GetGuest()) { return; }", "", COUNTING_HOST),
    link_case("counting_link_taken", "if (refcount_nptr<@Guest> guest {host->TakeGuest()}) { guest->Tell(); }", "", COUNTING_HOST),
    link_case("counting_link_used", "host->TellGuest();", "captured by a callback", COUNTING_HOST),
    link_case("counting_link_used_from_getter", "if (@Guest* guest {host->GetGuest()}) { guest->Tell(); }", "captured by a callback", COUNTING_HOST),
    link_case("counting_link_cut", "host->Part();", "captured by a callback", COUNTING_HOST),
    link_case("counting_link_exchanged", "if (refcount_nptr<@Guest> guest {host->_guestOf@.exchange(nullptr)}) { guest->Tell(); }", "captured by a callback", COUNTING_HOST),
    link_case("counting_link_of_receiver", "FO_SCRIPT_API void Job(ptr<@Host> self) { self->TellGuest(); self->Part(); }", "", COUNTING_HOST),
    link_case("counting_link_cut_then_used", "FO_SCRIPT_API void Job(ptr<@Host> self) { refcount_nptr<@Guest> guest {self->TakeGuest()}; self->Part(); if (guest) { guest->SetValue(1); } }", "Part at line", COUNTING_HOST),
    # Cover that comes through a link ends together with it, whatever keeps the entity in memory
    link_case("link_cut_then_used", "FO_SCRIPT_API void Job(ptr<@Host> self) { @Guest* guest {self->GetGuest()}; self->Part(); if (guest) { guest->SetValue(1); } }", "Part at line"),
    link_case("link_cut_then_used_counted", "FO_SCRIPT_API void Job(ptr<@Host> self) { refcount_nptr<@Guest> guest {self->TakeGuest()}; self->Part(); if (guest) { guest->SetValue(1); } }", "Part at line"),
    link_case("link_cut_then_used_retained", "FO_SCRIPT_API void Job(ptr<@Host> self) { refcount_nptr<@Guest> guest {self->TakeGuest()}; EnsureEntitySynced(guest.operator->()); self->Part(); if (guest) { guest->SetValue(1); } }", ""),
    link_case("link_used_then_cut", "FO_SCRIPT_API void Job(ptr<@Host> self) { if (@Guest* guest {self->GetGuest()}) { guest->SetValue(1); } self->Part(); }", ""),
    link_case("link_cut_in_callee", "static void PartLater@(ptr<@Host> host) { host->Part(); }\nFO_SCRIPT_API void Job(ptr<@Host> self) { @Guest* guest {self->GetGuest()}; PartLater@(self); if (guest) { guest->SetValue(1); } }", "PartLaterLinkCutInCallee at line"),
    link_case("link_cut_by_guest", "FO_SCRIPT_API void Job(ptr<@Guest> self, FO_LTA_REQUIRES_COVER ptr<@Host> host) { ValidateEntityAccess(host.get()); host->Part(); self->SetValue(1); }", "Part"),
    link_case("link_cut_by_guest_retained", "FO_SCRIPT_API void Job(ptr<@Guest> self, FO_LTA_REQUIRES_COVER ptr<@Host> host) { ValidateEntityAccess(host.get()); EnsureEntitySynced(self.get()); host->Part(); self->SetValue(1); }", ""),
    link_case("link_cut_elsewhere", "FO_SCRIPT_API void Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<@Host> host) { ValidateEntityAccess(host.get()); host->Part(); self->Update(); }", ""),
    # What any thread reads may change only before others know the entity
    ("settled_read", "void Job(FO_LTA_ACCEPTS_DESTROYED ptr<Map> map) { Post([map]() FO_DEFERRED { map->GetKind(); }); }", ""),
    ("settled_new", "void Job() { ptr<Critter> cr {make_refcounted<Critter>()}; cr->SetKind(1); }", ""),
    ("published_with_lock", "void Job(ptr<Server> server, ptr<Item> bag) { EnsureEntitySynced(bag.get()); ptr<Critter> cr {make_refcounted<Critter>()}; cr->SetEntityLock(bag->GetEntityLock()); server->RegisterCritter(cr); cr->Move(); }", ""),
    ("published_with_foreign_lock", "void Job(ptr<Server> server, ptr<Item> bag) { ptr<Critter> cr {make_refcounted<Critter>()}; cr->SetEntityLock(bag->GetEntityLock()); server->RegisterCritter(cr); }", "it shares a lock that may not be held itself"),
    ("settled_published", "void Job(ptr<Server> server) { ptr<Critter> cr {make_refcounted<Critter>()}; server->RegisterCritter(cr); cr->SetKind(1); }", "is not locked yet"),
    ("settled_locked", f"void Job(ptr<Server> server) {{ {FIND} ScopedSyncContext locks {{}}; locks.Sync(cr.get()); cr->SetKind(1); }}", "which read this without a lock"),
    ("settled_receiver", "FO_SCRIPT_API void Job(ptr<Critter> self) { self->SetKind(1); }", "SetKind needs"),
    ("settled_reference", f"static void Fill(int& kind) {{ kind = 1; }}\nvoid Job(ptr<Server> server) {{ {FIND} ScopedSyncContext locks {{}}; locks.Sync(cr.get()); Fill(cr->_kind); }}", "which read this without a lock"),
    ("settled_constructor", "class Door : public ServerEntity { public: explicit Door(int kind) { _kind = kind; } };\nvoid Job() { ptr<Door> door {make_refcounted<Door>()}; door->GetKind(); }", ""),
    ("published_by_constructor_of_base", "class Door1 : public ServerEntity { public: Door1() { scoped_lock all {Locker}; All.emplace_back(this); } static inline mutex Locker {}; static inline vector<ptr<ServerEntity>> All FO_TSA_GUARDED_BY(Locker) {}; };\nclass Door2 : public Door1 { public: Door2() { SetValue(1); } };\nvoid Job() { make_refcounted<Door2>(); }", "an entity that an earlier constructor gives to others"),
    ("after_quiet_constructor_of_base", "class Door3 : public ServerEntity { public: Door3() { SetValue(2); } };\nclass Door4 : public Door3 { public: Door4() { SetValue(1); } };\nvoid Job() { make_refcounted<Door4>(); }", ""),
    # Needs that pass to the caller
    ("helper", f"static void Step(ptr<Critter> cr) {{ cr->Move(); }}\nvoid Job(ptr<Server> server) {{ {FIND} Step(cr.take_not_null()); }}", "is used by Step"),
    ("helper_locked", f"static void Step(ptr<Critter> cr) {{ cr->Move(); }}\nvoid Job(ptr<Server> server) {{ {FIND} ScopedSyncContext locks {{}}; locks.Sync(cr.get()); Step(cr.take_not_null()); }}", ""),
    ("helper_replaces", f"static void Drop(SyncContext& locks) {{ locks.Release(); }}\nvoid Job(ptr<Server> server) {{ {FIND} ScopedSyncContext locks {{}}; locks.Sync(cr.get()); Drop(locks.GetContext()); cr->Move(); }}", "Drop at line"),
    ("function_value", "static void Step(ptr<Critter> cr) { cr->Move(); }\nusing Handler = void (*)(ptr<Critter>);\nHandler Choose() { return &Step; }", "whoever holds a pointer to this function"),
    ("export_receiver", "FO_SCRIPT_API void Job(ptr<Critter> self) { self->Move(); }", ""),
    ("export_argument", "FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Item> item) { item->Use(); }", "a script may call it without the lock of item"),
    ("export_argument_checked", "FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Item> item) { ValidateEntityAccess(item.get()); item->Use(); }", ""),
    ("export_list", "FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER vector<ptr<Item>> items) { for (ptr<Item> item : items) { item->Use(); } }", "without the lock of items"),
    ("export_list_checked", "FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER vector<ptr<Item>> items) { for (ptr<Item> item : items) { ValidateEntityAccess(item.get()); } for (ptr<Item> item : items) { item->Use(); } }", ""),
    ("export_holder", "FO_SCRIPT_API void Job(ptr<Critter> self) { nptr<Map> map {self->GetMap()}; if (map) { map->Update(); } }", "the holder of self"),
    ("export_holder_checked", "FO_SCRIPT_API void Job(ptr<Critter> self) { nptr<Map> map {self->GetMap()}; if (map) { ValidateEntityAccess(map.get()); map->Update(); } }", ""),
    # However many calls lie between, the finding names the place that uses the data
    ("helper_of_helper", f"static void Deep1(ptr<Critter> cr) {{ cr->_steps++; }}\nstatic void Middle1(ptr<Critter> cr) {{ Deep1(cr); }}\nvoid Job(ptr<Server> server) {{ {FIND} Middle1(cr.take_not_null()); }}", "Middle1, but it has no proved cover (the result of Server::FindCritter); the use is Critter::_steps in Deep1 at helper_of_helper.cpp:2"),
    ("export_argument_of_helper", "static void Deep2(ptr<Item> item) { item->_uses++; }\nstatic void Middle2(ptr<Item> item) { Deep2(item); }\nFO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Item> item) { Middle2(item); }", "right before the use; the use is Item::_uses in Deep2 at export_argument_of_helper.cpp:2"),
    ("export_argument_of_helper_checked", "static void Deep3(ptr<Item> item) { item->_uses++; }\nstatic void Middle3(ptr<Item> item) { Deep3(item); }\nFO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Item> item) { ValidateEntityAccess(item.get()); Middle3(item); }", ""),
    # What scripts and other threads may take away
    ("own_after_scripts", "FO_SCRIPT_API void Job(ptr<Critter> self) { Scripts(); if (self->IsDestroyed()) { return; } self->Move(); }", "after scripts ran"),
    ("held_after_scripts", "FO_SCRIPT_API void Job(ptr<Critter> self) { EnsureEntitySynced(self.get()); Scripts(); if (self->IsDestroyed()) { return; } self->Move(); }", ""),
    ("part", "FO_SCRIPT_API void Job(ptr<Critter> self) { nptr<Item> item {self->GetItem()}; if (item) { item->Use(); } }", ""),
    ("part_after_scripts", "FO_SCRIPT_API void Job(ptr<Critter> self) { EnsureEntitySynced(self.get()); nptr<Item> item {self->GetItem()}; Scripts(); if (!item || item->IsDestroyed()) { return; } item->Use(); }", "Scripts at line"),
    ("part_held", "FO_SCRIPT_API void Job(ptr<Critter> self) { nptr<Item> item {self->GetItem()}; EnsureEntitySynced(item.get()); Scripts(); if (!item || item->IsDestroyed()) { return; } item->Use(); }", ""),
    ("part_checked_again", "FO_SCRIPT_API void Job(ptr<Critter> self) { nptr<Item> item {self->GetItem()}; Scripts(); if (!item || item->IsDestroyed()) { return; } ValidateEntityAccess(item.get()); item->Use(); }", ""),
    ("own_after_scripts_of_helper", "static void Deep4(ptr<Critter> cr) { Scripts(); cr->_steps++; }\nstatic void Middle4(ptr<Critter> cr) { Deep4(cr); }\nFO_SCRIPT_API void Job(ptr<Critter> self) { Middle4(self); }", "the use is Critter::_steps in Deep4 at own_after_scripts_of_helper.cpp:2"),
    ("neighbours", "FO_SCRIPT_API void Job(ptr<Critter> self) { nptr<Map> map {self->GetMap()}; if (map) { ValidateEntityAccess(map.get()); for (ptr<Critter> cr : self->_friends) { cr->Move(); } } }", ""),
    ("neighbours_unlocked", "FO_SCRIPT_API void Job(ptr<Critter> self) { for (ptr<Critter> cr : self->_friends) { cr->Move(); } }", "the holder of self"),
    ("neighbours_nowhere", "FO_SCRIPT_API void Job(ptr<Critter> self) { if (self->GetParent()) { return; } for (ptr<Critter> cr : self->_friends) { cr->Move(); } }", "_friends of an entity without a holder"),
    ("fixed_holder_replaced", "static void Hang(ptr<Map> map, ptr<ServerEntity> place) { map->SetParent(place.get()); }\nFO_SCRIPT_API void Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<Critter> cr) { ValidateEntityAccess(cr.get()); EnsureEntitySynced(self.get()); Hang(self, cr.get()); }", "names the first one"),
    ("fixed_holder_replaced_again", "static void Hang2(ptr<Map> map, ptr<ServerEntity> place) { map->SetParent(place.get()); }\nvoid Job(ptr<Critter> cr) { ptr<Map> map {make_refcounted<Map>()}; map->SetParent(cr.get()); Hang2(map, cr.get()); }", "may be there already"),
    ("fixed_holder_new", "void Job(ptr<Critter> cr) { ptr<Map> map {make_refcounted<Map>()}; map->SetParent(cr.get()); }", ""),
    ("fixed_holder_new_locked", "void Job(ptr<Critter> cr) { ptr<Map> map {make_refcounted<Map>()}; EnsureFreshEntitySynced(map.get()); map->SetParent(cr.get()); }", ""),
    ("fixed_holder_after_scripts", "void Job(ptr<Critter> cr) { ptr<Map> map {make_refcounted<Map>()}; EnsureFreshEntitySynced(map.get()); TellScripts(map.get()); map->SetParent(cr.get()); }", "may be there already"),
    ("fixed_holder_expected", "static void Late1(ptr<Map> map) { Scripts(); nptr<ServerEntity> place {map->GetParent()}; if (place) { place->SetValue(1); } }\nvoid Job(ptr<Critter> cr) { ptr<Map> map {make_refcounted<Map>()}; EnsureFreshEntitySynced(map.get()); Late1(map); }", "is not there yet"),
    ("fixed_holder_there", "static void Late2(ptr<Map> map) { Scripts(); nptr<ServerEntity> place {map->GetParent()}; if (place) { place->SetValue(1); } }\nvoid Job(ptr<Critter> cr) { ptr<Map> map {make_refcounted<Map>()}; EnsureFreshEntitySynced(map.get()); map->SetParent(cr.get()); Late2(map); }", ""),
    ("fixed_holder_checked", "static void Late3(ptr<Map> map) { Scripts(); nptr<ServerEntity> place {map->GetParent()}; if (place) { place->SetValue(1); } }\nFO_SCRIPT_API void Job(ptr<Map> self) { EnsureEntitySynced(self.get()); ValidateEntityAccess(self->GetParent()); Late3(self); }", ""),
    ("movable_holder_checked", "static void Late4(ptr<Item> item) { Scripts(); nptr<ServerEntity> place {item->GetParent()}; if (place) { place->SetValue(1); } }\nFO_SCRIPT_API void Job(ptr<Item> self) { EnsureEntitySynced(self.get()); ValidateEntityAccess(self->GetParent()); Late4(self); }", "Late4"),
    ("fixed_holder_wait", "FO_SCRIPT_API void Job(ptr<Map> self, nptr<Critter> other) { EnsureEntitySynced(self.get()); nptr<ServerEntity> place {self->GetParent()}; if (!place) { return; } ValidateEntityAccess(place); EnsureEntitySynced(place); { ScopedSyncContext locks {}; locks.Sync(other); } if (self->IsDestroyed()) { return; } place = self->GetParent(); if (place) { place->SetValue(1); } }", ""),
    ("movable_holder_wait", "FO_SCRIPT_API void Job(ptr<Item> self, nptr<Critter> other) { EnsureEntitySynced(self.get()); nptr<ServerEntity> place {self->GetParent()}; if (!place) { return; } ValidateEntityAccess(place); EnsureEntitySynced(place); { ScopedSyncContext locks {}; locks.Sync(other); } if (self->IsDestroyed()) { return; } place = self->GetParent(); if (place) { place->SetValue(1); } }", "Sync at line"),
    ("fixed_holder_wait_unlocked", "FO_SCRIPT_API void Job(ptr<Map> self, nptr<Critter> other) { EnsureEntitySynced(self.get()); nptr<ServerEntity> place {self->GetParent()}; if (!place) { return; } ValidateEntityAccess(place); { ScopedSyncContext locks {}; locks.Sync(other); } if (self->IsDestroyed()) { return; } place = self->GetParent(); if (place) { place->SetValue(1); } }", "nothing holds its lock until then"),
    ("fixed_holder_after_wait", "FO_SCRIPT_API void Job(ptr<Map> self, nptr<Critter> other) { EnsureEntitySynced(self.get()); nptr<ServerEntity> place {self->GetParent()}; if (place) { return; } { ScopedSyncContext locks {}; locks.Sync(other); } if (self->IsDestroyed()) { return; } place = self->GetParent(); if (place) { place->SetValue(1); } }", "nothing holds its lock until then"),
    ("fixed_holder_asked", "static void Hang3(ptr<Map> map, ptr<ServerEntity> place) { if (map->GetParent()) { return; } map->SetParent(place.get()); }\nFO_SCRIPT_API void Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<Critter> cr) { ValidateEntityAccess(cr.get()); EnsureEntitySynced(self.get()); Hang3(self, cr.get()); }", ""),
    ("fixed_holder_asked_by_name", "FO_SCRIPT_API void Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<Critter> cr) { ValidateEntityAccess(cr.get()); EnsureEntitySynced(self.get()); nptr<ServerEntity> place {self->GetParent()}; if (!place) { self->SetParent(cr.get()); } }", ""),
    ("fixed_holder_asked_too_early", "FO_SCRIPT_API void Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<Critter> cr) { EnsureEntitySynced(self.get()); nptr<ServerEntity> place {self->GetParent()}; if (!place) { Scripts(); ValidateEntityAccess(cr.get()); self->SetParent(cr.get()); } }", "names the first one"),
    ("fixed_holder_asked_for_class", "FO_SCRIPT_API void Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<Critter> cr) { ValidateEntityAccess(cr.get()); EnsureEntitySynced(self.get()); if (!self->GetParent().dyn_cast<Critter>()) { self->SetParent(cr.get()); } }", "names the first one"),
    ("fixed_holder_asked_in_callee", "class FO_LTA_FIXED_HOLDER Yard1 : public ServerEntity { public: template<typename T> FO_LTA_HOLDER_COVER nptr<T> GetOwner() const { return GetParent().dyn_cast<T>(); } };\nFO_SCRIPT_API void Job(ptr<Yard1> self, FO_LTA_REQUIRES_COVER ptr<Critter> cr) { ValidateEntityAccess(cr.get()); EnsureEntitySynced(self.get()); if (!self->GetOwner<Critter>()) { self->SetParent(cr.get()); } }", "names the first one"),
    ("fixed_holder_asked_in_callee_by_name", "class FO_LTA_FIXED_HOLDER Yard2 : public ServerEntity { public: template<typename T> FO_LTA_HOLDER_COVER nptr<T> GetOwner() const { return GetParent().dyn_cast<T>(); } };\nFO_SCRIPT_API void Job(ptr<Yard2> self, FO_LTA_REQUIRES_COVER ptr<Critter> cr) { ValidateEntityAccess(cr.get()); EnsureEntitySynced(self.get()); nptr<Critter> place {self->GetOwner<Critter>()}; if (!place) { self->SetParent(cr.get()); } }", "names the first one"),
    ("fixed_holder", "FO_SCRIPT_API void Job(ptr<Map> self) { Scripts(); if (self->IsDestroyed()) { return; } self->Update(); }", ""),
    ("new_holder", "static void Give(ptr<Critter> cr, ptr<Item> item) { item->SetParent(cr.get()); }\nFO_SCRIPT_API void Job(ptr<Critter> self) { nptr<Item> item {self->GetItem()}; if (item) { Give(self, item.take_not_null()); } }", "which Give replaces"),
    ("new_holder_held", "static void Give(ptr<Critter> cr, ptr<Item> item) { item->SetParent(cr.get()); }\nFO_SCRIPT_API void Job(ptr<Critter> self) { nptr<Item> item {self->GetItem()}; if (item) { EnsureEntitySynced(item.get()); Give(self, item.take_not_null()); } }", ""),
    ("other_holder", "FO_SCRIPT_API void Job(ptr<Item> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) { EnsureEntitySynced(self.get()); self->SetParent(other.get()); nptr<ServerEntity> holder {self->GetParent()}; if (holder) { holder->SetValue(1); } }", "without the lock of other"),
    ("other_holder_checked", "FO_SCRIPT_API void Job(ptr<Item> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) { EnsureEntitySynced(self.get()); ValidateEntityAccess(other.get()); self->SetParent(other.get()); nptr<ServerEntity> holder {self->GetParent()}; if (holder) { holder->SetValue(1); } }", ""),
    # An entity without a holder may get one as soon as scripts or other threads have a turn
    ("alone", "FO_SCRIPT_API void Job(ptr<Critter> self) { EnsureEntitySynced(self.get()); self->SetParent(nullptr); nptr<ServerEntity> up {self->GetParent()}; if (up) { up->SetValue(1); } }", ""),
    ("alone_after_scripts", "FO_SCRIPT_API void Job(ptr<Critter> self) { EnsureEntitySynced(self.get()); self->SetParent(nullptr); Scripts(); nptr<ServerEntity> up {self->GetParent()}; if (up) { up->SetValue(1); } }", "Scripts at line"),
    ("alone_after_wait", "FO_SCRIPT_API void Job(ptr<Critter> self, nptr<Critter> other) { ScopedSyncContext locks {}; locks.Sync(self.get()); self->SetParent(nullptr); locks.Sync(other); nptr<ServerEntity> up {self->GetParent()}; if (up) { up->SetValue(1); } }", "Sync at line"),
    ("alone_by_question", "FO_SCRIPT_API void Job(ptr<Critter> self) { if (self->GetParent()) { return; } nptr<ServerEntity> up {self->GetParent()}; if (up) { up->SetValue(1); } }", ""),
    ("alone_by_question_after_scripts", "FO_SCRIPT_API void Job(ptr<Critter> self) { EnsureEntitySynced(self.get()); if (self->GetParent()) { return; } Scripts(); nptr<ServerEntity> up {self->GetParent()}; if (up) { up->SetValue(1); } }", "Scripts at line"),
    # An id is written apart from the holder, so it is no proof
    ("alone_by_id", "FO_SCRIPT_API void Job(ptr<Critter> self) { if (self->GetMapId()) { return; } nptr<ServerEntity> up {self->GetParent()}; if (up) { up->SetValue(1); } }", "the holder of self"),
    ("alone_by_null", "FO_SCRIPT_API void Job(ptr<Critter> self) { if (self->GetParent() == nullptr) { nptr<ServerEntity> up {self->GetParent()}; if (up) { up->SetValue(1); } } }", ""),
    ("alone_by_null_of_class", "class Yard3 : public ServerEntity { public: template<typename T> FO_LTA_HOLDER_COVER nptr<T> GetOwner() const { return GetParent().dyn_cast<T>(); } };\nFO_SCRIPT_API void Job(ptr<Yard3> self) { if (self->GetOwner<Critter>() == nullptr) { nptr<ServerEntity> up {self->GetParent()}; if (up) { up->SetValue(1); } } }", "without the lock of the holder of self"),
    ("alone_new", "void Job() { ptr<Item> item {make_refcounted<Item>()}; Scripts(); nptr<ServerEntity> up {item->GetParent()}; if (up) { up->SetValue(1); } }", ""),
    # Whoever finds one of two new entities may find the other one through it
    ("new_part_published", "void Job(ptr<Server> server) { scoped_lock all {server->_allLocker}; ptr<Critter> cr {make_refcounted<Critter>()}; ptr<Item> item {make_refcounted<Item>()}; cr->AddItem(item); server->_all.emplace(1, cr); item->Use(); }", "others can find it"),
    ("new_part_unlocked", "void Job(ptr<Server> server) { scoped_lock all {server->_allLocker}; ptr<Critter> cr {make_refcounted<Critter>()}; ptr<Item> item {make_refcounted<Item>()}; cr->AddItem(item); { ScopedSyncContext locks {}; EnsureFreshEntitySynced(cr.get()); server->_all.emplace(1, cr); } item->Use(); }", "the end of the nested lock scope"),
    ("new_part_locked", "void Job(ptr<Server> server) { scoped_lock all {server->_allLocker}; ptr<Critter> cr {make_refcounted<Critter>()}; ptr<Item> item {make_refcounted<Item>()}; cr->AddItem(item); EnsureFreshEntitySynced(cr.get()); server->_all.emplace(1, cr); item->Use(); }", ""),
    ("new_published_by_callee", "static void Show1(ptr<Server> server, ptr<Critter> cr) { scoped_lock all {server->_allLocker}; server->_all.emplace(1, cr); }\nvoid Job(ptr<Server> server) { ptr<Critter> cr {make_refcounted<Critter>()}; Show1(server, cr); cr->Move(); }", "other threads can find it from now on"),
    ("new_published_in_scope_of_callee", "static void Show2(ptr<Server> server, ptr<Critter> cr) { ScopedSyncContext locks {}; EnsureFreshEntitySynced(cr.get()); scoped_lock all {server->_allLocker}; server->_all.emplace(1, cr); }\nvoid Job(ptr<Server> server) { ptr<Critter> cr {make_refcounted<Critter>()}; Show2(server, cr); cr->Move(); }", "others can find it in _all"),
    ("new_registered_in_scope_of_callee", "static void Show3(ptr<Server> server, ptr<Critter> cr) { ScopedSyncContext locks {}; EnsureFreshEntitySynced(cr.get()); server->RegisterCritter(cr); }\nvoid Job(ptr<Server> server) { ptr<Critter> cr {make_refcounted<Critter>()}; Show3(server, cr); cr->Move(); }", "others can find it in"),
    ("new_published_two_calls_away", "static void Show4(ptr<Server> server, ptr<Critter> cr) { ScopedSyncContext locks {}; EnsureFreshEntitySynced(cr.get()); scoped_lock all {server->_allLocker}; server->_all.emplace(1, cr); }\nstatic void Pass4(ptr<Server> server, ptr<Critter> cr) { Show4(server, cr); }\nvoid Job(ptr<Server> server) { ptr<Critter> cr {make_refcounted<Critter>()}; Pass4(server, cr); cr->Move(); }", "others can find it in Show4"),
    ("new_locked_and_published_in_scope_of_callee", "static void Show5(ptr<Server> server, ptr<Critter> cr) { ScopedSyncContext locks {}; EnsureFreshEntitySynced(cr.get()); scoped_lock all {server->_allLocker}; server->_all.emplace(1, cr); }\nvoid Job(ptr<Server> server) { ptr<Critter> cr {make_refcounted<Critter>()}; EnsureFreshEntitySynced(cr.get()); Show5(server, cr); cr->Move(); }", ""),
    ("new_locked_for_caller_and_published", "static void Show6(ptr<Server> server, ptr<Critter> cr) { EnsureFreshEntitySynced(cr.get()); scoped_lock all {server->_allLocker}; server->_all.emplace(1, cr); }\nvoid Job(ptr<Server> server) { ptr<Critter> cr {make_refcounted<Critter>()}; Show6(server, cr); cr->Move(); }", ""),
    ("new_told_scripts_in_scope_of_callee", "static void Show7(ptr<Critter> cr) { ScopedSyncContext locks {}; EnsureFreshEntitySynced(cr.get()); TellScripts(cr.get()); }\nvoid Job() { ptr<Critter> cr {make_refcounted<Critter>()}; Show7(cr); cr->Move(); }", "others can find it in scripts called by"),
    ("new_told_scripts_in_scope_of_callee_and_locked_again", "static void Show8(ptr<Critter> cr) { ScopedSyncContext locks {}; EnsureFreshEntitySynced(cr.get()); TellScripts(cr.get()); }\nvoid Job() { ptr<Critter> cr {make_refcounted<Critter>()}; Show8(cr); EnsureFreshEntitySynced(cr.get()); cr->Move(); }", ""),
    ("new_fired_in_scope_of_callee", "static void Show9(ptr<Server> server, ptr<Critter> cr) { ScopedSyncContext locks {}; EnsureFreshEntitySynced(cr.get()); server->OnCritter.Fire(cr); }\nvoid Job(ptr<Server> server) { ptr<Critter> cr {make_refcounted<Critter>()}; Show9(server, cr); cr->Move(); }", "others can find it in scripts called by OnCritter"),
    ("new_locked_and_fired_in_scope_of_callee", "static void Show10(ptr<Server> server, ptr<Critter> cr) { ScopedSyncContext locks {}; EnsureFreshEntitySynced(cr.get()); server->OnCritter.Fire(cr); }\nvoid Job(ptr<Server> server) { ptr<Critter> cr {make_refcounted<Critter>()}; EnsureFreshEntitySynced(cr.get()); Show10(server, cr); cr->Move(); }", ""),
    ("new_with_event_fired_in_scope_of_callee", "static void Show11(ptr<Critter> cr) { ScopedSyncContext locks {}; EnsureFreshEntitySynced(cr.get()); cr->OnMove.Fire(1); }\nvoid Job() { ptr<Critter> cr {make_refcounted<Critter>()}; Show11(cr); cr->Move(); }", "others can find it in scripts called by OnMove"),
    ("known_fired_in_scope_of_callee", "static void Show12(ptr<Server> server, ptr<Critter> cr) { ScopedSyncContext locks {}; locks.Sync(cr.get()); server->OnCritter.Fire(cr); }\nvoid Job(ptr<Server> server) { nptr<Critter> cr {server->FindCritter(1)}; if (!cr) { return; } Show12(server, cr.take_not_null()); }", ""),
    ("new_published_under_other_name_in_scope_of_callee", "static void Show13(ptr<Server> server, ptr<Critter> cr) { ScopedSyncContext locks {}; EnsureFreshEntitySynced(cr.get()); ptr<Critter> same {cr}; server->RegisterCritter(same); }\nvoid Job(ptr<Server> server) { ptr<Critter> cr {make_refcounted<Critter>()}; Show13(server, cr); cr->Move(); }", "others can find it in Server::RegisterCritter"),
    ("new_list_published_in_scope_of_callee", "static void Show14(ptr<Server> server, const vector<ptr<Critter>>& all) { ScopedSyncContext locks {}; for (ptr<Critter> cr : all) { EnsureFreshEntitySynced(cr.get()); server->RegisterCritter(cr); } }\nvoid Job(ptr<Server> server) { ptr<Critter> cr {make_refcounted<Critter>()}; vector<ptr<Critter>> all {}; all.emplace_back(cr); Show14(server, all); cr->Move(); }", "others can find it in Server::RegisterCritter"),
    ("new_list_locked_for_caller_and_published", "static void Show15(ptr<Server> server, const vector<ptr<Critter>>& all) { for (ptr<Critter> cr : all) { EnsureFreshEntitySynced(cr.get()); server->RegisterCritter(cr); } }\nvoid Job(ptr<Server> server) { ptr<Critter> cr {make_refcounted<Critter>()}; vector<ptr<Critter>> all {}; all.emplace_back(cr); Show15(server, all); cr->Move(); }", ""),
    ("new_locked_for_caller_and_published_on_one_way", "static void Show16(ptr<Server> server, ptr<Critter> cr, bool flag) { if (flag) { EnsureFreshEntitySynced(cr.get()); server->RegisterCritter(cr); } }\nvoid Job(ptr<Server> server, bool flag) { ptr<Critter> cr {make_refcounted<Critter>()}; Show16(server, cr, flag); cr->Move(); }", ""),
    ("new_locked_for_scope_of_function_between", "static void Show17(ptr<Server> server, ptr<Critter> cr) { EnsureFreshEntitySynced(cr.get()); server->RegisterCritter(cr); }\nstatic void Pass17(ptr<Server> server, ptr<Critter> cr) { ScopedSyncContext locks {}; Show17(server, cr); }\nvoid Job(ptr<Server> server) { ptr<Critter> cr {make_refcounted<Critter>()}; Pass17(server, cr); cr->Move(); }", "others can find it in Show17"),
    ("new_published_by_callback_of_callee", "static void Each1(ptr<Critter> cr, FO_LTA_NO_SCRIPTS const function<void(ptr<Critter>)>& step) { step(cr); }\nvoid Job(ptr<Server> server) { ptr<Critter> cr {make_refcounted<Critter>()}; Each1(cr, [server](ptr<Critter> any) { ScopedSyncContext locks {}; EnsureFreshEntitySynced(any.get()); server->RegisterCritter(any); }); cr->Move(); }", "the end of the nested lock scope"),
    ("new_locked_and_published_by_callback_of_callee", "static void Each2(ptr<Critter> cr, FO_LTA_NO_SCRIPTS const function<void(ptr<Critter>)>& step) { step(cr); }\nvoid Job(ptr<Server> server) { ptr<Critter> cr {make_refcounted<Critter>()}; EnsureFreshEntitySynced(cr.get()); Each2(cr, [server](ptr<Critter> any) { server->RegisterCritter(any); }); cr->Move(); }", ""),
    ("new_given_to_init_capture_in_scope_of_callee", "static void Show18(ptr<Critter> cr) { ScopedSyncContext locks {}; EnsureFreshEntitySynced(cr.get()); Post([keep = try_hold_ref(cr.get())]() FO_DEFERRED { ScopedSyncContext own {}; own.Sync(keep.get()); keep->Move(); }); }\nvoid Job() { ptr<Critter> cr {make_refcounted<Critter>()}; Show18(cr); cr->Move(); }", "others can find it in a callback that runs later"),
    ("new_id_given_to_init_capture_in_scope_of_callee", "static void Show19(ptr<Critter> cr) { ScopedSyncContext locks {}; EnsureFreshEntitySynced(cr.get()); Post([id = cr->GetId()]() FO_DEFERRED { if (id == 1) { return; } }); }\nvoid Job() { ptr<Critter> cr {make_refcounted<Critter>()}; Show19(cr); cr->Move(); }", ""),
    ("new_given_to_init_captures_one_in_another", "void Job() { ptr<Critter> cr {make_refcounted<Critter>()}; Post([keep = try_hold_ref(cr.get())]() FO_DEFERRED { Post([same = keep]() FO_DEFERRED { ScopedSyncContext own {}; own.Sync(same.get()); same->Move(); }); }); cr->Move(); }", "others can find it in a callback that runs later"),
    ("new_other_given_to_init_captures_one_in_another", "void Job() { ptr<Critter> cr {make_refcounted<Critter>()}; ptr<Critter> other {make_refcounted<Critter>()}; Post([keep = try_hold_ref(other.get())]() FO_DEFERRED { Post([same = keep]() FO_DEFERRED { ScopedSyncContext own {}; own.Sync(same.get()); same->Move(); }); }); cr->Move(); }", ""),
    # Nobody tells what a function object from elsewhere does with an entity, and data without one give it none
    ("new_given_to_unknown_callback", "struct Hook1 { function<void(ptr<Critter>)> Show {}; };\nvoid Job(const Hook1& hook) { ptr<Critter> cr {make_refcounted<Critter>()}; hook.Show(cr); }", "is not locked yet"),
    ("new_given_to_function_behind_pointer", "using Way3 = void (*)(ptr<Critter>);\nvoid Job(Way3 way) { ptr<Critter> cr {make_refcounted<Critter>()}; way(cr); }", "is not locked yet"),
    ("new_given_to_function_behind_pointer_and_used", "using Way4 = void (*)(ptr<Critter>);\nvoid Job(Way4 way) { ptr<Critter> cr {make_refcounted<Critter>()}; { ScopedSyncContext locks {}; EnsureFreshEntitySynced(cr.get()); way(cr); } cr->Move(); }", "the end of the nested lock scope"),
    ("new_given_to_function_in_field_and_used", "struct Table5 { void (*Show)(ptr<Critter>) {}; };\nvoid Job(const Table5& table) { ptr<Critter> cr {make_refcounted<Critter>()}; { ScopedSyncContext locks {}; EnsureFreshEntitySynced(cr.get()); table.Show(cr); } cr->Move(); }", "the end of the nested lock scope"),
    ("new_given_to_function_by_name_and_used", "static void Show6(ptr<Critter> cr) { ScopedSyncContext locks {}; EnsureFreshEntitySynced(cr.get()); cr->OnMove.Fire(1); }\nvoid Job() { ptr<Critter> cr {make_refcounted<Critter>()}; auto way {&Show6}; way(cr); if (cr->IsDestroyed()) { return; } cr->Move(); }", ("other threads can find it from now on", "it has no proved cover (the result of raw cast)")),
    # Such a function may show an entity to others if it asks for its lock before, for whoever calls it knows that others may have the entity
    ("function_value_that_shows_a_checked_entity", "static void Show7(ptr<Critter> cr) { ValidateEntityAccess(cr.get()); cr->OnMove.Fire(1); }\nusing Way7 = void (*)(ptr<Critter>);\nWay7 Choose7() { return &Show7; }", ""),
    ("function_value_that_registers_a_checked_entity", "static void Show8(ptr<Server> server, ptr<Critter> cr) { ValidateEntityAccess(cr.get()); server->RegisterCritter(cr); }\nusing Way8 = void (*)(ptr<Server>, ptr<Critter>);\nWay8 Choose8() { return &Show8; }", ""),
    ("new_locked_and_given_to_unknown_callback", "struct Hook2 { function<void(ptr<Critter>)> Show {}; };\nvoid Job(const Hook2& hook) { ptr<Critter> cr {make_refcounted<Critter>()}; EnsureFreshEntitySynced(cr.get()); hook.Show(cr); }", ""),
    ("new_data_given_to_unknown_callback", "struct Hook3 { function<void(nptr<Entity>)> Tell {}; };\nclass FO_LTA_ENTITY_STORAGE Data3 { public: explicit Data3(Properties& props) : _props {&props} { } void Tell(const Hook3& hook) { hook.Tell(_props->GetEntity()); } Properties* _props; };\nvoid Job(const Hook3& hook) { ptr<Critter> cr {make_refcounted<Critter>()}; Data3 data {cr->_props}; data.Tell(hook); }", "is not locked yet"),
    ("data_without_entity_given_to_unknown_callback", "struct Hook4 { function<void(nptr<Entity>)> Tell {}; };\nclass FO_LTA_ENTITY_STORAGE Data4 { public: explicit Data4(Properties& props) : _props {&props} { } void Tell(const Hook4& hook) { hook.Tell(_props->GetEntity()); } Properties* _props; };\nvoid Job(const Hook4& hook) { Properties props {}; Data4 data {props}; data.Tell(hook); }", ""),
    # A constructor may give its own object away
    ("new_published_by_constructor", "class Guard1 : public ServerEntity { public: Guard1() { scoped_lock all {Locker}; All.emplace_back(this); } void Step() { _steps++; } int _steps {}; static inline mutex Locker {}; static inline vector<ptr<ServerEntity>> All FO_TSA_GUARDED_BY(Locker) {}; };\nvoid Job() { ptr<Guard1> guard {make_refcounted<Guard1>()}; guard->Step(); }", "others can find it in Guard1::Guard1"),
    ("new_locked_and_published_by_constructor", "class Guard2 : public ServerEntity { public: Guard2() { EnsureFreshEntitySynced(this); scoped_lock all {Locker}; All.emplace_back(this); } void Step() { _steps++; } int _steps {}; static inline mutex Locker {}; static inline vector<ptr<ServerEntity>> All FO_TSA_GUARDED_BY(Locker) {}; };\nvoid Job() { ptr<Guard2> guard {make_refcounted<Guard2>()}; guard->Step(); }", ""),
    ("new_published_by_constructor_of_base", "class Guard3 : public ServerEntity { public: Guard3() { scoped_lock all {Locker}; All.emplace_back(this); } void Step() { _steps++; } int _steps {}; static inline mutex Locker {}; static inline vector<ptr<ServerEntity>> All FO_TSA_GUARDED_BY(Locker) {}; };\nclass Heir3 : public Guard3 { public: Heir3() : Guard3 {} { } };\nvoid Job() { ptr<Heir3> guard {make_refcounted<Heir3>()}; guard->Step(); }", "others can find it in Heir3::Heir3"),
    ("new_name_published", "void Job(ptr<Server> server) { scoped_lock all {server->_allLocker}; ptr<Critter> cr {make_refcounted<Critter>()}; ptr<Critter> other {cr}; server->_all.emplace(1, other); cr->Move(); }", "others can find it"),
    ("new_list_published", "void Job(ptr<Server> server) { scoped_lock all {server->_allLocker}; ptr<Critter> cr {make_refcounted<Critter>()}; vector<ptr<Critter>> list {}; list.emplace_back(cr); for (ptr<Critter> any : list) { server->_all.emplace(1, any); } cr->Move(); }", "others can find it"),
    ("new_other_published", "void Job(ptr<Server> server) { scoped_lock all {server->_allLocker}; ptr<Critter> cr {make_refcounted<Critter>()}; ptr<Critter> other {make_refcounted<Critter>()}; server->_all.emplace(1, other); cr->Move(); }", ""),
    # An entity is covered by its holder, but two handles that are null are equal, too
    ("holder_known", f"void Job(ptr<Server> server, ptr<ServerEntity> place) {{ {FIND} if (cr->GetParent() == place.get()) {{ cr->Move(); }} }}", ""),
    ("holder_known_there", f"void Job(ptr<Server> server, nptr<ServerEntity> place) {{ {FIND} if (!place) {{ return; }} nptr<ServerEntity> same {{place}}; if (cr->GetParent() == same) {{ cr->Move(); }} }}", ""),
    ("holder_maybe_null", f"void Job(ptr<Server> server, nptr<ServerEntity> place) {{ {FIND} if (cr->GetParent() == place) {{ cr->Move(); }} }}", "FindCritter"),
    ("holder_null", f"void Job(ptr<Server> server) {{ {FIND} if (cr->GetParent() == nullptr) {{ cr->Move(); }} }}", "FindCritter"),
    ("holder_known_by_id", "class Coin1 : public ServerEntity { public: ident_t GetContainerId() const { return {}; } };\nvoid Job(ptr<Server> server, ptr<Item> bag) { nptr<Coin1> coin {server->FindEntity(1).dyn_cast<Coin1>()}; if (coin && coin->GetContainerId() == bag->GetId()) { coin->SetValue(1); } }", "FindEntity"),
    ("map_elements", "FO_SCRIPT_API void Job(ptr<Critter> self) { for (auto&& [id, item] : self->GetSlots()) { item->Use(); } }", ""),
    ("map_elements_later", "FO_SCRIPT_API void Job(ptr<Critter> self) { for (auto&& [id, item] : self->GetSlots()) { Scripts(); if (!item->IsDestroyed()) { item->Use(); } } }", "Scripts at line"),
    # Handles that may stand for an entity of another class
    ("cast_to_entity", f"FO_SCRIPT_API void Job(ptr<Server> server) {{ {FIND_ANY} locks.Sync(any.dyn_cast<ServerEntity>()); any->SetValue(1); }}", "the Game lock"),
    ("cast_to_critter", f"void Job(ptr<Server> server) {{ {FIND_ANY} locks.Sync(any.dyn_cast<Critter>()); any->SetValue(1); }}", "the result of Server::FindEntity"),
    ("cast_succeeded", f"void Job(ptr<Server> server) {{ {FIND_ANY} nptr<Critter> cr {{any.dyn_cast<Critter>()}}; if (!cr) {{ return; }} locks.Sync(cr); any->SetValue(1); }}", ""),
    ("cast_failed", f"void Job(ptr<Server> server) {{ {FIND_ANY} nptr<Critter> cr {{any.dyn_cast<Critter>()}}; if (cr) {{ return; }} any->SetValue(1); }}", "the result of Server::FindEntity"),
    # Lambdas that call themselves
    ("calls_itself", "void Job(ptr<Server> server, ptr<Critter> cr) { function<void(ptr<Critter>, bool)> walk {}; walk = [&walk, server](ptr<Critter> any, bool more) { any->Move(); if (more) { nptr<Critter> next {server->FindCritter(1)}; if (next) { walk(next.take_not_null(), false); } } }; walk(cr, true); }", "the result of Server::FindCritter"),
    ("calls_itself_checked", "void Job(ptr<Server> server, ptr<Critter> cr) { function<void(ptr<Critter>, bool)> walk {}; walk = [&walk, server](ptr<Critter> any, bool more) { any->Move(); if (more) { nptr<Critter> next {server->FindCritter(1)}; if (next) { ValidateEntityAccess(next.get()); walk(next.take_not_null(), false); } } }; walk(cr, true); }", ""),
    ("walk_up", "FO_SCRIPT_API void Job(ptr<Item> self) { function<void(ptr<ServerEntity>)> walk {}; walk = [&walk](ptr<ServerEntity> any) { nptr<ServerEntity> up {any->GetParent()}; if (up) { ValidateEntityAccess(up.get()); up->SetValue(1); walk(up.take_not_null()); } }; walk(self.get()); }", ""),
    # Callbacks
    ("deferred", "FO_SCRIPT_API void Job(ptr<Map> self) { Post([self]() FO_DEFERRED { self->Update(); }); }", "captured by a callback that runs later"),
    ("deferred_locked", "FO_SCRIPT_API void Job(ptr<Map> self) { Post([self]() FO_DEFERRED { ScopedSyncContext locks {}; locks.Sync(self.get()); self->Update(); }); }", ""),
    ("whole_world", f"void Job(ptr<Server> server) {{ server->SyncWholeWorld(); {FIND} cr->Move(); }}", ""),
    # The engine
    ("engine_unlocked", "FO_SCRIPT_API int Job(ptr<Server> server) { return server->GetValue(); }", "without the Game lock"),
    ("engine_shared", "FO_SCRIPT_API int Job(ptr<Server> server) { server->LockForPropertyAccessShared(); return server->GetValue(); }", ""),
    ("engine_shared_write", "FO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccessShared(); server->SetValue(1); }", "is only shared here"),
    ("engine_shared_cache", "FO_SCRIPT_API int Job(ptr<Server> server) { server->LockForPropertyAccessShared(); return server->GetCached(); }", "is only shared here"),
    ("engine_exclusive", "FO_SCRIPT_API int Job(ptr<Server> server) { server->LockForPropertyAccess(); server->SetValue(1); return server->GetCached(); }", ""),
    ("engine_block_ended", "FO_SCRIPT_API int Job(ptr<Server> server) { { server->LockForPropertyAccess(); } return server->GetValue(); }", "without the Game lock"),
    ("engine_released", "FO_SCRIPT_API int Job(ptr<Server> server) { server->LockForPropertyAccess(); server->UnlockForPropertyAccess(); return server->GetValue(); }", "without the Game lock"),
    ("engine_field", "FO_SCRIPT_API int Job(ptr<Server> server) { return server->GetMark(); }", "without the Game lock"),
    ("engine_field_locked", "FO_SCRIPT_API int Job(ptr<Server> server) { server->LockForPropertyAccessShared(); return server->GetMark(); }", ""),
    ("engine_field_shared_write", "FO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccessShared(); server->SetMark(1); }", "is only shared here"),
    ("engine_field_without_mark", "FO_SCRIPT_API int Job(ptr<Server> server) { return server->GetPlain(); }", ""),
    ("engine_in_program", "extern ptr<Server> TheServer;\nint Job() { return TheServer->GetValue(); }", "no analyzed code calls it"),
    ("engine_in_program_locked", "extern ptr<Server> TheServer1;\nint Job() { TheServer1->LockForPropertyAccess(); return TheServer1->GetValue(); }", ""),
    ("engine_in_callee", "static int Read1(ptr<Server> server) { return server->GetValue(); }\nint Job(ptr<Server> server) { server->LockForPropertyAccess(); return Read1(server); }", ""),
    ("engine_in_callee_of_callee", "static int Read2(ptr<Server> server) { return server->_mark; }\nstatic int Read3(ptr<Server> server) { return Read2(server); }\nFO_SCRIPT_API int Job(ptr<Server> server) { return Read3(server); }", "which Read3 needs; take it with LockForPropertyAccess; the use is Server::_mark in Read2 at engine_in_callee_of_callee.cpp:2"),
    ("engine_later", "void Job(ptr<Server> server) { server->LockForPropertyAccess(); Post([server]() FO_DEFERRED { server->SetValue(1); }); }", "is not held by a callback that runs later"),
    ("engine_or_entity", "FO_SCRIPT_API void Job(ptr<Entity> self) { self->SetValue(1); }", "without the lock of self"),
    ("engine_or_entity_locked", "FO_SCRIPT_API void Job(ptr<Entity> self) { self->LockForPropertyAccess(); self->SetValue(1); }", ""),
    ("engine_or_entity_released", "FO_SCRIPT_API void Job(ptr<Entity> self) { self->LockForPropertyAccess(); self->UnlockForPropertyAccess(); self->SetValue(1); }", "without the lock of self"),
    ("engine_or_entity_checked", "FO_SCRIPT_API void Job(ptr<Entity> self) { { self->LockForPropertyAccess(); ValidateEntityAccess(self.get()); } self->SetValue(1); }", "without the lock of self"),
    # Whoever waits for entities below this lock may wait for a thread that waits for the lock, and scripts may wait like that, too
    ("engine_held_over_wait", "FO_SCRIPT_API void Job(ptr<Server> server, ptr<Critter> cr) { server->LockForPropertyAccess(); ScopedSyncContext locks {}; locks.Sync(cr.get()); }", "take the locks of entities first"),
    ("engine_locked_after_wait", "FO_SCRIPT_API void Job(ptr<Server> server, ptr<Critter> cr) { ScopedSyncContext locks {}; locks.Sync(cr.get()); server->LockForPropertyAccess(); }", ""),
    ("engine_held_over_wait_of_callee", "static void Take1(ptr<Critter> cr) { ScopedSyncContext locks {}; locks.Sync(cr.get()); }\nFO_SCRIPT_API void Job(ptr<Server> server, ptr<Critter> cr) { server->LockForPropertyAccessShared(); Take1(cr); }", "is held since line 3"),
    ("engine_or_entity_held_over_wait", "FO_SCRIPT_API void Job(ptr<Entity> self, ptr<Critter> cr) { self->LockForPropertyAccess(); ScopedSyncContext locks {}; locks.Sync(cr.get()); }", "the lock of self is used by Sync, but it is held since line 2"),
    ("engine_shared_over_scripts", "FO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccessShared(); Scripts(); }", "is shared since line 2, and scripts may wait"),
    ("engine_shared_before_scripts", "FO_SCRIPT_API void Job(ptr<Server> server) { { server->LockForPropertyAccessShared(); } Scripts(); }", ""),
    ("engine_shared_over_scripts_of_guard", "FO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccessShared(); scope_exit tell {[]() noexcept { Scripts(); }}; }", "is shared since line 2, and scripts may wait"),
    ("engine_shared_before_scripts_of_guard", "FO_SCRIPT_API void Job(ptr<Server> server) { scope_exit tell {[]() noexcept { Scripts(); }}; server->LockForPropertyAccessShared(); }", ""),
    # A check at run time says that the Game lock is held at this moment, but not that it is held exclusively
    ("engine_checked", "FO_SCRIPT_API int Job(ptr<Server> server) { server->ValidateAccess(); return server->GetValue(); }", ""),
    ("engine_checked_write", "FO_SCRIPT_API void Job(ptr<Server> server) { server->ValidateAccess(); server->SetValue(1); }", "is only shared here"),
    ("engine_checked_released", "FO_SCRIPT_API int Job(ptr<Server> server) { { server->LockForPropertyAccess(); server->ValidateAccess(); } return server->GetValue(); }", "without the Game lock"),
    # A function that gives back a lock without having taken it takes it away from its caller
    ("engine_checked_released_by_callee", "static void Free1(ptr<Server> server) { server->UnlockForPropertyAccess(); }\nFO_SCRIPT_API int Job(ptr<Server> server) { server->ValidateAccess(); Free1(server); return server->GetValue(); }", ("without the Game lock", NOT_TAKEN)),
    ("engine_released_by_callback", "static void Each1(ptr<Server> server, const function<void()>& step) { server->ValidateAccess(); step(); }\nFO_SCRIPT_API void Job(ptr<Server> server) { Each1(server, [&]() { server->UnlockForPropertyAccess(); }); }", ("may be held by the function that runs this callback", NOT_TAKEN)),
    ("engine_locked_by_callback", "static void Each2(ptr<Server> server, const function<void()>& step) { server->ValidateAccess(); step(); }\nFO_SCRIPT_API void Job(ptr<Server> server) { Each2(server, [&]() { server->LockForPropertyAccess(); server->UnlockForPropertyAccess(); }); }", ""),
    ("engine_or_entity_checked_read", "FO_SCRIPT_API int Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<Entity> any) { ValidateEntityAccess(any.get()); return any->GetValue(); }", ""),
    ("engine_or_entity_checked_write", "FO_SCRIPT_API void Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<Entity> any) { ValidateEntityAccess(any.get()); any->SetValue(1); }", "whose lock is only shared here"),
    ("engine_or_entity_locked_and_checked", "FO_SCRIPT_API void Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<Entity> any) { any->LockForPropertyAccess(); ValidateEntityAccess(any.get()); any->SetValue(1); }", ""),
    ("engine_or_entity_found", f"void Job(ptr<Server> server) {{ {FIND_ANY} any->LockForPropertyAccess(); ValidateEntityAccess(any.get()); any->SetValue(1); }}", ""),
    ("entity_with_lock_checked_write", "FO_SCRIPT_API void Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<ServerEntity> any) { ValidateEntityAccess(any.get()); any->SetValue(1); }", ""),
    ("entity_of_cast_checked_write", f"void Job(ptr<Server> server) {{ {FIND_ANY} nptr<Critter> cr {{any.dyn_cast<Critter>()}}; if (!cr) {{ return; }} ValidateEntityAccess(cr.get()); cr->SetValue(1); }}", ""),
    # Retaining keeps the lock of an entity and does nothing for the engine
    ("engine_or_entity_retained", "FO_SCRIPT_API void Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<Entity> any) { ValidateEntityAccess(any.get()); any->RetainAccess(); any->SetValue(1); }", "whose lock is only shared here"),
    ("engine_or_entity_locked_and_retained", "FO_SCRIPT_API void Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<Entity> any) { any->LockForPropertyAccess(); ValidateEntityAccess(any.get()); any->RetainAccess(); any->SetValue(1); }", ""),
    ("entity_retained", "FO_SCRIPT_API void Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<ServerEntity> any) { ValidateEntityAccess(any.get()); any->RetainAccess(); any->SetValue(1); }", ""),
    ("engine_or_entity_retained_after_scripts", "FO_SCRIPT_API int Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<Entity> any) { ValidateEntityAccess(any.get()); any->RetainAccess(); Scripts(); return any->IsDestroyed() ? 0 : any->GetValue(); }", "without the Game lock"),
    ("entity_retained_after_scripts", "FO_SCRIPT_API int Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<ServerEntity> any) { ValidateEntityAccess(any.get()); any->RetainAccess(); Scripts(); return any->IsDestroyed() ? 0 : any->GetValue(); }", ""),
    # A value that a callee has checked is no better than one that was checked here
    ("engine_or_entity_checked_in_callee", "static ptr<Entity> Checked1(ptr<Entity> any) { ValidateEntityAccess(any.get()); return any; }\nFO_SCRIPT_API void Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<Entity> any) { ptr<Entity> same {Checked1(any)}; same->SetValue(1); }", "whose lock is only shared here"),
    ("engine_or_entity_locked_and_checked_in_callee", "static void Verify1(ptr<Entity> any) { ValidateEntityAccess(any.get()); }\nFO_SCRIPT_API void Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<Entity> any) { any->LockForPropertyAccess(); Verify1(any); any->SetValue(1); }", ""),
    ("engine_or_entity_checked_in_callee_and_locked", "static void Verify2(ptr<Entity> any) { ValidateEntityAccess(any.get()); }\nFO_SCRIPT_API void Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<Entity> any) { Verify2(any); any->LockForPropertyAccess(); any->SetValue(1); }", ""),
    ("engine_or_entity_only_checked_in_callee", "static void Verify3(ptr<Entity> any) { ValidateEntityAccess(any.get()); }\nFO_SCRIPT_API void Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<Entity> any) { Verify3(any); any->SetValue(1); }", "whose lock is only shared here"),
    ("engine_or_entity_checked_in_callee_and_released", "static void Verify4(ptr<Entity> any) { ValidateEntityAccess(any.get()); }\nFO_SCRIPT_API void Job(ptr<Entity> self) { { self->LockForPropertyAccess(); Verify4(self); } self->SetValue(1); }", "without the lock of self"),
    ("engine_or_entity_read_after_callee", "static ptr<Entity> Checked2(ptr<Entity> any) { ValidateEntityAccess(any.get()); return any; }\nFO_SCRIPT_API int Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<Entity> any) { ptr<Entity> same {Checked2(any)}; return same->GetValue(); }", ""),
    # What the engine holds is under its lock, which such an entity itself cannot take
    ("engine_part", "FO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccess(); if (nptr<Entity> inner {server->GetInner()}) { inner->SetValue(1); } }", ""),
    ("engine_part_late", "FO_SCRIPT_API void Job(ptr<Server> server) { nptr<Entity> inner {}; { server->LockForPropertyAccess(); inner = server->GetInner(); } if (inner) { inner->SetValue(1); } }", "without the Game lock"),
    ("engine_part_locks_itself", "FO_SCRIPT_API void Job(ptr<Server> server) { nptr<Entity> inner {}; { server->LockForPropertyAccess(); inner = server->GetInner(); } if (inner) { inner->LockForPropertyAccess(); inner->SetValue(1); } }", "without the Game lock"),
    ("engine_part_checked", "FO_SCRIPT_API void Job(ptr<Server> server) { nptr<Entity> inner {}; { server->LockForPropertyAccess(); inner = server->GetInner(); } if (inner) { ValidateEntityAccess(inner.get()); inner->SetValue(1); } }", ""),
    ("engine_part_checked_early", "FO_SCRIPT_API void Job(ptr<Server> server) { nptr<Entity> inner {}; { server->LockForPropertyAccess(); inner = server->GetInner(); ValidateEntityAccess(inner.get()); } if (inner) { inner->SetValue(1); } }", "without the Game lock"),
    ("engine_or_entity_part_checked_early", "FO_SCRIPT_API void Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<Entity> any) { nptr<Entity> inner {}; { any->LockForPropertyAccess(); ValidateEntityAccess(any.get()); inner = any->GetInner(); ValidateEntityAccess(inner.get()); } if (inner) { inner->SetValue(1); } }", "without the Game lock"),
    ("engine_part_in_callee", "static void Fill1(ptr<Entity> holder) { holder->LockForPropertyAccess(); if (nptr<Entity> inner {holder->GetInner()}) { inner->SetValue(1); } }\nFO_SCRIPT_API void Job(ptr<Server> server) { Fill1(server.get()); }", ""),
    ("engine_part_in_callee_unlocked", "static void Fill2(ptr<Entity> holder) { if (nptr<Entity> inner {holder->GetInner()}) { inner->SetValue(1); } }\nFO_SCRIPT_API void Job(ptr<Server> server) { Fill2(server.get()); }", "without the Game lock"),
    ("engine_part_in_callee_nested", "static void Fill3(ptr<Entity> holder) { holder->LockForPropertyAccess(); holder->SetValue(1); }\nFO_SCRIPT_API void Job(ptr<Server> server) { nptr<Entity> inner {}; { server->LockForPropertyAccess(); inner = server->GetInner(); } if (inner) { Fill3(inner.take_not_null()); } }", "without the Game lock"),
    ("engine_part_of_checked", "FO_SCRIPT_API void Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<Entity> any) { ValidateEntityAccess(any.get()); if (nptr<Entity> inner {any->GetInner()}) { inner->SetValue(1); } }", "whose lock is only shared here"),
    ("engine_part_of_checked_read", "FO_SCRIPT_API void Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<Entity> any) { ValidateEntityAccess(any.get()); if (nptr<Entity> inner {any->GetInner()}) { inner->GetValue(); } }", ""),
    ("part_of_entity_checked", "FO_SCRIPT_API void Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<ServerEntity> any) { ValidateEntityAccess(any.get()); if (nptr<Entity> inner {any->GetInner()}) { inner->SetValue(1); } }", ""),
    # Whoever calls a stored callback covers its arguments, the engine only for reading
    ("later_argument_read", "inline function<void(ptr<Entity>)> Later1 {};\nvoid Job() { Later1 = [](ptr<Entity> any) FO_DEFERRED { any->GetValue(); }; }", ""),
    ("later_argument_write", "inline function<void(ptr<Entity>)> Later2 {};\nvoid Job() { Later2 = [](ptr<Entity> any) FO_DEFERRED { any->SetValue(1); }; }", "whose lock is only shared here"),
    ("later_argument_of_class", "inline function<void(ptr<Entity>)> Later3 {};\nvoid Job() { Later3 = [](ptr<Entity> any) FO_DEFERRED { nptr<Critter> cr {any.dyn_cast<Critter>()}; if (cr) { cr->SetValue(1); } }; }", ""),
    ("later_argument_of_class_in_callee", "inline function<void(ptr<Entity>)> Later4 {};\nstatic void React1(ptr<Entity> any) { nptr<Critter> cr {any.dyn_cast<Critter>()}; if (cr) { cr->SetValue(1); } }\nvoid Job() { Later4 = [](ptr<Entity> any) FO_DEFERRED { React1(any); }; }", ""),
    ("later_argument_in_callee", "inline function<void(ptr<Entity>)> Later5 {};\nstatic void React2(ptr<Entity> any) { any->SetValue(1); }\nvoid Job() { Later5 = [](ptr<Entity> any) FO_DEFERRED { React2(any); }; }", "whose lock is only shared here"),
    ("engine_event", "FO_SCRIPT_API void Job(ptr<Server> server, FO_LTA_REQUIRES_COVER ptr<Critter> cr) { ValidateEntityAccess(cr.get()); server->OnCritter.Fire(cr); }", ""),
    ("engine_event_argument", f"void Job(ptr<Server> server) {{ {FIND} server->OnCritter.Fire(cr.take_not_null()); }}", "FindCritter"),
    # What scripts are given
    ("script_argument", f"void Job(ptr<Server> server) {{ {FIND} TellScripts(cr); }}", "FindCritter"),
    ("script_argument_locked", f"void Job(ptr<Server> server) {{ {FIND} ScopedSyncContext locks {{}}; locks.Sync(cr.get()); TellScripts(cr); }}", ""),
    ("script_argument_new", "void Job() { ptr<Critter> cr {make_refcounted<Critter>()}; TellScripts(cr.get()); }", "is not locked yet"),
    ("script_argument_new_locked", "void Job() { ptr<Critter> cr {make_refcounted<Critter>()}; EnsureFreshEntitySynced(cr.get()); TellScripts(cr.get()); }", ""),
    ("script_completion", f"void Job(ptr<Server> server, ScriptFunc<ptr<Critter>> func) {{ {FIND} func.CallWithCompletion([](bool ok) {{ }}, cr.take_not_null()); }}", "FindCritter"),
    ("script_completion_locked", f"void Job(ptr<Server> server, ScriptFunc<ptr<Critter>> func) {{ {FIND} ScopedSyncContext locks {{}}; locks.Sync(cr.get()); func.CallWithCompletion([](bool ok) {{ }}, cr.take_not_null()); }}", ""),
    # Arguments are evaluated before the callee starts
    ("argument_runs_scripts", "static int Count1() { Scripts(); return 1; }\nFO_SCRIPT_API void Job(ptr<Critter> self) { self->SetValue(Count1()); }", "after scripts ran"),
    ("argument_runs_scripts_held", "static int Count2() { Scripts(); return 1; }\nFO_SCRIPT_API void Job(ptr<Critter> self) { EnsureEntitySynced(self.get()); self->SetValue(Count2()); }", ""),
    ("argument_beside_scripts", "static int Count3() { Scripts(); return 1; }\nstatic void Set3(nptr<Item> item, int value) { if (item) { EnsureEntitySynced(item.get()); item->SetValue(value); } }\nFO_SCRIPT_API void Job(ptr<Critter> self) { EnsureEntitySynced(self.get()); Set3(self->GetItem(), Count3()); }", "keep it in a variable"),
    ("argument_chosen_beside_scripts", "static int Count4() { Scripts(); return 1; }\nstatic void Set4(nptr<Item> item, int value) { if (item) { item->SetValue(value); } }\nFO_SCRIPT_API void Job(ptr<Critter> self) { nptr<Item> item {self->GetItem()}; EnsureEntitySynced(item.get()); Set4(!item || item->IsDestroyed() ? nullptr : item, Count4()); }", "Set4, but it is computed beside a value that runs scripts"),
    ("argument_chosen_after_scripts", "static int Count5() { Scripts(); return 1; }\nstatic void Set5(nptr<Item> item, int value) { if (item) { item->SetValue(value); } }\nFO_SCRIPT_API void Job(ptr<Critter> self) { nptr<Item> item {self->GetItem()}; EnsureEntitySynced(item.get()); int count {Count5()}; Set5(!item || item->IsDestroyed() ? nullptr : item, count); }", ""),
    # Whatever the order in the code is, the argument that runs scripts may be computed first
    ("argument_read_beside_scripts", "static int Count6() { Scripts(); return 1; }\nstatic void Set6(int left, int right) { }\nFO_SCRIPT_API void Job(ptr<Critter> self) { Set6(self->GetValue(), Count6()); }", "after scripts ran"),
    ("argument_read_before_scripts", "static int Count7() { Scripts(); return 1; }\nstatic void Set7(int left, int right) { }\nFO_SCRIPT_API void Job(ptr<Critter> self) { int left {self->GetValue()}; Set7(left, Count7()); }", ""),
    # Templates are read as each call instantiates them
    ("generic_lambda", f"void Job(ptr<Server> server) {{ {FIND} auto step {{[](auto any) {{ any->Move(); }}}}; step(cr.take_not_null()); }}", "FindCritter"),
    ("generic_lambda_locked", f"void Job(ptr<Server> server) {{ {FIND} ScopedSyncContext locks {{}}; locks.Sync(cr.get()); auto step {{[](auto any) {{ any->Move(); }}}}; step(cr.take_not_null()); }}", ""),
    ("generic_lambda_nested", f"void Job(ptr<Server> server) {{ {FIND} auto step {{[](auto any) {{ auto twice {{[&](auto times) {{ any->SetValue(times); }}}}; twice(2); }}}}; step(cr.take_not_null()); }}", "FindCritter"),
    ("generic_lambda_scripts", "FO_SCRIPT_API void Job(ptr<Critter> self) { auto tell {[](auto any) { TellScripts(any.get()); }}; tell(self); if (self->IsDestroyed()) { return; } self->Move(); }", "after scripts ran"),
    ("generic_lambda_types", f"void Job(ptr<Server> server, ptr<Item> item) {{ {FIND} auto step {{[](auto any) {{ any->SetValue(1); }}}}; step(item); step(cr.take_not_null()); }}", "FindCritter"),
    ("function_template", f"template<typename T> static void StepAny1(ptr<T> any) {{ any->Move(); }}\nvoid Job(ptr<Server> server) {{ {FIND} StepAny1(cr.take_not_null()); }}", "is used by StepAny1"),
    ("function_template_locked", f"template<typename T> static void StepAny2(ptr<T> any) {{ any->Move(); }}\nvoid Job(ptr<Server> server) {{ {FIND} ScopedSyncContext locks {{}}; locks.Sync(cr.get()); StepAny2(cr.take_not_null()); }}", ""),
    ("function_template_pack", f"template<typename... T> static void StepAll1(ptr<T>... any) {{ (any->Move(), ...); }}\nvoid Job(ptr<Server> server, ptr<Critter> other) {{ {FIND} StepAll1(other, cr.take_not_null()); }}", "is used by StepAll1"),
    ("function_template_pack_locked", "template<typename... T> static void StepAll2(ptr<T>... any) { (any->Move(), ...); }\nvoid Job(ptr<Critter> cr, ptr<Critter> other) { StepAll2(other, cr); }", ""),
    ("function_template_list", "template<typename T> static void UseAll1(const T& list) { for (auto any : list) { any->SetValue(1); } }\nFO_SCRIPT_API void Job(ptr<Critter> self) { UseAll1(self->GetItems()); }", ""),
    ("function_template_script", f"template<typename T> static void CallInit1(ScriptFunc<ptr<T>, bool> func, ptr<T> any, bool first) {{ func.CallWithCompletion([](bool ok) {{ }}, any, first); }}\nvoid Job(ptr<Server> server, ScriptFunc<ptr<Critter>, bool> func) {{ {FIND} CallInit1(func, cr.take_not_null(), true); }}", "is used by CallInit1"),
    ("function_template_script_locked", f"template<typename T> static void CallInit2(ScriptFunc<ptr<T>, bool> func, ptr<T> any, bool first) {{ func.CallWithCompletion([](bool ok) {{ }}, any, first); }}\nvoid Job(ptr<Server> server, ScriptFunc<ptr<Critter>, bool> func) {{ {FIND} ScopedSyncContext locks {{}}; locks.Sync(cr.get()); CallInit2(func, cr.take_not_null(), true); }}", ""),
    ("unused_template", "template<typename T> static void StepAny3(ptr<T> any) { any->Move(); }", ""),
    ("created_in_template", "template<bool Fast> class Wheel1 { public: void Move() { } };\ntemplate<bool Fast> class Cart1 { public: void Go() { auto wheel {make_refcounted<Wheel1<Fast>>()}; wheel->Move(); } };\nusing Handler1 = void (Cart1<true>::*)();\nvoid Job() { Handler1 go {&Cart1<true>::Go}; }", ""),
    ("generic_element", "FO_SCRIPT_API bool Job(ptr<Critter> self) { return any_of(self->GetItems(), [](auto item) { return item->GetValue() > 0; }); }", "whose GetValue this is"),
    ("generic_element_named", "FO_SCRIPT_API bool Job(ptr<Critter> self) { return any_of(self->GetItems(), [](ptr<Item> item) { return item->GetValue() > 0; }); }", ""),
    ("generic_element_constant", "FO_SCRIPT_API bool Job(ptr<Critter> self) { return any_of(self->GetItems(), [](auto item) { return item->GetId() > 0; }); }", ""),
    # Callees that need every entity locked
    ("world_callee", "class Dump { public: FO_LTA_WORLD_LOCKED void Save(ptr<Critter> cr) { cr->Move(); } };\nvoid Job(ptr<Server> server, Dump dump, ptr<Critter> cr) { dump.Save(cr); }", "is not locked as a whole here"),
    ("world_callee_locked", "class DumpAll { public: FO_LTA_WORLD_LOCKED void Save(ptr<Critter> cr) { cr->Move(); } };\nvoid Job(ptr<Server> server, DumpAll dump, ptr<Critter> cr) { server->SyncWholeWorld(); dump.Save(cr); }", ""),
    # Checks that say what is proved anyway
    ("needed_check_in_loop", "FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Item> item) { ValidateEntityAccess(item.get()); for (int i = 0; i < 3; i++) { if (item->IsDestroyed()) { return; } ValidateEntityAccess(item.get()); item->Use(); Scripts(); } }", ""),
    ("redundant_check", f"void Job(ptr<Server> server) {{ {FIND} ScopedSyncContext locks {{}}; locks.Sync(cr.get()); if (cr->IsDestroyed()) {{ return; }} ValidateEntityAccess(cr.get()); cr->Move(); }}", "remove the check"),
    ("check_whether_it_lives", f"void Job(ptr<Server> server) {{ {FIND} ScopedSyncContext locks {{}}; locks.Sync(cr.get()); ValidateEntityAccess(cr.get()); cr->Move(); }}", ""),
]
LOCK_CASES = [(name, given_back(code), expected) for name, code, expected in LOCK_CASES]

# A library function goes on after its callback has failed, so what the callback leaves halfway is left to the caller
LOCK_CASES += [
    ("callback_fails_without_lock", "static void May4() { }\nvoid Job(ptr<Server> server) { @FIND ScopedSyncContext locks {}; locks.Sync(cr.get()); safe_call([&]() { locks.GetContext().Release(); May4(); locks.Sync(cr.get()); }); cr->Move(); }", "cr is used by Critter::Move"),
    ("callback_takes_lock_back", "void Job(ptr<Server> server) { @FIND ScopedSyncContext locks {}; locks.Sync(cr.get()); invoke([&]() { locks.GetContext().Release(); locks.Sync(cr.get()); }); cr->Move(); }", ""),
    ("callback_keeps_lock", "void Job(ptr<Server> server) { @FIND ScopedSyncContext locks {}; locks.Sync(cr.get()); safe_call([&]() { cr->Move(); }); cr->Move(); }", ""),
    ("callback_waits_in_scope_of_its_own", "void Job(ptr<Server> server, ptr<Critter> other) { @FIND ScopedSyncContext locks {}; locks.Sync(cr.get()); if (cr->IsDestroyed()) { return; } safe_call([&]() { ScopedSyncContext inner {}; inner.Sync(other.get()); }); if (cr->IsDestroyed()) { return; } cr->Move(); }", ""),
    ("block_waits_in_scope_of_its_own", "void Job(ptr<Server> server, ptr<Critter> other) { @FIND ScopedSyncContext locks {}; locks.Sync(cr.get()); if (cr->IsDestroyed()) { return; } try { ScopedSyncContext inner {}; inner.Sync(other.get()); } catch (...) { } if (cr->IsDestroyed()) { return; } cr->Move(); }", ""),
    ("callback_waits_and_cover_was_borrowed", "FO_SCRIPT_API void Job(ptr<Critter> self, ptr<Critter> other) { safe_call([&]() { ScopedSyncContext inner {}; inner.Sync(other.get()); }); if (self->IsDestroyed()) { return; } self->Move(); }", "Critter::Move uses self after scripts ran"),
    ("callback_waits_in_scope_around", "void Job(ptr<Server> server, ptr<Critter> other) { @FIND ScopedSyncContext locks {}; locks.Sync(cr.get()); if (cr->IsDestroyed()) { return; } safe_call([&]() { ScopedSyncContext inner {}; locks.GetContext().SyncEntity(cr.get()); }); if (cr->IsDestroyed()) { return; } cr->Move(); }", "cr is used by Critter::Move"),
    ("callback_waits_in_both_scopes", "void Job(ptr<Server> server, ptr<Critter> other) { @FIND ScopedSyncContext locks {}; locks.Sync(cr.get()); if (cr->IsDestroyed()) { return; } safe_call([&]() { ScopedSyncContext inner {}; inner.Sync(other.get()); locks.Sync(cr.get()); }); if (cr->IsDestroyed()) { return; } cr->Move(); }", "cr is used by Critter::Move"),
    ("callee_waits_in_scope_of_its_own", "static void Eject1(ptr<Critter> other) { safe_call([&]() { ScopedSyncContext inner {}; inner.Sync(other.get()); }); }\nvoid Job(ptr<Server> server, ptr<Critter> other) { @FIND ScopedSyncContext locks {}; locks.Sync(cr.get()); if (cr->IsDestroyed()) { return; } Eject1(other); if (cr->IsDestroyed()) { return; } cr->Move(); }", ""),
    ("callee_waits_in_scope_of_caller", "static void Eject2(SyncContext& locks, ptr<Critter> other) { safe_call([&]() { locks.SyncEntity(other.get()); }); }\nvoid Job(ptr<Server> server, ptr<Critter> other) { @FIND ScopedSyncContext locks {}; locks.Sync(cr.get()); if (cr->IsDestroyed()) { return; } Eject2(locks.GetContext(), other); if (cr->IsDestroyed()) { return; } cr->Move(); }", "cr is used by Critter::Move"),
    ("answer_is_swallowed", "FO_SCRIPT_API void Job(ptr<Critter> self) { Scripts(); safe_call([&]() { ValidateEntityAccess(self.get()); }); self->Move(); }", "Critter::Move uses self after scripts ran"),
    ("answer_is_used_inside", "FO_SCRIPT_API void Job(ptr<Critter> self) { Scripts(); safe_call([&]() { ValidateEntityAccess(self.get()); self->Move(); }); }", ""),
    ("answer_goes_on", "FO_SCRIPT_API void Job(ptr<Critter> self) { Scripts(); invoke([&]() { ValidateEntityAccess(self.get()); }); self->Move(); }", ""),
]
LOCK_CASES = [(name, body.replace("@FIND", FIND), expected) for name, body, expected in LOCK_CASES]

# These are about giving the lock of the engine back on every way out, so they are read as they stand
# Whoever pairs the wrong halves hears of both
LOCK_CASES += [
    ("engine_kept", "FO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccess(); }", "is still held on some way out of the block; call UnlockForPropertyAccess in"),
    ("engine_given_back", "FO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccess(); server->UnlockForPropertyAccess(); }", ""),
    ("engine_given_back_as_shared", "FO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccess(); server->UnlockForPropertyAccessShared(); }", ("call UnlockForPropertyAccess in", NOT_TAKEN)),
    ("engine_shared_given_back_as_exclusive", "FO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccessShared(); scope_exit give_back {[&]() noexcept { server->UnlockForPropertyAccess(); }}; }", ("call UnlockForPropertyAccessShared in", NOT_TAKEN)),
    ("engine_kept_by_return", "FO_SCRIPT_API void Job(ptr<Server> server, bool late) { server->LockForPropertyAccess(); if (late) { return; } server->UnlockForPropertyAccess(); }", "is still held on some way out"),
    ("engine_given_back_before_return", "FO_SCRIPT_API void Job(ptr<Server> server, bool late) { server->LockForPropertyAccess(); if (late) { server->UnlockForPropertyAccess(); return; } server->UnlockForPropertyAccess(); }", ""),
    ("engine_taken_twice", "FO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccess(); server->LockForPropertyAccess(); server->UnlockForPropertyAccess(); }", "is still held on some way out"),
    ("engine_kept_when_second_lock_fails", "FO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccess(); server->LockForPropertyAccess(); server->UnlockForPropertyAccess(); server->UnlockForPropertyAccess(); }", "is still held on some way out"),
    ("engine_taken_and_given_back_twice", "FO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccess(); scope_exit first {[&]() noexcept { server->UnlockForPropertyAccess(); }}; server->LockForPropertyAccess(); scope_exit second {[&]() noexcept { server->UnlockForPropertyAccess(); }}; }", ""),
    ("engine_not_taken", "FO_SCRIPT_API void Job(ptr<Server> server) { server->UnlockForPropertyAccess(); }", NOT_TAKEN),
    ("engine_given_back_twice", "FO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccess(); scope_exit give_back {[&]() noexcept { server->UnlockForPropertyAccess(); }}; server->_mark++; server->UnlockForPropertyAccess(); }", NOT_TAKEN),
    ("engine_given_back_twice_on_one_way", "FO_SCRIPT_API void Job(ptr<Server> server, bool late) { server->LockForPropertyAccess(); if (late) { server->UnlockForPropertyAccess(); } server->UnlockForPropertyAccess(); }", NOT_TAKEN),
    ("engine_taken_by_every_pass", "FO_SCRIPT_API void Job(ptr<Server> server) { for (int i = 0; i < 3; i++) { server->LockForPropertyAccess(); } }", "is still held on some way out"),
    ("engine_given_back_by_every_pass", "FO_SCRIPT_API void Job(ptr<Server> server) { for (int i = 0; i < 3; i++) { server->LockForPropertyAccess(); server->UnlockForPropertyAccess(); } }", ""),
    ("engine_without_name", "FO_SCRIPT_API void Job(ptr<Critter> self) { self->GetInner()->LockForPropertyAccess(); }", "has no name here, so that nothing tells whose lock is given back"),
    ("engine_kept_when_callback_fails", "static void May2() { }\nFO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccess(); safe_call([&]() { May2(); server->UnlockForPropertyAccess(); }); }", "is still held on some way out"),
    ("engine_given_back_after_callback", "static void May3() { }\nFO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccess(); scope_exit give_back {[&]() noexcept { server->UnlockForPropertyAccess(); }}; safe_call([&]() { May3(); server->_mark++; }); }", ""),
    ("engine_kept_by_continue", "FO_SCRIPT_API void Job(ptr<Server> server) { for (int i = 0; i < 3; i++) { server->LockForPropertyAccess(); if (i == 1) { continue; } server->UnlockForPropertyAccess(); } }", "is still held on some way out"),
    ("engine_kept_by_one_branch", "FO_SCRIPT_API void Job(ptr<Server> server, bool late) { if (late) { server->LockForPropertyAccess(); } if (late) { server->UnlockForPropertyAccess(); } }", ("is still held on some way out", NOT_TAKEN)),
    ("engine_kept_by_exception", "static void May1() { }\nFO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccess(); May1(); server->UnlockForPropertyAccess(); }", "is still held on some way out"),
    ("engine_given_back_without_exception", "static void Never1() noexcept { }\nFO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccess(); Never1(); server->UnlockForPropertyAccess(); }", ""),
    ("engine_given_back_by_lambda", "FO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccess(); auto finish {[&]() { server->UnlockForPropertyAccess(); }}; finish(); }", ""),
    ("engine_kept_by_failed_lambda", "static void May4() { }\nFO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccess(); auto finish {[&]() { May4(); server->UnlockForPropertyAccess(); }}; finish(); }", "is still held on some way out"),
    ("engine_kept_by_throw", "FO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccess(); server->_mark++; throw 1; }", "is still held on some way out"),
    ("engine_kept_by_failed_object", "class Tell1 { public: Tell1(); int count {}; };\nFO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccess(); Tell1 tell {}; scope_exit give_back {[&]() noexcept { server->UnlockForPropertyAccess(); }}; }", "is still held on some way out"),
    ("engine_given_back_after_safe_object", "class Tell2 { public: Tell2() noexcept; int count {}; };\nFO_SCRIPT_API void Job(ptr<Server> server) { server->LockForPropertyAccess(); Tell2 tell {}; scope_exit give_back {[&]() noexcept { server->UnlockForPropertyAccess(); }}; }", ""),
    ("engine_kept_by_callee", "static void Take2(ptr<Server> server) { server->LockForPropertyAccess(); }\nFO_SCRIPT_API void Job(ptr<Server> server) { Take2(server); server->UnlockForPropertyAccess(); }", ("is still held on some way out", NOT_TAKEN)),
    ("engine_kept_of_member", "struct Box1 { ptr<Server> server; };\nvoid Job(Box1 box) { box.server->LockForPropertyAccess(); }", "the lock of the engine is used by LockForPropertyAccess, but it is still held"),
    ("engine_given_back_of_member", "struct Box2 { ptr<Server> server; };\nvoid Job(Box2 box) { box.server->LockForPropertyAccess(); box.server->UnlockForPropertyAccess(); }", ""),
    ("engine_or_entity_kept", "FO_SCRIPT_API void Job(ptr<Entity> self, ptr<Entity> other) { self->LockForPropertyAccess(); other->UnlockForPropertyAccess(); }", ("the lock of self is used by LockForPropertyAccess, but it is still held", NOT_TAKEN)),
    ("engine_or_entity_given_back", "FO_SCRIPT_API void Job(ptr<Entity> self) { ptr<Entity> same {self}; same->LockForPropertyAccess(); self->UnlockForPropertyAccess(); }", ""),
    # A class that knows no shared lock takes the exclusive one in its place
    ("engine_lock_forwarded", "class Room1 : public Entity { public: void LockForPropertyAccessShared() { LockForPropertyAccess(); } void UnlockForPropertyAccessShared() { UnlockForPropertyAccess(); } };", ""),
    ("engine_lock_forwarded_by_other_name", "class Room2 : public Entity { public: void Enter() { LockForPropertyAccess(); } void Leave() { UnlockForPropertyAccess(); } };", ("is still held on some way out", NOT_TAKEN)),
]

# Other threads get a turn while a thread waits for locks, so what it does not hold meanwhile may be destroyed by them
WAIT_CASES = [
    ("wait_unlocked", "void Job(ptr<Critter> cr, nptr<Critter> other) { ScopedSyncContext locks {}; locks.Sync(cr.get()); locks.Sync(other); locks.Sync(cr.get()); cr->Move(); }", "Sync"),
    ("wait_checked", "void Job(ptr<Critter> cr, nptr<Critter> other) { ScopedSyncContext locks {}; locks.Sync(cr.get()); locks.Sync(other); locks.Sync(cr.get()); if (cr->IsDestroyed()) { return; } cr->Move(); }", ""),
    ("wait_registry", f"void Job(ptr<Server> server) {{ {FIND} ScopedSyncContext locks {{}}; locks.Sync(cr.get()); cr->Move(); }}", "Sync"),
    ("wait_registry_checked", f"void Job(ptr<Server> server) {{ {FIND} ScopedSyncContext locks {{}}; locks.Sync(cr.get()); if (cr->IsDestroyed()) {{ return; }} cr->Move(); }}", ""),
    ("wait_no_data", f"void Job(ptr<Server> server) {{ {FIND} ScopedSyncContext locks {{}}; locks.Sync(cr.get()); cr->GetId(); }}", ""),
    # A wait in a nested scope gives the locks of the scopes around it away, too, and takes them back at its end
    ("wait_held_outside", "FO_SCRIPT_API void Job(ptr<Critter> self, nptr<Critter> other) { { ScopedSyncContext locks {}; locks.Sync(other); } self->Move(); }", "Sync at line"),
    ("wait_held_outside_checked", "FO_SCRIPT_API void Job(ptr<Critter> self, nptr<Critter> other) { { ScopedSyncContext locks {}; locks.Sync(other); } if (!self->IsDestroyed()) { self->Move(); } }", ""),
    ("wait_in_callee", "static void Lock1(nptr<Critter> other) { ScopedSyncContext locks {}; locks.Sync(other); }\nFO_SCRIPT_API void Job(ptr<Critter> self, nptr<Critter> other) { Lock1(other); self->Move(); }", "Lock1 at line"),
    ("wait_in_callee_of_callee", "static void Lock2(nptr<Critter> other) { ScopedSyncContext locks {}; locks.Sync(other); }\nstatic void Outer2(nptr<Critter> other) { Lock2(other); }\nFO_SCRIPT_API void Job(ptr<Critter> self, nptr<Critter> other) { Outer2(other); self->Move(); }", "Outer2 at line"),
    ("release_held_outside", "FO_SCRIPT_API void Job(ptr<Critter> self) { { ScopedSyncContext locks {}; locks.GetContext().Release(); } self->Move(); }", ""),
    ("wait_yielded", f"void Job(ptr<Server> server) {{ {FIND} ScopedSyncContext locks {{}}; locks.Sync(cr.get()); if (cr->IsDestroyed()) {{ return; }} locks.GetContext().YieldLocks(); cr->Move(); }}", "YieldLocks"),
    ("wait_new", "void Job(nptr<Critter> other) { ptr<Critter> cr {make_refcounted<Critter>()}; ScopedSyncContext locks {}; locks.Sync(other); cr->Move(); }", ""),
    # Either side of a conditional expression is judged after its own answer
    ("choice_returned", CHOOSE.format("return item->IsDestroyed() ? nullptr : item;"), ""),
    ("choice_returned_destroyed", CHOOSE.format("return item->IsDestroyed() ? item : nullptr;"), "is used by return to the caller without a check"),
    ("choice_returned_before_scripts", CHOOSE.format("scope_exit tell {[]() noexcept { Scripts(); }}; return item->IsDestroyed() ? nullptr : item;"), "is used by return to the caller without a check"),
    ("choice_of_answer", CHOOSE.format("bool alive {!item->IsDestroyed()}; return alive ? item : nullptr;"), ""),
    ("choice_of_answer_before_scripts", CHOOSE.format("bool alive {!item->IsDestroyed()}; Scripts(); return alive ? item : nullptr;"), "is used by return to the caller without a check"),
    ("choice_in_variable", CHOOSE.format("nptr<Item> chosen {item->IsDestroyed() ? nullptr : item}; return chosen;"), ""),
    ("choice_in_variable_destroyed", CHOOSE.format("nptr<Item> chosen {item->IsDestroyed() ? item : nullptr}; return chosen;"), "chosen may be destroyed meanwhile"),
    ("choice_in_variable_before_scripts", CHOOSE.format("nptr<Item> chosen {item->IsDestroyed() ? nullptr : item}; Scripts(); return chosen;"), "chosen may be destroyed meanwhile"),
    ("choice_assigned", CHOOSE.format("nptr<Item> chosen {}; chosen = item->IsDestroyed() ? nullptr : item; return chosen;"), ""),
    ("choice_assigned_destroyed", CHOOSE.format("nptr<Item> chosen {}; chosen = item->IsDestroyed() ? item : nullptr; return chosen;"), "chosen may be destroyed meanwhile"),
    ("choice_as_argument", "static void Take3(nptr<Item> item) { if (item) { item->SetValue(1); } }\n" + CHOOSE.format("Take3(item->IsDestroyed() ? nullptr : item); return nullptr;"), ""),
    ("choice_as_argument_destroyed", "static void Take4(nptr<Item> item) { if (item) { item->SetValue(1); } }\n" + CHOOSE.format("Take4(item->IsDestroyed() ? item : nullptr); return nullptr;"), "is used by argument 1 of Take4 without a check"),
    ("choice_of_two", CHOOSE.format("return !item->IsDestroyed() ? item : !other->IsDestroyed() ? other : nullptr;"), ""),
    ("choice_of_two_second_unasked", CHOOSE.format("return !item->IsDestroyed() ? item : other;"), "is used by return to the caller without a check"),
    ("choice_by_either_answer", CHOOSE.format("return item->IsDestroyed() || other->IsDestroyed() ? nullptr : item;"), ""),
    ("choice_by_both_answers", CHOOSE.format("return item->IsDestroyed() && other->IsDestroyed() ? nullptr : item;"), "is used by return to the caller without a check"),
    # Braces are read from left to right
    ("choice_in_braces_before_scripts", "static int Count1() { Scripts(); return 1; }\nstruct Pair1 { nptr<Item> item; int count; };\nFO_SCRIPT_API nptr<Item> Job(ptr<Critter> self) { auto item {self->GetItem()}; Pair1 both {!item || item->IsDestroyed() ? nullptr : item, Count1()}; return both.item; }", "both.item may be destroyed meanwhile (Count1 -> Scripts at line 4)"),
    ("choice_in_braces_after_scripts", "static int Count2() { Scripts(); return 1; }\nstruct Pair2 { int count; nptr<Item> item; };\nFO_SCRIPT_API nptr<Item> Job(ptr<Critter> self) { auto item {self->GetItem()}; Pair2 both {Count2(), !item || item->IsDestroyed() ? nullptr : item}; return both.item; }", ""),
]

# A library that stands for a script engine, which gets a function as it is and a method through a class that picks one of its overloads
REGISTRATION = r'''
struct asSFuncPtr { int kind {}; };
template<typename T> asSFuncPtr asFunctionPtr(T func) { return asSFuncPtr {}; }
template<int Size> struct asSMethodPtr { template<class Method> static asSFuncPtr Convert(Method method) { return asSFuncPtr {}; } };
struct ScriptRegistry { void RegisterMethod(const char* name, const asSFuncPtr& func); };
template<class Method> void Keep(Method method) { }
'''
REGISTER = "FO_SCRIPT_API void Job(ptr<Critter> self, ScriptRegistry& registry) {{ registry.RegisterMethod(\"Touch\", {}); }}"
METHOD = "asSMethodPtr<sizeof(void ({0}::*)())>::Convert((void ({0}::*)())(&{0}::Touch))"

# A script engine calls what is registered with it whenever a script wants it, and takes no lock before
REGISTRATION_CASES = [
    ("method", "class Thing1 : public ServerEntity { public: void Touch() { _count++; } int _count {}; };\n" + REGISTER.format(METHOD.format("Thing1")), "may call it without the lock of the receiver, which Thing1::_count needs"),
    ("method_checked", "class Thing2 : public ServerEntity { public: void Touch() { ValidateAccess(); _count++; } int _count {}; };\n" + REGISTER.format(METHOD.format("Thing2")), ""),
    ("method_checked_too_late", "class Thing3 : public ServerEntity { public: void Touch() { _count++; ValidateAccess(); } int _count {}; };\n" + REGISTER.format(METHOD.format("Thing3")), "may call it without the lock of the receiver, which Thing3::_count needs"),
    ("method_of_no_entity", "class Box4 { public: void Touch() { _count++; } int _count {}; };\n" + REGISTER.format(METHOD.format("Box4")), ""),
    ("function", "static void Touch5(ptr<Critter> cr) { cr->Move(); }\n" + REGISTER.format("asFunctionPtr(Touch5)"), "may call it without the lock of cr, which Critter::Move needs"),
    ("function_checked", "static void Touch6(ptr<Critter> cr) { ValidateEntityAccess(cr.get()); cr->Move(); }\n" + REGISTER.format("asFunctionPtr(Touch6)"), ""),
    ("function_as_bytes", "static void Touch7(Critter* cr) { cr->Move(); }\nFO_SCRIPT_API void Job(ptr<Critter> self) { Keep(reinterpret_cast<const void*>(&Touch7)); }", "may call it without the lock of cr, which Critter::Move needs"),
    ("lambda", REGISTER.format("asFunctionPtr(+[](ptr<Critter> cr) { cr->Move(); })"), "an argument of a callback"),
    ("lambda_checked", REGISTER.format("asFunctionPtr(+[](ptr<Critter> cr) { ValidateEntityAccess(cr.get()); cr->Move(); })"), ""),
    # Another library may call the method on whatever object it likes, or make a function of it that nobody follows
    ("method_kept", "class Thing8 : public ServerEntity { public: void Touch() { ValidateAccess(); _count++; } int _count {}; };\nFO_SCRIPT_API void Job(ptr<Critter> self) { Keep(&Thing8::Touch); }", "a function that Keep runs, or makes another one of"),
]


def find_by_case(
    root: Path, cases: list[tuple[str, str, str]], rules: set[str], header: str = LOCKS_HEADER, library: str = "", unread: Collection[str] = (),
) -> dict[str, list[dict[str, str]]]:
    # Functions of the cases are visible to the whole program, so every case needs names of its own
    sources = {
        f"Server/{name}.cpp": f'#include "ServerEntity.h"\n{body.replace(" Job(", f" Job_{name}(")}\n' for name, body, _expected in cases
    }
    write_tree(root, {"Essentials/Containers.h": CONTAINERS + library, "Server/ServerEntity.h": header, **sources})
    code, rows = run_audit(root)
    assert code == 1
    result: dict[str, list[dict[str, str]]] = {name: [] for name, _body, _expected in cases}

    for row in without_unread(rows, unread):
        if row["rule"] in rules:
            result.setdefault(Path(row["path"]).stem, []).append(row)

    assert result.pop("ServerEntity", []) == []
    return result


@pytest.fixture(scope="module")
def lock_findings(tooling, tmp_path_factory) -> dict[str, list[dict[str, str]]]:  # noqa: F811
    return find_by_case(tmp_path_factory.mktemp("entity-locks"), LOCK_CASES, LOCK_RULES, library=RUNNERS)


@pytest.fixture(scope="module")
def wait_findings(tooling, tmp_path_factory) -> dict[str, list[dict[str, str]]]:  # noqa: F811
    return find_by_case(tmp_path_factory.mktemp("entity-waits"), WAIT_CASES, {"UncheckedEntityAfterScripts"}, library=RUNNERS)


@pytest.fixture(scope="module")
def registration_findings(tooling, tmp_path_factory) -> dict[str, list[dict[str, str]]]:  # noqa: F811
    return find_by_case(tmp_path_factory.mktemp("entity-registration"), REGISTRATION_CASES, {*LOCK_RULES, "UnfollowedEntityCode"}, library=REGISTRATION)


@pytest.mark.parametrize("name, expected", [(name, expected) for name, _body, expected in LOCK_CASES], ids=[case[0] for case in LOCK_CASES])
def test_lock_rule(lock_findings, name: str, expected: str | tuple[str, str]) -> None:
    messages = [row["message"] for row in lock_findings[name]]
    texts = expected if isinstance(expected, tuple) else (expected,) if expected else ()
    assert len(messages) == len(texts) and all(any(text in message for message in messages) for text in texts), messages


@pytest.mark.parametrize("name, expected", [(name, expected) for name, _body, expected in WAIT_CASES], ids=[case[0] for case in WAIT_CASES])
def test_wait_rule(wait_findings, name: str, expected: str) -> None:
    messages = [row["message"] for row in wait_findings[name]]

    if expected:
        assert len(messages) == 1 and expected in messages[0], messages
    else:
        assert messages == []


@pytest.mark.parametrize("name, expected", [(name, expected) for name, _body, expected in REGISTRATION_CASES], ids=[case[0] for case in REGISTRATION_CASES])
def test_registration_rule(registration_findings, name: str, expected: str) -> None:
    messages = [row["message"] for row in registration_findings[name]]

    if expected:
        assert len(messages) == 1 and expected in messages[0], messages
    else:
        assert messages == []


def test_use_in_the_same_function_is_named_once(lock_findings) -> None:
    assert lock_findings["registry_field"][0]["message"].endswith("(the result of Server::FindCritter)")


def test_nobody_answers_for_what_the_locks_call(tooling, tmp_path) -> None:  # noqa: F811
    # The proofs do not read the implementation of the locks, so what it calls has no caller that could hold one
    declared = """
    #include "ServerEntity.h"
    void Tell(ptr<Critter> cr);
    void TellChecked(ptr<Critter> cr);
    """
    told = """
    #include "ServerEntity.h"
    void Tell(ptr<Critter> cr) { cr->_steps++; }
    void TellChecked(ptr<Critter> cr) { ValidateEntityAccess(cr.get()); cr->_steps++; }
    """
    locks = "void SyncContext::Release() { ptr<Critter> cr {make_refcounted<Critter>()}; Tell(cr); TellChecked(cr); }\n"
    tree = {"Essentials/Containers.h": CONTAINERS, "Server/ServerEntity.h": with_counted_registry(LOCKS_HEADER), "Server/EntitySync.cpp": declared + locks, "Server/Told.cpp": told}
    write_tree(tmp_path, tree)
    code, rows = run_audit(tmp_path)
    assert code == 1
    assert [(row["rule"], row["code"]) for row in rows] == [("UnprovenEntityLock", "void Tell(ptr<Critter> cr) { cr->_steps++; }")]
    assert "may call it without the lock of cr, which Critter::_steps needs" in rows[0]["message"]


def test_code_beyond_the_limits_ends_the_audit(tooling, tmp_path, capsys) -> None:  # noqa: F811
    steps = " ".join(f"auto step{index} {{[&]() {{ step{index - 1}(); }}}};" for index in range(1, 20))
    body = f"void Job(ptr<Critter> cr) {{ auto step0 {{[&]() {{ cr->Move(); }}}}; {steps} step19(); }}"
    write_tree(tmp_path, {"Essentials/Containers.h": CONTAINERS, "Server/ServerEntity.h": LOCKS_HEADER, "Server/Deep.cpp": f'#include "ServerEntity.h"\n{body}\n'})
    assert run_audit(tmp_path)[0] == 2
    assert "Job" in capsys.readouterr().err


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, "-q"]))
