"""Tests for data under a mutex of their own in the entity-lifetime audit: whoever uses them holds that mutex, in every function.

Clang asks for it as well, but it looks into no handler, no constructor, no destructor and no function with ``FO_TSA_NO_ANALYSIS``,
sees nothing behind braces and pointers, and does not know who runs a lambda that promises a mutex with ``FO_TSA_REQUIRES``.
"""

from __future__ import annotations

import sys
from pathlib import Path

import pytest

from test_native_source_audit_entity_lifetime import tooling  # noqa: F401
from test_native_source_audit_entity_locks import LOCK_RULES, LOCKS_HEADER, find_by_case


LIBRARY = r'''
#define FO_TSA_REQUIRES(...)
#define FO_TSA_REQUIRES_SHARED(...)
#define FO_TSA_SCOPED_CAPABILITY
#define FO_TSA_PT_GUARDED_BY(...)
#define FO_TSA_ASSERT_CAPABILITY(...)
struct shared_mutex { };
struct thread
{
    void join();
};
template<typename Body> thread run_thread(const char* name, Body&& body);
struct atomic_mutex
{
    void lock();
    void unlock();
    bool try_lock();
};
struct condition_variable_any
{
    template<typename Lock, typename Condition> void wait(Lock& lock, Condition condition);
};
template<typename T> struct unique_lock
{
    explicit unique_lock(T& locked);
    ~unique_lock();
    bool owns_lock() const;
    void lock();
    void unlock();
};
template<typename T> struct shared_lock
{
    explicit shared_lock(T& locked);
    ~shared_lock();
};
template<typename T> struct shared_ptr
{
    shared_ptr();
    shared_ptr(const shared_ptr& other);
    ~shared_ptr();
    T* operator->() const;
};
template<typename T> struct unique_ptr
{
    unique_ptr();
    unique_ptr(unique_ptr&& other);
    ~unique_ptr();
    T* operator->() const;
};
template<typename T> struct optional
{
    T& operator*();
    const T& operator*() const;
};
template<typename T> T exchange(T& place, T value);
template<typename T> struct deque
{
    T& operator[](int index);
    const T& operator[](int index) const;
};
'''

HEADER = LOCKS_HEADER + r'''
inline void Run(FO_LTA_NO_SCRIPTS const function<void()>& callback) { callback(); }
class Finisher
{
public:
    explicit Finisher(FO_LTA_NO_SCRIPTS function<void()> last) : _last {last} { }
    ~Finisher() { _last(); }
    FO_LTA_NO_SCRIPTS function<void()> _last {};
};
class Cable
{
public:
    void Write() { _bytes.store(1); }
    atomic<int> _bytes {};
};
class Writer
{
public:
    explicit Writer(ptr<Cable> cable) : _cable {cable} { }
    void Put() { _cable->Write(); }
    ptr<Cable> _cable;
};
'''

# A script has the lock of the entity, and a callback that runs later has none
NOW = "FO_SCRIPT_API void Job(ptr<@> self) { self->Do(); }"
LATER = "FO_SCRIPT_API void Job(ptr<@> self) { Post([held = try_hold_ref(self.get())]() FO_DEFERRED { held->Do(); }); }"
BEHIND = "class @Hall : public ServerEntity { public: FO_LTA_ANY_THREAD ptr<@> _room; };\nFO_SCRIPT_API void Job(ptr<@Hall> self) { self->_room->Do(); }"
WITH_OTHER = "FO_SCRIPT_API void Job(ptr<@> self, FO_LTA_REQUIRES_COVER ptr<@> other) { ValidateEntityAccess(other.get()); self->Do(other); }"
NOTED = "FO_SCRIPT_API void Job(ptr<@> self) { @Note note {self}; }"
TAKE = "void Do(ptr<@> other) FO_TSA_NO_ANALYSIS { scoped_lock locker {_locker}; scoped_lock more {other->_locker}; _hits = exchange(other->_hits, 0); }"

MADE = "void Job() { make_refcounted<@>(); }"

# An object with work for a thread, and with whatever may have that thread
POOL = "class @\n{\npublic:\n    {methods}\n    void Work() { scoped_lock locker {_locker}; _hits++; }\n    int _hits FO_TSA_GUARDED_BY(_locker) {};\n    mutable mutex _locker {};\n    {parts}\n};\nvoid Job() { @ pool {}; }"
START = "_thread = run_thread(\"worker\", [this]() FO_DEFERRED { Work(); });"

# Classes with the same field, for cases that need more than one entity or the mutex in another place
FIELD = "    int _hits FO_TSA_GUARDED_BY(_locker) {};\n    mutable mutex _locker {};\n"
PART = f"class @Part\n{{\npublic:\n{FIELD}}};\n"
DESK = f"class @ : public ServerEntity\n{{\npublic:\n    void Drop() FO_TSA_REQUIRES(_locker) {{ _hits = 0; }}\n{FIELD}}};\n"

BUFFER = DESK.replace("mutable mutex", "mutable atomic_mutex") + (
    "class FO_TSA_SCOPED_CAPABILITY @Buffer\n{\npublic:\n    explicit @Buffer(ptr<@> owner) : _owner {owner} { Lock(); }\n    ~@Buffer() { Unlock(); }\n"
    "    void Lock() { _owner->_locker.lock(); _isHeld = true; }\n    void Unlock() { if (_isHeld) { _owner->Drop(); _owner->_locker.unlock(); _isHeld = false; } }\n    ptr<@> _owner;\n    bool _isHeld {};\n};\n"
)
ROOM = PART + "static thread_local @Part @Rooms[2] {};\nstatic thread_local nptr<@Part> @Room {};\nstatic void @Move() { @Room = &@Rooms[0]; }\n"
PLATE = f"class @Plate : public ServerEntity\n{{\npublic:\n    virtual void Drop() {{ }}\n    mutable mutex _locker {{}};\n}};\nclass @ : public @Plate\n{{\npublic:\n    void Drop() override FO_TSA_REQUIRES(_locker) {{ _hits = 0; }}\n    int _hits FO_TSA_GUARDED_BY(_locker) {{}};\n}};\n"

NEEDS = "@::_hits is used by this function, but it needs _locker, which nothing holds here"
NEEDS_OF_PART = NEEDS.replace("@", "@Part")
ONLY_READING = "@::_hits is used by this function, but it needs _locker for a change, which is held only for reading here"
NOT_HELD = "_locker is used by a lambda, but it is not held where the lambda runs"
NOT_LATER = "_locker is used by a lambda, but it is held by nobody when the lambda runs later"
UNASKED = "_locker is used by a call of @::Drop, but it is not held here"
UNKNOWN_CALLER = "which a script, a library, whoever holds a pointer to it or the end of an object does not take before the call"
UNCOVERED = "held is used by @::Do, but it has no proved cover (captured by a callback that runs later); the use is @::_hits"


def case(name: str, code: str, expected: str) -> tuple[str, str, str]:
    """A file in which an at sign stands for the name of its class, because all files are one program."""

    prefix = name.title().replace("_", "")
    return name, code.replace("@", prefix), expected.replace("@", prefix)


def desk(name: str, methods: str, expected: str, job: str = NOW, *, field: str = "int _hits", lock: str = "mutex", base: str = " : public ServerEntity") -> tuple[str, str, str]:
    """An entity with a field under a mutex."""

    lines = f"class @{base}\n{{\npublic:\n    {methods}\n    {field} FO_TSA_GUARDED_BY(_locker) {{}};\n    mutable {lock} _locker {{}};\n}};\n"
    return case(name, lines + job, expected)


def pool(name: str, methods: str, expected: str, *, parts: str = "thread _thread {};") -> tuple[str, str, str]:
    """An object that is no entity and may have a thread."""

    return case(name, POOL.replace("{methods}", methods).replace("{parts}", parts), expected)


def house(name: str, methods: str, expected: str) -> tuple[str, str, str]:
    """An entity that leads to other objects with such a field."""

    return case(name, f"{PART}class @ : public ServerEntity\n{{\npublic:\n    {methods}\n}};\n{NOW}", expected)


def both(name: str, methods: str, expected: str, job: str = LATER, *, field: str = "int _hits", **more: str) -> tuple[str, str, str]:
    """The same with a field that the lock of the entity protects as well."""

    return desk(name, methods, expected, job, field=f"FO_LTA_ENTITY_STORAGE {field}", **more)


def note(name: str, methods: str, expected: str, job: str = NOTED, *, mark: str = "") -> tuple[str, str, str]:
    """An object of the function that knows such an entity."""

    lines = f"class {mark}@Note\n{{\npublic:\n    {methods}\n    ptr<@> _desk;\n    int _count {{}};\n}};\n"
    return desk(name, "void Drop() FO_TSA_REQUIRES(_locker) { _hits = 0; }", expected, lines + job)


# Name of the case, functions of its file, text that the only expected finding must contain (empty for a clean file)
CASES = [
    # Every use of the field needs its mutex, whether Clang looks into the function or not
    desk("change_with_lock_of_entity", "void Do() FO_TSA_NO_ANALYSIS { _hits = 0; }", NEEDS),
    desk("change_where_clang_looks", "void Do() { _hits = 0; }", NEEDS),
    desk("change_with_mutex_where_clang_looks", "void Do() { scoped_lock locker {_locker}; _hits = 0; }", ""),
    desk("change_with_mutex", "void Do() FO_TSA_NO_ANALYSIS { scoped_lock locker {_locker}; _hits = 0; }", ""),
    desk("change_with_other_mutex", "void Do() FO_TSA_NO_ANALYSIS { scoped_lock locker {_other}; _hits = 0; }\n    mutex _other {};", NEEDS),
    desk("change_with_mutex_of_part", "void Do() FO_TSA_NO_ANALYSIS { scoped_lock locker {_part._locker}; _hits = 0; }\n    struct Part { mutex _locker {}; };\n    Part _part {};", NEEDS),
    desk("change_through_address", "void Do() FO_TSA_NO_ANALYSIS { int* hits {&_hits}; *hits = 0; }", NEEDS),
    desk("change_in_template", "template<typename T> void Set(T value) FO_TSA_NO_ANALYSIS { _hits = value; }", NEEDS, NOW.replace("Do()", "Set(1)")),
    desk("change_with_both_mutexes", TAKE, "", WITH_OTHER),
    desk("change_with_one_of_two_mutexes", TAKE.replace("scoped_lock more {other->_locker}; ", ""), NEEDS, WITH_OTHER),
    desk("variable_with_same_object", "void Do(ptr<@> other) FO_TSA_NO_ANALYSIS { ptr<@> desk {this}; scoped_lock locker {desk->_locker}; desk->_hits = 0; desk = other; }", "", WITH_OTHER),
    desk("variable_with_other_object", "void Do(ptr<@> other) FO_TSA_NO_ANALYSIS { ptr<@> desk {this}; scoped_lock locker {desk->_locker}; desk = other; desk->_hits = 0; }", NEEDS, WITH_OTHER),
    desk("mark_at_declaration", "int Do() const FO_TSA_NO_ANALYSIS;", NEEDS, "int @::Do() const { return _hits; }\n" + NOW),
    desk("no_mark_at_declaration", "int Do() const;", NEEDS, "int @::Do() const { return _hits; }\n" + NOW),
    desk("object_behind_entity", "int Do() const FO_TSA_NO_ANALYSIS { return _hits; }", NEEDS, BEHIND, base=""),
    # Clang sees no handler and nothing that only a handler leads to, nothing behind braces or a pointer, and nothing where its warnings are off
    desk("handler", "void Do() { try { Scripts(); } catch (...) { _hits = 0; } }", NEEDS),
    desk("handler_with_mutex", "void Do() { try { Scripts(); } catch (...) { scoped_lock locker {_locker}; _hits = 0; } }", ""),
    desk("way_out_of_handler", "void Do() { try { Scripts(); return; } catch (...) { } _hits = 0; }", NEEDS),
    desk("handler_of_function", "void Do() try { Scripts(); } catch (...) { _hits = 0; }", NEEDS),
    desk("reference_with_braces", "void Do() { auto& hits {_hits}; hits = 0; }", NEEDS),
    desk("reference_with_braces_and_mutex", "void Do() { scoped_lock locker {_locker}; auto& hits {_hits}; hits = 0; }", ""),
    desk("record_with_reference", "void Do() { Way way {_hits}; way.Hits = 0; }\n    struct Way { int& Hits; };", NEEDS),
    desk("one_of_two_fields", "void Do() { (_free ? _hits : _free) = 1; }\n    int _free {};", NEEDS),
    desk("function_without_warnings", "void Do();", NEEDS, "#pragma clang diagnostic push\n#pragma clang diagnostic ignored \"-Weverything\"\nvoid @::Do() { _hits = 0; }\n#pragma clang diagnostic pop\n" + NOW),
    # A mutex is known by the names on the way to it, and no element or result has a name
    house("mutex_of_part", "void Do() { scoped_lock locker {_room._locker}; _room._hits = 0; }\n    @Part _room {};", ""),
    house("mutex_of_other_part", "void Do() { scoped_lock locker {_hall._locker}; _room._hits = 0; }\n    @Part _room {};\n    @Part _hall {};", NEEDS_OF_PART),
    house("mutex_behind_field", "void Do() { scoped_lock locker {_room->_locker}; _room->_hits = 0; }\n    FO_LTA_ANY_THREAD ptr<@Part> _room;", ""),
    house("mutex_behind_field_after_other_call", "void Do() { scoped_lock locker {_free->_locker}; GetKind(); _free->_hits = 0; }\n    void Move() { _free = &_hall; }\n    ptr<@Part> _free;\n    @Part _hall {};", ""),
    house("mutex_behind_field_that_changes", "void Do() { scoped_lock locker {_free->_locker}; Move(); _free->_hits = 0; }\n    void Move() { _free = &_hall; }\n    ptr<@Part> _free;\n    @Part _hall {};", NEEDS_OF_PART),
    case("mutex_behind_variable_of_file", ROOM + "class @ : public ServerEntity\n{\npublic:\n    void Do() { if (@Room) { scoped_lock locker {@Room->_locker}; @Room->_hits = 0; } }\n};\n" + NOW, ""),
    case("mutex_behind_variable_of_file_that_changes", ROOM + "class @ : public ServerEntity\n{\npublic:\n    void Do() { if (@Room) { scoped_lock locker {@Room->_locker}; @Move(); @Room->_hits = 0; } }\n};\n" + NOW, NEEDS_OF_PART),
    house("mutex_of_owner", "void Do() { scoped_lock locker {_room->_locker}; _hits = 0; }\n    FO_LTA_ANY_THREAD ptr<@Part> _room;\n    int _hits FO_TSA_GUARDED_BY(_room->_locker) {};", ""),
    house("mutex_of_object_and_not_of_owner", "void Do() { scoped_lock locker {_locker}; _hits = 0; }\n    FO_LTA_ANY_THREAD ptr<@Part> _room;\n    int _hits FO_TSA_GUARDED_BY(_room->_locker) {};\n    mutex _locker {};",
          "@::_hits is used by this function, but it needs _room->_locker, which nothing holds here"),
    case("mutex_of_other_element", DESK + "FO_SCRIPT_API void Job(ptr<@> self, vector<ptr<@>> desks) { scoped_lock locker {desks[0]->_locker}; desks[1]->_hits = 0; }", NEEDS),
    house("mutex_of_other_result", "@Part* get(int index) { return &_all[index]; }\n    void Do() { scoped_lock locker {get(0)->_locker}; get(1)->_hits = 0; }\n    @Part _all[2] {};", NEEDS_OF_PART),
    house("mutex_of_result_with_name", "@Part* get(int index) { return &_all[index]; }\n    void Do() { @Part& part {*get(1)}; scoped_lock locker {part._locker}; part._hits = 0; }\n    @Part _all[2] {};", ""),
    case("mutex_of_element_with_name", DESK + "FO_SCRIPT_API void Job(ptr<@> self, vector<ptr<@>> desks) { ptr<@> desk {desks[0]}; scoped_lock locker {desk->_locker}; desk->_hits = 0; }", ""),
    case("mutex_of_file", "static mutex @Locker {};\nclass @ : public ServerEntity\n{\npublic:\n    void Do() { scoped_lock locker {@Locker}; _hits = 0; }\n    int _hits FO_TSA_GUARDED_BY(@Locker) {};\n};\n" + NOW, ""),
    # A mutex of the same name in a derived class is another one, and nothing watches what only a pointer leads to
    case("mutex_hides_that_of_base", DESK.replace("@", "@Base") + "class @ : public @Base\n{\npublic:\n    void Do() { scoped_lock locker {_locker}; _hits = 0; }\n    mutable mutex _locker {};\n};\n" + NOW, NEEDS.replace("@", "@Base")),
    case("mutex_that_hides_another", DESK.replace("@", "@Base") + "class @ : public @Base\n{\npublic:\n    void Do() { scoped_lock locker {_locker}; _sum = 0; }\n    int _sum FO_TSA_GUARDED_BY(_locker) {};\n    mutable mutex _locker {};\n};\n" + NOW, ""),
    desk("mark_of_object_behind_pointer", "void Do() { *_total.get() = 0; }\n    FO_LTA_ANY_THREAD ptr<int> _total FO_TSA_PT_GUARDED_BY(_locker);", "the mark FO_TSA_PT_GUARDED_BY of _total"),
    # Data that outlive every call may have a mutex as well, and every mark belongs to the one name that it stands at
    desk("static_member", "void Do() { _total++; }\n    static inline mutex _totalLocker {};\n    static inline int _total FO_TSA_GUARDED_BY(_totalLocker) {};",
         "@::_total is used by this function, but it needs _totalLocker, which nothing holds here"),
    desk("static_member_with_mutex", "void Do() { scoped_lock locker {_totalLocker}; _total++; }\n    static inline mutex _totalLocker {};\n    static inline int _total FO_TSA_GUARDED_BY(_totalLocker) {};", ""),
    case("static_member_defined_outside", "class @ : public ServerEntity\n{\npublic:\n    void Do();\n    static mutex _locker;\n    static int _total FO_TSA_GUARDED_BY(_locker);\n};\nmutex @::_locker {};\nint @::_total {};\nvoid @::Do() { _total++; }\n" + NOW, NEEDS.replace("_hits", "_total")),
    case("static_member_defined_outside_with_mutex", "class @ : public ServerEntity\n{\npublic:\n    void Do();\n    static mutex _locker;\n    static int _total FO_TSA_GUARDED_BY(_locker);\n};\nmutex @::_locker {};\nint @::_total {};\nvoid @::Do() { scoped_lock locker {_locker}; _total++; }\n" + NOW, ""),
    case("variable_of_file", "static mutex @Locker {};\nstatic int @Total FO_TSA_GUARDED_BY(@Locker) {};\nclass @ : public ServerEntity\n{\npublic:\n    void Do() { @Total++; }\n};\n" + NOW,
         "@Total is used by this function, but it needs @Locker, which nothing holds here"),
    case("variable_of_file_with_mutex", "static mutex @Locker {};\nstatic int @Total FO_TSA_GUARDED_BY(@Locker) {};\nclass @ : public ServerEntity\n{\npublic:\n    void Do() { scoped_lock locker {@Locker}; @Total++; }\n};\n" + NOW, ""),
    desk("mark_on_line_before_name", "void Do() { _sum = 0; }\n    FO_TSA_GUARDED_BY(_locker)\n    int _sum {};", NEEDS.replace("_hits", "_sum")),
    desk("mark_with_space", "void Do() { _sum = 0; }\n    int _sum FO_TSA_GUARDED_BY (_locker) {};", NEEDS.replace("_hits", "_sum")),
    desk("marks_with_two_mutexes", "void Do() { scoped_lock locker {_locker}; _sum = 0; }\n    int _sum FO_TSA_GUARDED_BY(_locker) FO_TSA_GUARDED_BY(_other) {};\n    mutex _other {};", "the mutexes _locker and _other of _sum: guard it with one of them"),
    desk("mark_of_neighbour", "void Do() { _sum = 0; }\n    int _total FO_TSA_GUARDED_BY(_locker) {}; int _sum {};", UNCOVERED.replace("_hits", "_sum"), LATER),
    # What a mutex protects needs no lock of an entity, even if the data of an entity are in it
    desk("properties_under_mutex", "void Do() FO_TSA_NO_ANALYSIS { scoped_lock locker {_locker}; _hits[0].SetValue(1); }", "", LATER, field="vector<Properties> _hits"),
    desk("properties_without_mutex", "void Do() FO_TSA_NO_ANALYSIS { _hits[0].SetValue(1); }", NEEDS, LATER, field="vector<Properties> _hits"),
    desk("properties_as_field_under_mutex", "void Do() { scoped_lock locker {_locker}; _hits.SetValue(1); }", "", LATER, field="Properties _hits"),
    desk("properties_as_field_without_mutex", "void Do() { _hits.SetValue(1); }", NEEDS, LATER, field="Properties _hits"),
    # The guard holds the mutex until its block ends, or until something is done to it
    desk("guard_of_inner_block", "void Do() FO_TSA_NO_ANALYSIS { { scoped_lock locker {_locker}; } _hits = 0; }", NEEDS),
    desk("guard_without_name", "void Do() FO_TSA_NO_ANALYSIS { scoped_lock {_locker}; _hits = 0; }", NEEDS),
    desk("guard_in_head_of_for", "void Do() { for (scoped_lock locker {_locker}; _hits > 1;) { _hits--; } _hits = 0; }", NEEDS),
    desk("guard_in_head_of_for_until_its_end", "void Do() { for (scoped_lock locker {_locker}; _hits > 1;) { _hits--; } }", ""),
    desk("guard_in_head_of_if", "void Do() FO_TSA_NO_ANALYSIS { if (scoped_lock locker {_locker}; _hits > 1) { return; } _hits = 0; }", NEEDS),
    desk("guard_inside_lambda", "void Do() FO_TSA_NO_ANALYSIS { auto lock {[this]() { scoped_lock locker {_locker}; }}; lock(); _hits = 0; }", NEEDS),
    desk("guard_unlocked", "void Do() FO_TSA_NO_ANALYSIS { unique_lock locker {_locker}; locker.unlock(); _hits = 0; }", NEEDS),
    desk("guard_unlocked_after_change", "void Do() FO_TSA_NO_ANALYSIS { unique_lock locker {_locker}; _hits = 0; locker.unlock(); }", ""),
    desk("guard_unlocked_by_lambda", "void Do() FO_TSA_NO_ANALYSIS { unique_lock locker {_locker}; auto give_back {[&locker]() { locker.unlock(); }}; give_back(); _hits = 0; }", NEEDS),
    desk("guard_unlocked_by_helper", "static void GiveBack@(unique_lock<mutex>& locker) { locker.unlock(); }\n    void Do() { unique_lock locker {_locker}; GiveBack@(locker); _hits = 0; }", NEEDS),
    desk("guard_unlocked_on_one_way", "void Do() FO_TSA_NO_ANALYSIS { unique_lock locker {_locker}; if (_hits > 1) { locker.unlock(); } _hits = 0; }", NEEDS),
    desk("guard_unlocked_before_return", "void Do() FO_TSA_NO_ANALYSIS { unique_lock locker {_locker}; if (_hits > 1) { locker.unlock(); return; } _hits = 0; }", ""),
    desk("guard_unlocked_in_loop", "void Do() FO_TSA_NO_ANALYSIS { unique_lock locker {_locker}; for (int i = 0; i < 2; i++) { _hits = i; locker.unlock(); } }", NEEDS),
    desk("guard_locked_again", "void Do() { unique_lock locker {_locker}; locker.unlock(); Scripts(); locker.lock(); _hits = 0; }", ""),
    desk("guard_locked_again_on_one_way", "void Do() { unique_lock locker {_locker}; locker.unlock(); if (GetKind() == 1) { locker.lock(); } _hits = 0; }", NEEDS),
    house("guard_locked_again_after_other_object",
          "void Do() { unique_lock locker {_other->_locker}; locker.unlock(); Move(); locker.lock(); _other->_hits = 0; }\n    void Move() { _other = &_hall; }\n    ptr<@Part> _other;\n    @Part _hall {};", NEEDS_OF_PART),
    desk("guard_asked", "void Do() FO_TSA_NO_ANALYSIS { unique_lock locker {_locker}; if (locker.owns_lock()) { _hits = 0; } }", ""),
    desk("guard_of_try_block", "void Do() FO_TSA_NO_ANALYSIS { try { scoped_lock locker {_locker}; Scripts(); } catch (...) { _hits = 0; } }", NEEDS),
    desk("guard_around_try_block", "void Do() FO_TSA_NO_ANALYSIS { scoped_lock locker {_locker}; try { Scripts(); } catch (...) { _hits = 0; } }", ""),
    desk("guard_unlocked_in_try_block", "void Do() FO_TSA_NO_ANALYSIS { unique_lock locker {_locker}; try { locker.unlock(); Scripts(); } catch (...) { _hits = 0; } }", NEEDS),
    desk("handler_unlocks_guard", "void Do() { unique_lock locker {_locker}; try { Scripts(); } catch (...) { locker.unlock(); } _hits = 0; }", NEEDS),
    # A mutex may be taken by hand, and what is done to it counts more than its guard
    desk("mutex_locked_by_hand", "void Do() { _locker.lock(); _hits = 0; _locker.unlock(); }", "", lock="atomic_mutex"),
    desk("mutex_unlocked_by_hand", "void Do() { unique_lock locker {_locker}; _locker.unlock(); _hits = 0; _locker.lock(); }", NEEDS, lock="atomic_mutex"),
    desk("mutex_checked_by_function", "void Do() { Check(); _hits = 0; }\n    void Check() const FO_TSA_ASSERT_CAPABILITY(_locker) { if (GetKind() == 1) { throw 1; } }", ""),
    desk("mutex_checked_too_late", "void Do() { _hits = 0; Check(); }\n    void Check() const FO_TSA_ASSERT_CAPABILITY(_locker) { if (GetKind() == 1) { throw 1; } }", NEEDS),
    desk("mutex_checked_by_nothing", "void Do() { Check(); _hits = 0; }\n    void Check() const FO_TSA_ASSERT_CAPABILITY(_locker) { }", "@::Check: it says that _locker is held after it, but it checks nothing"),
    # A wait asks its condition with the mutex, and has it again when it is over
    desk("condition_of_wait", "void Do() { unique_lock locker {_locker}; _signal.wait(locker, [this]() FO_TSA_REQUIRES(_locker) { return _hits > 0; }); _hits = 0; }\n    condition_variable_any _signal {};", ""),
    desk("condition_of_wait_with_other_mutex", "void Do() { unique_lock locker {_other}; _signal.wait(locker, [this]() FO_TSA_REQUIRES(_locker) { return _hits > 0; }); }\n    condition_variable_any _signal {};\n    mutex _other {};", NOT_HELD),
    # Several may read under a shared mutex, but nobody may change anything
    desk("shared_read", "int Do() const FO_TSA_NO_ANALYSIS { shared_lock locker {_locker}; return _hits; }", "", lock="shared_mutex"),
    desk("shared_read_in_method", "int Do() { shared_lock locker {_locker}; return _hits; }", "", lock="shared_mutex"),
    desk("shared_change", "void Do() FO_TSA_NO_ANALYSIS { shared_lock locker {_locker}; _hits = 0; }", ONLY_READING, lock="shared_mutex"),
    desk("shared_read_through_pointer", "int Do() { shared_lock locker {_locker}; int* hits {&_hits}; return *hits; }", "", lock="shared_mutex"),
    desk("shared_change_through_pointer", "void Do() { shared_lock locker {_locker}; int* hits {&_hits}; *hits = 1; }", ONLY_READING, lock="shared_mutex"),
    desk("shared_change_by_taking", "int Do() { shared_lock locker {_locker}; return exchange(_hits, 0); }", ONLY_READING, lock="shared_mutex"),
    desk("shared_read_in_loop", "bool Do() { shared_lock locker {_locker}; for (auto& hit : _hits) { if (hit > 1) { return true; } } return false; }", "", field="vector<int> _hits", lock="shared_mutex"),
    desk("shared_change_in_loop", "void Do() { shared_lock locker {_locker}; for (auto& hit : _hits) { hit = 1; } }", ONLY_READING, field="vector<int> _hits", lock="shared_mutex"),
    desk("shared_count_in_element", "void Do() { shared_lock locker {_locker}; _hits[0]++; }", ONLY_READING, field="deque<int> _hits", lock="shared_mutex"),
    desk("shared_question_about_element", "bool Do() { shared_lock locker {_locker}; if (_hits[0] == 0) { return true; } return false; }", "", field="deque<int> _hits", lock="shared_mutex"),
    # An index of a map makes an element for a key that the map has not had
    desk("shared_index_of_map", "int Do() { shared_lock locker {_locker}; return _hits[1]; }", ONLY_READING, field="unordered_map<int, int> _hits", lock="shared_mutex"),
    desk("shared_search_in_map", "int Do() { shared_lock locker {_locker}; return _hits.find(1)->second; }", "", field="unordered_map<int, int> _hits", lock="shared_mutex"),
    # Elements whose data all have mutexes of their own may change while others go through the list
    desk("shared_loop_changes_elements", "void Do() { shared_lock locker {_locker}; for (auto& part : _hits) { part.Clear(); } }\n    struct Part { void Clear() { Count = 0; } int Count {}; };", ONLY_READING, field="vector<Part> _hits", lock="shared_mutex"),
    desk("shared_loop_changes_elements_with_mutex",
         "void Do() { shared_lock locker {_locker}; for (auto& part : _hits) { part.Clear(); } }\n    struct Part { void Clear() { scoped_lock locker {Locker}; Count = 0; } mutex Locker {}; int Count FO_TSA_GUARDED_BY(Locker) {}; };", "",
         field="vector<Part> _hits", lock="shared_mutex"),
    desk("shared_mutex_change", "void Do() FO_TSA_NO_ANALYSIS { unique_lock locker {_locker}; _hits = 0; }", "", lock="shared_mutex"),
    # A constructor and a destructor take the mutex as well, because no proof tells who else knows the object by then; a first value needs none
    desk("constructor_of_object", "@() { _hits = 1; }", NEEDS, MADE),
    desk("constructor_of_object_with_mutex", "@() { scoped_lock locker {_locker}; _hits = 1; }", "", MADE),
    desk("constructor_with_first_value", "@() : _hits {1} { }", "", MADE),
    desk("constructor_reads_its_field_for_first_value", "@() : _size {_hits} { }\n    int _size;", NEEDS, MADE),
    case("constructor_changes_own_part", PART + "class @ : public ServerEntity\n{\npublic:\n    @() { _room._hits = 1; }\n    @Part _room {};\n};\n" + MADE, NEEDS_OF_PART),
    case("constructor_changes_part_of_others", ROOM + "class @ : public ServerEntity\n{\npublic:\n    @() : _room {&@Rooms[0]} { _room->_hits = 1; }\n    FO_LTA_ANY_THREAD ptr<@Part> _room;\n};\n" + MADE, NEEDS_OF_PART),
    desk("constructor_calls_own_method", "@() { Drop(); }\n    void Drop() FO_TSA_REQUIRES(_locker) { _hits = 0; }", UNASKED, MADE),
    desk("constructor_calls_own_method_with_mutex", "@() { scoped_lock locker {_locker}; Drop(); }\n    void Drop() FO_TSA_REQUIRES(_locker) { _hits = 0; }", "", MADE),
    desk("constructor_runs_lambda", "@() { auto fill {[this]() FO_TSA_REQUIRES(_locker) { _hits = 1; }}; fill(); }", NOT_HELD, MADE),
    desk("constructor_fails", "@() { try { Fill(); } catch (...) { _hits = 0; } }\n    void Fill() { throw 1; }", NEEDS, MADE),
    pool("constructor_beside_its_thread", f"@() {{ {START} _hits = 1; }}", NEEDS),
    pool("constructor_beside_its_thread_with_mutex", f"@() {{ {START} scoped_lock locker {{_locker}}; _hits = 1; }}", ""),
    pool("destructor_of_object", "~@() { _hits = 0; }", NEEDS, parts=""),
    pool("destructor_of_object_with_mutex", "~@() { scoped_lock locker {_locker}; _hits = 0; }", "", parts=""),
    pool("destructor_after_its_thread", "~@() { _thread.join(); _hits = 0; }", NEEDS),
    pool("destructor_after_its_thread_with_mutex", "~@() { _thread.join(); scoped_lock locker {_locker}; _hits = 0; }", ""),
    note("constructor_reads_other", "explicit @Note(ptr<@> desk) : _desk {desk}, _count {desk->_hits} { }", NEEDS),
    note("constructor_reads_other_with_mutex", "explicit @Note(ptr<@> desk) : _desk {desk} { scoped_lock locker {desk->_locker}; _count = desk->_hits; }", ""),
    note("destructor_changes_other", "explicit @Note(ptr<@> desk) : _desk {desk} { }\n    ~@Note() { _desk->_hits = 0; }", NEEDS),
    note("first_value_from_other", "explicit @Note(ptr<@> desk) : _desk {desk} { }\n    int _first {_desk->_hits};", NEEDS),
    note("constructor_calls_other", "explicit @Note(ptr<@> desk) : _desk {desk} { desk->Drop(); }", UNASKED.replace("_locker", "desk._locker")),
    # Only a mark tells that the objects of a class hold a mutex for as long as they live
    note("guard_class", "explicit @Note(ptr<@> desk) : _locker {desk->_locker}, _desk {desk} { }\n    ~@Note() { _desk->_hits = 0; }\n    scoped_lock _locker;", "", mark="FO_TSA_SCOPED_CAPABILITY "),
    note("guard_class_without_guard", "explicit @Note(ptr<@> desk) : _desk {desk} { }\n    ~@Note() { _desk->_hits = 0; }", NEEDS, mark="FO_TSA_SCOPED_CAPABILITY "),
    note("guard_class_holds_mutex", "explicit @Note(ptr<@> desk) : _locker {desk->_locker}, _desk {desk} { }\n    scoped_lock _locker;", "", NOTED.replace("{self};", "{self}; self->Drop();"), mark="FO_TSA_SCOPED_CAPABILITY "),
    note("guard_class_after_its_block", "explicit @Note(ptr<@> desk) : _locker {desk->_locker}, _desk {desk} { }\n    scoped_lock _locker;", UNASKED.replace("_locker", "self._locker"),
         NOTED.replace("@Note note {self};", "{ @Note note {self}; } self->Drop();"), mark="FO_TSA_SCOPED_CAPABILITY "),
    note("guard_class_with_mutex_of_caller", "explicit @Note(ptr<@> desk) FO_TSA_REQUIRES(desk->_locker) : _desk {desk} { }", UNASKED.replace("_locker", "self._locker"),
         NOTED.replace("@Note note {self};", "unique_lock locker {self->_locker}; @Note note {self}; locker.unlock(); self->Drop();"), mark="FO_TSA_SCOPED_CAPABILITY "),
    note("guard_class_with_two_owners",
         "@Note(ptr<@> desk, ptr<@> other) : _locker {other->_locker}, _desk {desk} { if (other->GetKind() == 1) { _desk = other; } }\n    ~@Note() { _desk->_hits = 0; }\n    scoped_lock _locker;", NEEDS,
         NOTED.replace("ptr<@> self", "ptr<@> self, ptr<@> other").replace("{self}", "{self, other}"), mark="FO_TSA_SCOPED_CAPABILITY "),
    note("guard_class_asks_its_guard", "explicit @Note(ptr<@> desk) : _locker {desk->_locker}, _desk {desk} { }\n    bool IsHeld() const { return _locker.owns_lock(); }\n    unique_lock<mutex> _locker;", "",
         NOTED.replace("{self};", "{self}; if (note.IsHeld()) { self->Drop(); }"), mark="FO_TSA_SCOPED_CAPABILITY "),
    note("guard_class_unlocks_its_guard", "explicit @Note(ptr<@> desk) : _locker {desk->_locker}, _desk {desk} { }\n    void Unlock() { _locker.unlock(); }\n    unique_lock<mutex> _locker;",
         "_locker is used by this function, but it is a guard that whoever has this object relies on", NOTED.replace("{self};", "{self}; note.Unlock(); self->Drop();"), mark="FO_TSA_SCOPED_CAPABILITY "),
    case("guard_class_that_locks_by_hand", BUFFER + "FO_SCRIPT_API void Job(ptr<@> self) { @Buffer buffer {self}; self->_hits = 0; }", ""),
    case("guard_class_unlocked_by_its_method", BUFFER + "FO_SCRIPT_API void Job(ptr<@> self) { @Buffer buffer {self}; buffer.Unlock(); self->_hits = 0; }", NEEDS),
    case("guard_class_locked_again_by_its_method", BUFFER + "FO_SCRIPT_API void Job(ptr<@> self) { @Buffer buffer {self}; buffer.Unlock(); buffer.Lock(); self->_hits = 0; }", ""),
    case("guard_class_uses_data_before_it_locks", BUFFER.replace("void Lock() { ", "void Lock() { _owner->Drop(); ") + "FO_SCRIPT_API void Job(ptr<@> self) { @Buffer buffer {self}; }",
         "_owner._locker is used by a call of @::Drop, but it is not held here"),
    case("guard_class_that_gives_back_at_once", BUFFER.replace("{ Lock(); }", "{ Lock(); Unlock(); }").replace("_owner->Drop(); ", "") + "FO_SCRIPT_API void Job(ptr<@> self) { @Buffer buffer {self}; }",
         "_owner._locker is used by this function, but it is given back here without having been taken here"),
    case("guard_class_of_other_object", BUFFER + "FO_SCRIPT_API void Job(ptr<@> self, ptr<@> other) { @Buffer buffer {other}; self->_hits = 0; }", NEEDS),
    note("guard_class_without_mark", "explicit @Note(ptr<@> desk) : _locker {desk->_locker}, _desk {desk} { }\n    ~@Note() { _desk->_hits = 0; }\n    scoped_lock _locker;", NEEDS),
    # Whoever calls a function has the mutexes that the function promises, and everybody who can call it has to be known
    desk("promise_of_function", "void Drop() FO_TSA_REQUIRES(_locker) FO_TSA_NO_ANALYSIS { _hits = 0; }\n    void Do() { scoped_lock locker {_locker}; Drop(); }", ""),
    desk("promise_of_shared_mutex", "void Drop() FO_TSA_REQUIRES_SHARED(_locker) FO_TSA_NO_ANALYSIS { _hits = 0; }\n    void Do() { shared_lock locker {_locker}; Drop(); }",
         ONLY_READING, lock="shared_mutex"),
    desk("promise_that_nobody_asks_for", "void Drop() FO_TSA_REQUIRES(_locker) { _hits = 0; }\n    void Do() FO_TSA_NO_ANALYSIS { Drop(); }", UNASKED),
    desk("function_without_promise", "void Drop() { scoped_lock locker {_locker}; _hits = 0; }\n    void Do() FO_TSA_NO_ANALYSIS { Drop(); }", ""),
    desk("promise_of_two_mutexes", "void Drop() FO_TSA_REQUIRES(_locker, _other) { _hits = 0; }\n    void Do() { scoped_lock locker {_locker}; Drop(); }\n    mutex _other {};", UNASKED.replace("_locker", "_other")),
    desk("promise_of_two_mutexes_that_are_held", "void Drop() FO_TSA_REQUIRES(_locker, _other) { _hits = 0; }\n    void Do() { scoped_lock locker {_locker}; scoped_lock more {_other}; Drop(); }\n    mutex _other {};", ""),
    desk("promise_on_line_before_name", "FO_TSA_REQUIRES(_locker)\n    void Drop();\n    void Do() { Drop(); }", UNASKED, "void @::Drop() { _hits = 0; }\n" + NOW),
    case("promise_of_script_function", DESK + "FO_SCRIPT_API void Job(ptr<@> self) FO_TSA_REQUIRES(self->_locker) { self->_hits = 0; }", f"Job_promise_of_script_function: it relies on self._locker, {UNKNOWN_CALLER}"),
    case("promise_of_script_function_that_takes_mutex", DESK + "FO_SCRIPT_API void Job(ptr<@> self) { scoped_lock locker {self->_locker}; self->_hits = 0; }", ""),
    desk("promise_behind_pointer", "static void Clear@(ptr<@> desk) FO_TSA_REQUIRES(desk->_locker) { desk->_hits = 0; }\n    void Do() { void (*clear)(ptr<@>) {&Clear@}; scoped_lock locker {_locker}; clear(this); }", UNKNOWN_CALLER),
    desk("promise_without_pointer", "static void Clear@(ptr<@> desk) FO_TSA_REQUIRES(desk->_locker) { desk->_hits = 0; }\n    void Do() { scoped_lock locker {_locker}; Clear@(this); }", ""),
    desk("promise_of_destructor", "~@() FO_TSA_REQUIRES(_other->_locker) { _other->_hits = 0; }\n    FO_LTA_ANY_THREAD ptr<@> _other;", f"@::~@: it relies on _other._locker, {UNKNOWN_CALLER}", NOW.replace("Do()", "IsDestroyed()")),
    case("promise_behind_base", PLATE + "FO_SCRIPT_API void Job(ptr<@Plate> self) { self->Drop(); }", "_locker is used by a call of @Plate::Drop, but it is not held here"),
    case("promise_behind_base_with_mutex", PLATE + "FO_SCRIPT_API void Job(ptr<@Plate> self) { scoped_lock locker {self->_locker}; self->Drop(); }", ""),
    note("promise_of_constructor", "explicit @Note(ptr<@> desk) FO_TSA_REQUIRES(desk->_locker) : _desk {desk}, _count {desk->_hits} { }", "", NOTED.replace("{ @", "{ scoped_lock locker {self->_locker}; @")),
    note("promise_of_constructor_that_nobody_asks_for", "explicit @Note(ptr<@> desk) FO_TSA_REQUIRES(desk->_locker) : _desk {desk}, _count {desk->_hits} { }",
         UNASKED.replace("_locker", "self._locker").replace("@::Drop", "@Note::@Note")),
    # The same is asked of whoever runs a lambda, by its name or in another way
    desk("promise_of_lambda", "void Do() { auto drop {[this]() FO_TSA_REQUIRES(_locker) { auto undo {scope_exit([this]() FO_TSA_NO_ANALYSIS noexcept { _hits = 0; })}; }}; scoped_lock locker {_locker}; drop(); }", ""),
    desk("lambda_without_promise", "void Do() { auto drop {[this]() { auto undo {scope_exit([this]() FO_TSA_NO_ANALYSIS noexcept { _hits = 0; })}; }}; drop(); }", NEEDS),
    desk("promise_of_lambda_ends_with_it", "void Do() { auto drop {[this]() FO_TSA_REQUIRES(_locker) { }}; { scoped_lock locker {_locker}; drop(); } auto more {[this]() FO_TSA_NO_ANALYSIS { _hits = 0; }}; more(); }", NEEDS),
    desk("promise_of_lambda_that_nobody_asks_for", "void Do() FO_TSA_NO_ANALYSIS { auto drop {[this]() FO_TSA_REQUIRES(_locker) { _hits = 0; }}; drop(); }", NOT_HELD),
    desk("promise_of_this", "void Do() { scoped_lock locker {_locker}; Run([this]() FO_TSA_REQUIRES(this->_locker) { _hits = 0; }); }", ""),
    desk("promise_of_captured_object", "void Do() { ptr<@> desk {this}; scoped_lock locker {desk->_locker}; Run([desk]() FO_TSA_REQUIRES(desk->_locker) { desk->_hits = 0; }); }", ""),
    desk("promise_of_other_object", "void Do(ptr<@> other) { scoped_lock locker {_locker}; Run([other]() FO_TSA_REQUIRES(other->_locker) { other->_hits = 0; }); }", f"other.{NOT_HELD}", WITH_OTHER),
    desk("promise_behind_function_object", "void Do() { function<void()> drop {[this]() FO_TSA_REQUIRES(_locker) { _hits = 0; }}; drop(); }", NOT_HELD),
    desk("lambda_run_by_callee", "void Do() { Run([this]() FO_TSA_REQUIRES(_locker) { _hits = 0; }); }", NOT_HELD),
    desk("lambda_run_by_callee_with_mutex", "void Do() { scoped_lock locker {_locker}; Run([this]() FO_TSA_REQUIRES(_locker) { _hits = 0; }); }", ""),
    desk("lambda_run_by_algorithm", "bool Do() { vector<int> list {}; return any_of(list, [this](int item) FO_TSA_REQUIRES(_locker) { return _hits == item; }); }", NOT_HELD),
    desk("lambda_run_by_object", "void Do() { Finisher last {[this]() FO_TSA_REQUIRES(_locker) { _hits = 0; }}; scoped_lock locker {_locker}; }", NOT_HELD),
    desk("lambda_run_by_object_with_mutex", "void Do() { scoped_lock locker {_locker}; Finisher last {[this]() FO_TSA_REQUIRES(_locker) { _hits = 0; }}; }", ""),
    # What a guard runs at the end of its block has only the mutexes that were taken before the guard was made
    desk("ending", "void Do() { auto drop {scope_exit([this]() FO_TSA_REQUIRES(_locker) noexcept { _hits = 0; })}; }", NOT_HELD),
    desk("ending_before_mutex_is_free", "void Do() { scoped_lock locker {_locker}; auto drop {scope_exit([this]() FO_TSA_REQUIRES(_locker) noexcept { _hits = 0; })}; }", ""),
    desk("ending_after_mutex_is_free", "void Do() { auto drop {scope_exit([this]() FO_TSA_REQUIRES(_locker) noexcept { _hits = 0; })}; scoped_lock locker {_locker}; }", NOT_HELD),
    desk("ending_after_unlock", "void Do() { unique_lock locker {_locker}; auto drop {scope_exit([this]() FO_TSA_REQUIRES(_locker) noexcept { _hits = 0; })}; locker.unlock(); }", NOT_HELD),
    desk("ending_with_shared_mutex", "void Do() { shared_lock locker {_locker}; auto drop {scope_exit([this]() FO_TSA_REQUIRES(_locker) noexcept { _hits = 0; })}; }",
         "_locker is used by a lambda, but it is held only for reading where the lambda runs", lock="shared_mutex"),
    desk("ending_that_only_reads", "void Do() { int found {}; shared_lock locker {_locker}; auto look {scope_exit([this, &found]() FO_TSA_REQUIRES_SHARED(_locker) noexcept { found = _hits; })}; }",
         "", lock="shared_mutex"),
    desk("ending_after_failure", "void Do() { auto drop {scope_fail([this]() FO_TSA_REQUIRES(_locker) noexcept { _hits = 0; })}; scoped_lock locker {_locker}; Scripts(); }", NOT_HELD),
    desk("ending_after_failure_with_mutex", "void Do() { scoped_lock locker {_locker}; auto drop {scope_fail([this]() FO_TSA_REQUIRES(_locker) noexcept { _hits = 0; })}; Scripts(); }", ""),
    # When a callback runs later, the function that has made it holds nothing any more
    desk("later_promise", "void Do() { scoped_lock locker {_locker}; Post([this]() FO_TSA_REQUIRES(_locker) FO_DEFERRED { _hits = 0; }); }", NOT_LATER),
    desk("later_promise_in_field", "void Do() { _job = [this]() FO_TSA_REQUIRES(_locker) { _hits = 0; }; }\n    FO_LTA_NO_SCRIPTS function<void()> _job {};", NOT_LATER),
    desk("later_mutex", "void Do() { Post([this]() FO_DEFERRED { scoped_lock locker {_locker}; _hits = 0; }); }", ""),
    desk("later_change", "void Do() { scoped_lock locker {_locker}; Post([this]() FO_TSA_NO_ANALYSIS FO_DEFERRED { _hits = 0; }); }", NEEDS),
    # A lambda has a mark of its own, whatever the function around it has, and with it only what is held where it runs
    desk("marked_lambda", "void Do() { auto drop {[this]() FO_TSA_NO_ANALYSIS { _hits = 0; }}; drop(); }", NEEDS),
    desk("marked_generic_lambda", "void Do() { auto set {[this](auto value) FO_TSA_NO_ANALYSIS { _hits = value; }}; set(1); }", NEEDS),
    desk("lambda_in_marked_function", "void Do() FO_TSA_NO_ANALYSIS { auto drop {[this]() { _hits = 0; }}; drop(); }", NEEDS),
    desk("marked_lambda_with_mutex", "void Do() { auto drop {[this]() FO_TSA_NO_ANALYSIS { _hits = 0; }}; scoped_lock locker {_locker}; drop(); }", ""),
    desk("marked_lambda_called_again", "void Do() { auto drop {[this]() FO_TSA_NO_ANALYSIS { _hits = 0; }}; { scoped_lock locker {_locker}; drop(); } drop(); }", NEEDS),
    desk("marked_ending_after_mutex_is_free", "void Do() { auto drop {scope_exit([this]() FO_TSA_NO_ANALYSIS noexcept { _hits = 0; })}; scoped_lock locker {_locker}; }", NEEDS),
    desk("marked_ending_in_function_with_promise", "void Do() FO_TSA_REQUIRES(_locker) { auto drop {scope_exit([this]() FO_TSA_NO_ANALYSIS noexcept { _hits = 0; })}; }", "", NOW.replace("{ self", "{ scoped_lock locker {self->_locker}; self")),
    # Whoever changes a field with both marks holds the mutex and the lock of the entity, so either of them is enough to read it
    both("both_read_with_lock_of_entity", "int Do() const FO_TSA_NO_ANALYSIS { return _hits; }", "", NOW),
    both("both_read_with_mutex", "int Do() const { scoped_lock locker {_locker}; return _hits; }", ""),
    both("both_read_with_shared_mutex", "int Do() const FO_TSA_NO_ANALYSIS { shared_lock locker {_locker}; return _hits; }", "", lock="shared_mutex"),
    both("both_read_with_nothing", "int Do() const FO_TSA_NO_ANALYSIS { return _hits; }", UNCOVERED),
    both("both_read_after_scripts", "int Do() const FO_TSA_NO_ANALYSIS { return _hits; }", "uses self after scripts ran", NOW.replace("{ self", "{ Scripts(); self")),
    both("both_read_after_scripts_with_mutex", "int Do() const { scoped_lock locker {_locker}; return _hits; }", "", NOW.replace("{ self", "{ Scripts(); self")),
    both("both_change_with_both", "void Do() { scoped_lock locker {_locker}; _hits = 1; }", "", NOW),
    both("both_change_with_mutex", "void Do() { scoped_lock locker {_locker}; _hits = 1; }", UNCOVERED),
    both("both_change_with_lock_of_entity", "void Do() FO_TSA_NO_ANALYSIS { _hits = 1; }", NEEDS, NOW),
    both("both_change_with_shared_mutex", "void Do() FO_TSA_NO_ANALYSIS { shared_lock locker {_locker}; _hits = 1; }", ONLY_READING, NOW, lock="shared_mutex"),
    both("both_change_of_two", TAKE, "", WITH_OTHER),
    both("both_change_of_two_without_lock_of_other", TAKE, "without the lock of other, which @::Do needs", WITH_OTHER.replace("ValidateEntityAccess(other.get()); ", "")),
    both("both_in_constructor", "@() : _hits {1} { _hits++; }", NEEDS, MADE),
    both("both_in_constructor_with_mutex", "@() : _hits {1} { scoped_lock locker {_locker}; _hits++; }", "", MADE),
    both("both_in_other_class", "int Do() const FO_TSA_NO_ANALYSIS { return _hits; }", NEEDS, BEHIND, base=""),
    # Every way to something that may be changed along it is a change
    both("both_change_of_mutable", "void Do() const { scoped_lock locker {_locker}; _hits++; }", UNCOVERED, field="mutable int _hits"),
    both("both_change_by_method", "void Do() { scoped_lock locker {_locker}; _hits.clear(); }", UNCOVERED, field="vector<int> _hits"),
    both("both_read_by_method", "bool Do() { scoped_lock locker {_locker}; return _hits.empty(); }", "", field="vector<int> _hits"),
    both("both_read_of_optional", "int Do() { scoped_lock locker {_locker}; return *_hits; }", "", field="optional<int> _hits"),
    both("both_change_of_optional", "void Do() { scoped_lock locker {_locker}; *_hits = 1; }", UNCOVERED, field="optional<int> _hits"),
    both("both_change_through_pointer", "void Do() { scoped_lock locker {_locker}; int* hits {&_hits}; *hits = 1; }", UNCOVERED),
    both("both_change_through_capture", "void Do() { scoped_lock locker {_locker}; auto change {[&hits = _hits]() { hits = 1; }}; change(); }", UNCOVERED),
    both("both_change_in_loop", "void Do() { scoped_lock locker {_locker}; for (int& hit : _hits) { hit = 1; } }", UNCOVERED, field="vector<int> _hits"),
    both("both_read_in_loop", "void Do() { scoped_lock locker {_locker}; for (int hit : _hits) { if (hit > 1) { return; } } }", "", field="vector<int> _hits"),
    both("both_change_by_callee", "void Do() { scoped_lock locker {_locker}; Fill@(_hits); }\n    static void Fill@(int& hits) { hits = 1; }", UNCOVERED),
    both("both_read_by_callee", "void Do() { scoped_lock locker {_locker}; Look@(_hits); }\n    static int Look@(const int& hits) { return hits; }", ""),
    both("both_given_out", "int& Do() FO_TSA_NO_ANALYSIS { return _hits; }", NEEDS, NOW),
    both("both_given_out_to_read", "const int& Do() const FO_TSA_NO_ANALYSIS { return _hits; }", "", NOW),
    # What only one handle leads to is a part of the field with the handle
    both("both_read_behind_handle", "int Do() { scoped_lock locker {_locker}; return _hits->first; }", "", field="unique_ptr<pair<int, int>> _hits"),
    both("both_change_behind_handle", "void Do() { scoped_lock locker {_locker}; _hits->first = 1; }", UNCOVERED, field="unique_ptr<pair<int, int>> _hits"),
    # A pointer that is made of a counted handle leaves the handle as it is
    both("both_handle_lent", "void Do() { scoped_lock locker {_locker}; Writer writer {_hits}; writer.Put(); }", "", field="shared_ptr<Cable> _hits"),
    both("both_handle_given_out", "ptr<Cable> Do() FO_TSA_NO_ANALYSIS { return _hits; }", "", NOW, field="shared_ptr<Cable> _hits"),
    both("both_handle_given_out_later", "ptr<Cable> Do() FO_TSA_NO_ANALYSIS { return _hits; }", UNCOVERED, field="shared_ptr<Cable> _hits"),
    both("both_handle_replaced", "void Do() { scoped_lock locker {_locker}; _hits = shared_ptr<Cable> {}; }", UNCOVERED, field="shared_ptr<Cable> _hits"),
    both("both_handle_taken", "shared_ptr<Cable> Do() { scoped_lock locker {_locker}; return exchange(_hits, shared_ptr<Cable> {}); }", UNCOVERED, field="shared_ptr<Cable> _hits"),
]


def findings_of(root: Path, cases: list[tuple[str, str, str]]) -> dict[str, list[dict[str, str]]]:
    return find_by_case(root, cases, {*LOCK_RULES, "UnfollowedEntityCode"}, HEADER, LIBRARY)


@pytest.fixture(scope="module")
def mutex_findings(tooling, tmp_path_factory) -> dict[str, list[dict[str, str]]]:  # noqa: F811
    return findings_of(tmp_path_factory.mktemp("entity-mutexes"), CASES)


@pytest.mark.parametrize("name, expected", [(name, expected) for name, _body, expected in CASES], ids=[case[0] for case in CASES])
def test_mutex(mutex_findings, name: str, expected: str) -> None:
    messages = [row["message"] for row in mutex_findings[name]]

    if expected:
        assert len(messages) == 1 and expected in messages[0], messages
    else:
        assert messages == []


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, "-q"]))
