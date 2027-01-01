"""Tests for the memory rule of the entity-lifetime audit: what names an entity for later has to keep it in memory."""

from __future__ import annotations

import re
import sys

import pytest

from test_native_source_audit_entity_lifetime import run_audit, tooling, write_tree  # noqa: F401
from test_native_source_audit_entity_locks import CONTAINERS, LOCKS_HEADER, find_by_case, with_counted_registry


# A lock knows the entity that it is a part of, whoever has a part of an entity may give it away, and the registry counts what it lists
CHANGES = {
    "class EntityLock { };\n": r'''class ServerEntity;
#define STAYS(Name) Name(const Name&) = delete; Name(Name&&) = delete; void operator=(const Name&) = delete; void operator=(Name&&) = delete;
class EntityLock
{
public:
    explicit EntityLock(ServerEntity* owner) : _owner {owner} { }
    STAYS(EntityLock)
    nptr<ServerEntity> GetOwner() const { return _owner; }
    const nptr<ServerEntity> _owner;
};
''',
    "    Properties _props {};\n": r'''    Properties* GetProps() { return &_props; }
    const Properties* GetProps() const { return &_props; }
    Properties _props {};
''',
}

HEADER = with_counted_registry(LOCKS_HEADER)

for before, after in CHANGES.items():
    assert HEADER.count(before) == 1
    HEADER = HEADER.replace(before, after)

HEADER += r'''
template<typename T> struct refcount_ptr
{
    refcount_ptr(ptr<T> value) : _value {value.get()} { }
    T* operator->() const { return _value; }
    T* get() const { return _value; }
    T* _value {};
};
template<typename T> struct shared_ptr
{
    T* operator->() const { return _value; }
    T* _value {};
};
template<typename... T> struct variant { };
template<typename T> struct span { span(const vector<T>& list); };
struct in_place_t { };
template<typename T> struct optional { template<typename... Args> explicit optional(in_place_t, Args... args); };
template<typename T> refcount_ptr<T> count_ref(ptr<T> value) { return refcount_ptr<T> {value}; }
class FO_LTA_NEVER_DESTROYED ProtoEntity : public Entity { };
class FO_LTA_NEVER_DESTROYED StaticItem : public Item { };
struct Sight
{
    int Range {};
    nptr<Critter> Watcher {};
};
struct LongSight : Sight
{
    int More {};
};
struct SightOfLock
{
    int Range {};
    nptr<EntityLock> Lock {};
};
struct MarkedSight
{
    int Range {};
    FO_LTA_PROVIDES_COVER nptr<Critter> Watcher {};
};
template<typename T> class Slot
{
public:
    T* _value {};
};
class Squad
{
public:
    mutex _lock {};
    vector<ptr<Critter>> _members FO_TSA_GUARDED_BY(_lock) {};
};
class CountedSquad
{
public:
    mutex _lock {};
    vector<refcount_ptr<Critter>> _members FO_TSA_GUARDED_BY(_lock) {};
};
class ClosedSquad
{
    vector<ptr<Critter>> _members {};
};
template<typename T> T Pick(T one, T other) { return one > other ? one : other; }
template<typename... Args> class Announcer
{
public:
    void Tell(Args... args);
    int _count {};
};
'''

# What the library of the other tests does without
LIBRARY = r'''
template<typename T> struct shared_ptr;
template<typename T> struct unique_ptr { T* get() const; T* operator->() const; };
template<typename T, typename... Args> unique_ptr<T> make_unique(Args&&... args);
template<typename T> struct enable_shared_from_this { shared_ptr<T> shared_from_this() const; };
template<typename T> struct weak_ptr { shared_ptr<T> lock() const; };
template<typename T, typename... Args> ptr<T> make_raw(Args&&... args);
template<typename T> struct unique_arr_ptr { T& operator[](int index) const; };
template<typename T> unique_arr_ptr<T> make_unique_arr(int count);
class safe_alloc
{
public:
    template<typename T, typename... Args> static unique_ptr<T> make_unique(Args&&... args);
    template<typename T> static T* make_raw_arr(int count);
};
template<typename T, int BlockBytes> class basic_deque { public: T** _blocks {}; };
template<typename T, int BlockBytes = 512> using deque = basic_deque<T, BlockBytes>;
class thread
{
public:
    thread();
    template<typename Job, typename... Args> explicit thread(Job&& job, Args&&... args) { }
    bool joinable() const;
    void join();
    void detach();
};
class jthread
{
public:
    jthread();
    template<typename Job> explicit jthread(Job&& job) { }
    bool joinable() const;
    void join();
};
class timer { public: template<typename Job> void async_wait(Job job); };
class unique_lock { public: template<typename T> explicit unique_lock(T& locked); ~unique_lock(); void lock(); void unlock(); };
template<typename Job> thread run_thread(const char* name, Job job);
void* operator new(decltype(sizeof(0)) size, void* place) noexcept;
template<typename Job> void run_async(Job job);
template<typename T> void safe_call(const T& body) noexcept { try { body(); } catch (...) { } }
'''

FIELD = "names an entity and nothing keeps that entity in memory"
VARIABLE = "outlives every call and names an entity that any thread may replace or release"
LATER = "this callback runs later and nothing keeps its"
LOOSE = "lets others copy or move its objects, and the callback would lead to the old one"
FOREIGN = "may give it something else than its own entity"
ENDS = "may give it something that ends, while its object can be copied or moved"
UNPAIRED = "@::Follow changes it at line"


def case(name: str, code: str, expected: str) -> tuple[str, str, str]:
    """A file in which an at sign begins the names of its own, because all files are one program."""

    return name, code.replace("@", f"Own_{name}"), expected.replace("@", f"Own_{name}")


def field(name: str, declaration: str, place: str, base: str = "ServerEntity") -> tuple[str, str, str]:
    """An object with a field ``_it``, and where the pointer in it is found, if at all."""

    return case(name, f"class @ : public {base} {{ public: {declaration} }};\nvoid Job(ptr<@> keeper) {{ }}", place and f"@::{place} {FIELD}: nobody counts it")


LOOK = "class FO_LTA_ENTITY_STORAGE @Look { public: explicit @Look(Properties* props) : _it {props} { } STAYS(@Look) const ptr<Properties> _it; };\n"
EMPTY_LOOK = LOOK.replace("public: ", "public: @Look() { } ").replace("const ptr<Properties> _it;", "const nptr<Properties> _it {};")
PROPS = "class FO_LTA_ENTITY_STORAGE @Props { public: explicit @Props(const Properties* base) : _it {base} { } const nptr<const Properties> _it; };\n"

CLOCK = "class @ { public: @() = default; STAYS(@) void Start() { Post([this]() { _ticks++; }); } int _ticks {}; };\n"
RING = "void Ring() { scoped_lock locker {_locker}; if (_body) { _body(); } }"
DROP = "void Drop() { scoped_lock locker {_locker}; _body = {}; }"
LINE_ALONE = f"class @Line {{ public: void Listen(function<void()> body) {{ scoped_lock locker {{_locker}}; _body = body; }} {DROP} {RING} mutex _locker {{}}; function<void()> _body FO_TSA_GUARDED_BY(_locker) {{}}; }};\n"
UNDO = "auto undo {scope_fail([this]() noexcept { _line->Drop(); })}; "
LISTEN = "_line->Listen([this]() { _ticks++; }); "
LINE = LINE_ALONE + "class @ { public: STAYS(@) explicit @(ptr<@Line> line) : _line {line} { " + UNDO + LISTEN + "} "
WAY = "FO_LTA_ANY_THREAD ptr<@Line> _line; int _ticks {}; };"
TAKEN = LINE + "~@() { _line->Drop(); } "
OPEN = TAKEN.replace("STAYS(@) ", "")
CALLER = LINE_ALONE + "class @Base { public: STAYS(@Base) explicit @Base(ptr<@Line> line) : _line {line} { } virtual ~@Base() { _line->Drop(); } virtual void Tick() { _ticks++; } " \
    "void Start() { _line->Listen([this]() { Tick(); }); } " + WAY + "\nclass @ : public @Base { public: explicit @(ptr<@Line> line) : @Base(line) { } int _more {}; void Tick() override { _more++; } "
CHECK = "void Check() { if (_ticks > 5) { throw 1; } } "
RUN = "_worker = run_thread(\"\", [this]() { _ticks++; }); "
WAIT = "if (_worker.joinable()) { _worker.join(); } "
WAIT_IF_IT_FAILS = f"auto undo {{scope_fail([this]() noexcept {{ {WAIT}}})}}; "
REFUSE = "if (_worker.joinable()) { throw 1; } "
START = f"void Start() {{ {REFUSE}{RUN}}} "
END = f"~@() {{ {WAIT}}} "
HOLD = "scoped_lock locker {_locker}; "
KEEP = "void Start() { @Job = [this]() { _ticks++; }; } "
JOBS = "void Start() { @Jobs.emplace_back([this]() { _ticks++; }); } vector<function<void()>> @Jobs {}; "
RUNNER = f"class @Base {{ public: @Base() = default; STAYS(@Base) virtual ~@Base() {{ Stop(); }} virtual void Stop() {{ {WAIT}}} virtual void Tick() {{ _ticks++; }} void Start() {{ {REFUSE}_worker = run_thread(\"\", [this]() {{ Tick(); }}); }} " \
    "thread _worker {}; function<void()> @Job {}; int _ticks {}; };\nclass @ : public @Base { public: int _more {}; "
MADE = "struct @ { int Ticks {}; function<void()> @Call {}; };\nclass @Tower { public: void Start(); vector<unique_ptr<@>> _clocks {}; function<void()> _last {}; };\n" \
    "void @Tower::Start() { unique_ptr<@> own {make_unique<@>()}; ptr<@> place {own.get()}; "

OWN_LOCK = "class @ : public ServerEntity { public: @() : _it {&_own} { } STAYS(@) EntityLock _own {this}; FO_LTA_ANY_THREAD nptr<EntityLock> _it; "
LOCK = "FO_LTA_ANY_THREAD nptr<EntityLock> _it {}; "
OWNER = "FO_LTA_ANY_THREAD refcount_nptr<ServerEntity> _owner {nullptr}; "
NOBODY = "refcount_nptr<ServerEntity> {nullptr}"
COUNT = f"_owner = owner != this ? try_hold_ref(owner.get()) : {NOBODY};"


def worker(name: str, members: str, expected: str = f"{LATER} this", after: str = "", stays: str = "STAYS(@) ") -> tuple[str, str, str]:
    """An object with a thread in a field, and what it does with that."""

    begin = stays if re.search(r"(?<!~)@\(\)", members) else f"@() = default; {stays}"
    return case(name, f"class @ {{ public: {begin}{members}{CHECK}thread _worker {{}}; int _ticks {{}}; }};\n{after}", expected)


def own_job(name: str, members: str, expected: str = f"{LATER} this", before: str = "", after: str = "", stays: str = "STAYS(@) ") -> tuple[str, str, str]:
    """An object that keeps a callback of its own in a field, and what else it does with that; the rule knows such a field by its name alone."""

    return case(name, f"{before}class @ {{ public: @() = default; {stays}{members}function<void()> @Job {{}}; int _ticks {{}}; }};\n{after}", expected)


def in_switch(name: str, first: str, second: str, expected: str = f"{LATER} this") -> tuple[str, str, str]:
    """An object with a thread that a switch waits for and starts."""

    return worker(name, f"{END}void Stop() {{ {WAIT}}} void Set(int mode) {{ switch (mode) {{ case 0: {first}case 1: {second}break; default: break; }} }} ", expected)


def shared(name: str, start: str, expected: str = f"{LATER} this") -> tuple[str, str, str]:
    """An object whose thread has a mutex, because several threads start and end it."""

    fields = "mutex _locker {}; mutex _other {}; int _count FO_TSA_GUARDED_BY(_other) {}; thread _worker FO_TSA_GUARDED_BY(_locker) {}; weak_ptr<int> _client {}; int _ticks {};"
    return case(name, f"class @ {{ public: @() = default; STAYS(@) ~@() {{ {HOLD}{WAIT}}} void Stop() {{ {HOLD}{WAIT}}} void Start() {{ {start}}} {fields} }};", expected)


def written(name: str, change: str, expected: str = "@::_it {FIELD}: @::Sneak changes it at line 4") -> tuple[str, str, str]:
    """An entity that has a pointer to its own lock and a method that may change it."""

    code = f"struct @Slot {{ nptr<EntityLock>& Place; }};\n{OWN_LOCK}nptr<EntityLock> _other FO_LTA_PROVIDES_COVER {{}};\nvoid Sneak(nptr<EntityLock> lock) {{ {change} }} }};"
    return case(name, code, expected.replace("{FIELD}", FIELD))


def pair(name: str, change: str, expected: str, fields: str = LOCK + OWNER, stays: str = "STAYS(@)", owner: str = "lock ? lock->GetOwner() : nullptr") -> tuple[str, str, str]:
    """An entity that keeps a lock which may belong to another entity, with a counted handle of that entity beside it."""

    follow = f"void Follow(nptr<EntityLock> lock, ptr<ServerEntity> other, ptr<@> pet) {{ nptr<ServerEntity> owner {{{owner}}}; {change} }}"
    return case(name, f"class @ : public ServerEntity {{ public: @() {{ }} {stays} {follow} {fields} }};", expected and f"@::_it {FIELD}: {expected}")


# Name of the case, functions of its file, text that the only expected finding must contain (empty for a clean file)
CASES = [
    # Fields of entities
    field("field", "nptr<Critter> _it {};", "_it"),
    field("field_raw", "Critter* _it {};", "_it"),
    field("field_const", "nptr<const Critter> _it {};", "_it"),
    field("field_atomic", "atomic<Critter*> _it {};", "_it"),
    field("field_list", "vector<ptr<Critter>> _it {};", "_it"),
    field("field_map", "unordered_map<int, ptr<Critter>> _it {};", "_it"),
    field("field_counted", "vector<refcount_ptr<Critter>> _it {};", ""),
    # Clang names a queue of the engine by the class that ``deque`` stands for
    field("field_queue", "deque<ptr<Critter>> _it {};", "_it"),
    field("field_queue_counted", "deque<refcount_ptr<Critter>> _it {};", ""),
    field("field_marked", "FO_LTA_PROVIDES_COVER vector<ptr<Critter>> _it {};", ""),
    field("field_of_holder", "FO_LTA_HOLDER_COVER nptr<Map> _it {};", ""),
    field("field_guarded", "mutex _lock {}; vector<ptr<Critter>> _it FO_TSA_GUARDED_BY(_lock) {};", "_it"),
    field("field_id", "int _it {};", ""),
    field("field_address", "atomic<const void*> _it {};", ""),
    field("field_engine", "Server* _it {};", ""),
    # Prototypes stay for the whole session, but other entities without an end of their own go with the last handle that counts them
    field("field_static_item", "vector<ptr<StaticItem>> _it {};", "_it"),
    field("field_static_item_counted", "vector<refcount_ptr<StaticItem>> _it {};", ""),
    field("field_prototype", "vector<ptr<ProtoEntity>> _it {};", ""),
    case("field_static_item_heir", "class @Rock : public StaticItem { };\nclass @ : public ServerEntity { public: nptr<@Rock> _it {}; };\nvoid Job(ptr<@> keeper) { }", f"@::_it {FIELD}"),
    case("field_prototype_heir", "class @Plan : public ProtoEntity { };\nclass @ : public ServerEntity { public: nptr<@Plan> _it {}; };\nvoid Job(ptr<@> keeper) { }", ""),
    # The same through what the entity has in itself
    field("field_record", "Sight _it {};", "_it (Sight::Watcher)"),
    field("field_record_list", "unordered_map<int, Sight> _it {};", "_it (Sight::Watcher)"),
    field("field_record_marked", "unordered_map<int, MarkedSight> _it {};", ""),
    field("field_object", "unique_ptr<Squad> _it {};", "_it (Squad::_members)"),
    field("field_object_counted", "unique_ptr<CountedSquad> _it {};", ""),
    field("field_object_elsewhere", "ClosedSquad* _it {};", ""),
    field("field_signature", "Announcer<ptr<Critter>> _it {};", ""),
    field("field_callback", "function<void(ptr<Critter>)> _it {};", ""),
    field("field_array", "nptr<Critter> _it[2] {};", "_it"),
    field("field_base", "vector<LongSight> _it {};", "_it (Sight::Watcher)"),
    field("field_nested", "unordered_map<int, vector<ptr<Critter>>> _it {};", "_it"),
    field("field_shared", "shared_ptr<Squad> _it {};", "_it (Squad::_members)"),
    field("field_template", "Slot<Critter> _it {};", "_it (Slot::_value)"),
    field("field_template_number", "Slot<int> _it {};", ""),
    field("field_variant", "variant<ptr<Item>, ptr<Critter>> _it {};", "_it"),
    field("field_union", "union Choice { Critter* Who; int Number; }; Choice _it {};", "_it (Choice::Who)"),
    field("field_union_in_record", "struct Choice { union { Critter* Who; int Number; }; }; Choice _it {};", "_it (Choice::Who)"),
    field("field_pointer_to_record", "const Sight* _it {};", "_it"),
    # Another file tells what its class names
    case("field_elsewhere", "struct Elsewhere;\nclass @ : public ServerEntity { public: unique_ptr<Elsewhere> _it {}; };", f"@::_it (Elsewhere::Who) {FIELD}: nobody counts it"),
    case("field_elsewhere_list", "struct ElsewhereList;\nclass @ : public ServerEntity { public: unique_ptr<ElsewhereList> _it {}; };", f"@::_it (ElsewhereList::Items) {FIELD}: nobody counts it"),
    case("field_elsewhere_counted", "struct ElsewhereCounted;\nclass @ : public ServerEntity { public: unique_ptr<ElsewhereCounted> _it {}; };", ""),
    ("elsewhere", "struct Elsewhere { atomic<Critter*> Who {}; };\nstruct ElsewhereList { const vector<refcount_ptr<Item>>* const Items {}; };\nstruct ElsewhereCounted { const refcount_ptr<Critter> Who; };", ""),
    # A part of another entity
    field("part_lock", "nptr<EntityLock> _it {};", "_it"),
    field("part_lock_in_record", "unordered_map<int, SightOfLock> _it {};", "_it (SightOfLock::Lock)"),
    field("part_properties", "Properties* _it {};", "_it"),
    field("part_list", "const vector<ptr<Item>>* _it {};", "_it"),
    field("part_counted_list", "const vector<refcount_ptr<Item>>* _it {};", "_it"),
    field("part_view_of_list", "vector<span<refcount_ptr<Item>>> _it {};", "_it"),
    # Objects that outlive a call without being entities
    field("engine_field", "vector<ptr<Critter>> _it {};", "_it", "Server"),
    field("engine_part", "nptr<EntityLock> _it {};", "_it", "Server"),
    field("prototype_field", "nptr<Critter> _it {};", "_it", "ProtoEntity"),
    field("prototype_field_counted", "vector<refcount_ptr<Critter>> _it {};", "", "ProtoEntity"),
    field("prototype_field_static_item", "vector<ptr<StaticItem>> _it {};", "_it", "ProtoEntity"),
    field("prototype_field_prototype", "vector<ptr<ProtoEntity>> _it {};", "", "ProtoEntity"),
    field("static_item_field", "nptr<Critter> _it {};", "_it", "StaticItem"),
    field("static_item_field_prototype", "nptr<ProtoEntity> _it {};", "", "StaticItem"),
    case("heap_object", "class @ { public: vector<ptr<Critter>> _it {}; };\nvoid Job() { auto made {make_refcounted<@>()}; }", f"@::_it {FIELD}"),
    case("heap_object_new", "class @ { public: nptr<Critter> _it {}; };\nvoid Job() { auto* made {new @ {}}; }", f"@::_it {FIELD}"),
    case("heap_object_raw", "class @ { public: nptr<Critter> _it {}; };\nvoid Job() { auto made {make_raw<@>()}; }", f"@::_it {FIELD}"),
    case("heap_array", "class @ { public: nptr<Critter> _it {}; };\nvoid Job() { auto made {make_unique_arr<@>(4)}; }", f"@::_it {FIELD}"),
    case("heap_list", "class @ { public: nptr<Critter> _it {}; };\nvoid Job() { auto made {make_refcounted<vector<@>>()}; }", f"@::_it {FIELD}"),
    case("heap_base", "class @ { public: nptr<Critter> _it {}; };\nclass @Heir : public @ { };\nvoid Job() { auto made {make_refcounted<@Heir>()}; }", f"@::_it {FIELD}"),
    case("heap_counted", "class @ { public: vector<refcount_ptr<Critter>> _it {}; };\nvoid Job() { auto made {make_refcounted<@>()}; }", ""),
    # For a factory that is a method only its result tells what it makes
    case("heap_object_by_method", "class @ { public: vector<ptr<Critter>> _it {}; };\nvoid Job() { auto made {safe_alloc::make_unique<@>()}; }", f"@::_it {FIELD}"),
    case("heap_object_by_method_counted", "class @ { public: vector<refcount_ptr<Critter>> _it {}; };\nvoid Job() { auto made {safe_alloc::make_unique<@>()}; }", ""),
    case("heap_object_by_address_of_factory", "class @ { public: explicit @(ptr<Critter> cr) : _it {cr} { } ptr<Critter> _it; };\n"
        "void Job(ptr<Critter> cr) { auto make {&safe_alloc::make_unique<@, ptr<Critter>&>}; auto made {make(cr)}; }", ""),
    case("heap_object_by_method_in_template", "class @ { public: vector<ptr<Critter>> _it {}; };\ntemplate<typename T> void @Make() { auto made {safe_alloc::make_unique<T>()}; }\n"
        "void Job() { @Make<@>(); }", f"@::_it {FIELD}"),
    case("heap_array_by_method", "class @ { public: nptr<Critter> _it {}; };\nvoid Job() { auto* made {safe_alloc::make_raw_arr<@>(4)}; }", f"@::_it {FIELD}"),
    ("heap_handles_by_method", "void Job(ptr<Critter> cr) { auto made {safe_alloc::make_unique<vector<ptr<Critter>>>()}; made->emplace_back(cr); }", ""),
    ("heap_handles_by_new", "void Job(ptr<Critter> cr) { auto* made {new vector<ptr<Critter>> {}}; made->emplace_back(cr); }", ""),
    ("heap_handle_by_new", "void Job(ptr<Critter> cr) { auto* made {new nptr<Critter> {cr}}; }", ""),
    ("heap_handle_by_new_in_parentheses", "void Job(ptr<Critter> cr) { auto* made {new (nptr<Critter>) {cr}}; }", ""),
    # Whoever has the memory answers for what is made there
    ("heap_handle_in_place", "void Job(void* place, ptr<Critter> cr) { new (place) nptr<Critter> {cr}; }", ""),
    ("heap_list_in_place", "void Job(void* place) { ::new (static_cast<void*>(place)) vector<ptr<Critter>> {}; }", ""),
    ("heap_static_items", "void Job() { auto made {safe_alloc::make_unique<vector<ptr<StaticItem>>>()}; }", ""),
    ("heap_queue", "void Job() { auto made {safe_alloc::make_unique<deque<ptr<Critter>>>()}; }", ""),
    ("heap_prototypes_by_new", "void Job() { auto* made {new vector<ptr<ProtoEntity>> {}}; }", ""),
    case("base_of_entity", "class @ { public: nptr<Critter> _it {}; };\nclass @Heir : public ServerEntity, public @ { };", f"@::_it {FIELD}"),
    case("base_of_engine", "class @ { public: nptr<Critter> _it {}; };\nclass @Heir : public Server, public @ { };", f"@::_it {FIELD}"),
    case("base_of_plan", "class @ { public: nptr<Critter> _it {}; };\nclass @Heir : public ProtoEntity, public @ { };", f"@::_it {FIELD}"),
    case("object_of_call", "class @ { public: vector<ptr<Critter>> _it {}; };\nvoid Job(ptr<Critter> cr) { @ made {}; made._it.emplace_back(cr); }", ""),
    # A single handle that constructors alone fill may lead to the entity that its own object is a part of
    case("own_lock", "class @ : public ServerEntity { public: @() { } STAYS(@) EntityLock _own {this}; const nptr<EntityLock> _it {&_own}; };", ""),
    case("own_lock_changeable", "class @ : public ServerEntity { public: @() { } STAYS(@) EntityLock _own {this}; nptr<EntityLock> _it {&_own}; };", f"@::_it {FIELD}: nobody counts it"),
    case("own_properties", "class @ : public ServerEntity { public: @() : _it {GetProps()} { } STAYS(@) FO_LTA_ANY_THREAD ptr<Properties> _it; };", ""),
    case("own_properties_movable", "class @ : public ServerEntity { public: @() : _it {GetProps()} { } FO_LTA_ANY_THREAD ptr<Properties> _it; };", f"@::_it {FIELD}: @::@ {ENDS}"),
    case("own_after_other_constructor", "class @ : public ServerEntity { public: @() : @ {5} { } explicit @(int count) : _it {GetProps()} { } STAYS(@) const ptr<Properties> _it; };", ""),
    case("own_look", LOOK + "class @ : public ServerEntity { public: @() : _look {GetProps()} { } @Look _look; };", ""),
    case("own_look_as_base", LOOK + "class @ : public ServerEntity, public @Look { public: @() : @Look {GetProps()} { } };", ""),
    case("own_or_foreign", "class @ : public ServerEntity { public: explicit @(ptr<Critter> cr) : _it {Choose(cr)} { } STAYS(@) const ptr<Properties> _it; "
        "Properties* Choose(nptr<Critter> cr) { if (cr) { return cr->GetProps(); } return GetProps(); } };", f"@::_it {FIELD}: @::@ {FOREIGN}"),
    case("foreign_lock", "class @ : public ServerEntity { public: explicit @(ptr<Critter> cr) : _it {cr->GetEntityLock()} { } STAYS(@) const nptr<EntityLock> _it; };", f"@::_it {FIELD}: @::@ {FOREIGN}"),
    case("foreign_look", LOOK + "class @ : public ServerEntity { public: explicit @(ptr<Critter> cr) : _look {cr->GetProps()} { } @Look _look; };\n"
        "void Job(ptr<Critter> cr) { auto* made {new @ {cr}}; }", f"@Look::_it {FIELD}: Job_foreign_look {FOREIGN}"),
    case("foreign_look_by_default", "Properties* @Common();\nclass FO_LTA_ENTITY_STORAGE @Look { public: explicit @Look(Properties* props = @Common()) : _it {props} { } STAYS(@Look) const ptr<Properties> _it; };\n"
        "class @ : public ServerEntity { public: @() : _look {} { } @Look _look; };", f"@Look::_it {FIELD}: @::@ {FOREIGN}"),
    case("foreign_look_on_heap", LOOK + "void Job(ptr<Critter> cr) { auto* look {new @Look {cr->GetProps()}}; }", f"@Look::_it {FIELD}: Job_foreign_look_on_heap {FOREIGN}"),
    case("foreign_look_in_list", LOOK + "void Job(ptr<Critter> cr, vector<@Look>& looks) { looks.emplace_back(cr->GetProps()); }", f"@Look::_it {FIELD}: Job_foreign_look_in_list {FOREIGN}"),
    case("foreign_look_of_library", LOOK + "void Job(ptr<Critter> cr) { optional<@Look> look {in_place_t {}, cr->GetProps()}; }", ""),
    case("look_of_call", LOOK + "void Job(ptr<Critter> cr) { @Look look {cr->GetProps()}; }", ""),
    # Nothing stands for an engine there, because an engine has no end
    case("look_without_entity", LOOK.replace("ptr<Properties>", "nptr<Properties>") + "class @ : public ServerEntity { public: @() : _look {nullptr} { } @Look _look; };", f"@Look::_it {FIELD}: @::@ {FOREIGN}"),
    case("look_of_engine", LOOK.replace("ptr<Properties>", "nptr<Properties>") + "class @ : public Server { public: @() : _look {nullptr} { } @Look _look; };", ""),
    case("look_of_prototype", LOOK + "class @ : public ProtoEntity { public: @() : _look {GetProps()} { } @Look _look; };", ""),
    case("look_left_empty", EMPTY_LOOK + "class @ : public ServerEntity { public: @() : _look {} { } @Look _look; };", f"@Look::_it {FIELD}: @::@ {FOREIGN}"),
    case("look_left_empty_in_engine", EMPTY_LOOK + "class @ : public Server { public: @() : _look {} { } @Look _look; };", ""),
    # A change through a reference is one as well
    written("written", "nptr<EntityLock> copy {_it}; copy = lock;", ""),
    written("written_by_reference", "auto& slot {_it}; slot = lock;"),
    written("written_by_capture", "auto set {[&slot = _it, lock]() { slot = lock; }}; set();"),
    written("written_by_record", "@Slot slot {_it}; slot.Place = lock;"),
    written("written_by_choice", "(lock ? _it : _other) = lock;"),
    written("written_by_cast", "static_cast<nptr<EntityLock>&>(_it) = lock;"),
    case("written_by_helper", OWN_LOCK + "struct Grip { explicit Grip(@& own) : Place {own._it} { } nptr<EntityLock>& Place; }; };\n"
        "void Job(@& own, nptr<EntityLock> lock) { @::Grip grip {own}; grip.Place = lock; }", f"@::_it {FIELD}: Grip::Grip changes it at line 2"),
    case("written_by_second_name", OWN_LOCK + "nptr<EntityLock>& _name {_it}; };\nvoid Job(@& own, nptr<EntityLock> lock) { own._name = lock; }", f"@::_name {FIELD}: nobody counts it"),
    # Or to something without an end, wherever the object goes
    case("base_of_prototype", PROPS + "class @ : public ServerEntity { public: explicit @(nptr<const ProtoEntity> proto) : _own {proto ? proto->GetProps() : nullptr} { } @Props _own; };\n"
        "void Job(ptr<const ProtoEntity> proto) { @Props copy {proto->GetProps()}; }", ""),
    case("base_of_critter", PROPS + "class @ : public ServerEntity { public: explicit @(nptr<const Critter> cr) : _own {cr ? cr->GetProps() : nullptr} { } @Props _own; };\n"
        "void Job(ptr<const Critter> cr) { auto* made {new @ {cr}}; }", f"@Props::_it {FIELD}: Job_base_of_critter {ENDS}"),
    case("base_of_critter_in_loop", PROPS + "void Job(unordered_map<int, ptr<Critter>>& critters) { for (auto& [id, cr] : critters) { @Props copy {cr->GetProps()}; } }", f"@Props::_it {FIELD}: Job_base_of_critter_in_loop {ENDS}"),
    case("base_of_critter_in_call", PROPS + "void Job(ptr<const Critter> cr) { @Props copy {cr->GetProps()}; }", f"@Props::_it {FIELD}: Job_base_of_critter_in_call {ENDS}"),
    case("base_of_critter_by_method", PROPS + "void Job(ptr<const Critter> cr) { auto made {safe_alloc::make_unique<@Props>(cr->GetProps())}; }",
        f"@Props::_it {FIELD}: Job_base_of_critter_by_method {ENDS}"),
    case("base_of_prototype_by_method", PROPS + "void Job(ptr<const ProtoEntity> proto) { auto made {safe_alloc::make_unique<@Props>(proto->GetProps())}; }", ""),
    # A static item has no lock either, but it goes with the last handle that counts it
    case("base_of_static_item", PROPS + "void Job(ptr<const StaticItem> item) { auto made {safe_alloc::make_unique<@Props>(item->GetProps())}; }", f"@Props::_it {FIELD}: Job_base_of_static_item {ENDS}"),
    case("base_of_static_item_in_field", PROPS + "class @ : public ServerEntity { public: void Copy() { auto made {safe_alloc::make_unique<@Props>(_stone->GetProps())}; } refcount_ptr<const StaticItem> _stone; };",
        f"@Props::_it {FIELD}: @::Copy {ENDS}"),
    case("base_of_static_item_itself", PROPS + "class @ : public StaticItem { public: void Copy() { auto made {safe_alloc::make_unique<@Props>(GetProps())}; } };", f"@Props::_it {FIELD}: @::Copy {ENDS}"),
    case("base_of_critter_in_new_record", PROPS + "struct @Pack { int Number; @Props Own; };\n"
        "void Job(ptr<const Critter> cr) { auto pack {safe_alloc::make_unique<@Pack>(1, cr->GetProps())}; }", f"@Props::_it {FIELD}: Job_base_of_critter_in_new_record {ENDS}"),
    case("base_of_prototype_in_new_record", PROPS + "struct @Pack { int Number; @Props Own; };\n"
        "void Job(ptr<const ProtoEntity> proto) { auto pack {safe_alloc::make_unique<@Pack>(1, proto->GetProps())}; }", ""),
    case("static_item_by_constructor", "class @ : public ServerEntity { public: explicit @(ptr<StaticItem> item) : _it {item} { } const ptr<StaticItem> _it; };\n"
        "void Job(ptr<StaticItem> item) { auto* made {new @ {item}}; }", f"@::_it {FIELD}: Job_static_item_by_constructor {ENDS}"),
    case("prototype_by_constructor", "class @ : public ServerEntity { public: explicit @(ptr<ProtoEntity> proto) : _it {proto} { } const ptr<ProtoEntity> _it; };\n"
        "void Job(ptr<ProtoEntity> proto) { auto* made {new @ {proto}}; }", ""),
    # A counted handle of the same entity beside it
    pair("pair", f"_it = lock; {COUNT}", ""),
    pair("pair_counted_first", f"{COUNT} _it = lock;", ""),
    pair("pair_always_counted", "_it = lock; _owner = try_hold_ref(owner.get());", ""),
    pair("pair_not_counted", f"_it = lock; _owner = {NOBODY};", UNPAIRED),
    pair("pair_with_another", "_it = lock; _owner = try_hold_ref(other.get());", UNPAIRED),
    pair("pair_beside_another", f"_it = lock; pet->{COUNT}", UNPAIRED),
    pair("pair_counted_for_other", f"_it = lock; _owner = owner != other ? try_hold_ref(owner.get()) : {NOBODY};", UNPAIRED),
    pair("pair_counted_for_own", f"_it = lock; _owner = owner == this ? try_hold_ref(owner.get()) : {NOBODY};", UNPAIRED),
    pair("pair_maybe_counted", f"_it = lock; {COUNT}", UNPAIRED, owner="other->IsDestroyed() ? nullptr : lock->GetOwner()"),
    pair("pair_apart", f"_it = lock; if (!lock) {{ return; }} {COUNT}", UNPAIRED),
    pair("pair_changed_again", f"_it = lock; {COUNT}", UNPAIRED, LOCK + OWNER + "void Sneak(nptr<EntityLock> lock) { _it = lock; }"),
    pair("pair_released", f"_it = lock; {COUNT}", UNPAIRED, LOCK + OWNER + f"void Part() {{ _owner = {NOBODY}; }}"),
    pair("pair_given_away", f"_it = lock; {COUNT}", UNPAIRED, LOCK + OWNER + "void Give() { nptr<EntityLock>* slot {&_it}; }"),
    pair("pair_filled", f"_it = lock; {COUNT}", UNPAIRED, LOCK.replace("{}", "{Critter {}.GetEntityLock()}") + OWNER),
    pair("pair_without_mark", f"_it = lock; {COUNT}", "nobody counts it", (LOCK + OWNER).replace("FO_LTA_ANY_THREAD ", "")),
    pair("pair_movable", f"_it = lock; {COUNT}", UNPAIRED, stays=""),
    # Variables that outlive every call
    ("static_object", "void Job(ptr<Critter> cr) { static Squad squad {}; squad._members.emplace_back(cr); }", f"squad {VARIABLE}"),
    ("static_lock", "void Job(ptr<Critter> cr) { static nptr<EntityLock> last {}; last = cr->GetEntityLock(); }", f"last {VARIABLE}"),
    ("static_own_lock", "void Job(ptr<Critter> cr) { static EntityLock lock {cr.get()}; }", f"lock {VARIABLE}"),
    ("static_of_thread", "static thread_local Squad SquadOfThread {};\nvoid Job(ptr<Critter> cr) { SquadOfThread._members.emplace_back(cr); }", f"SquadOfThread {VARIABLE}"),
    ("static_callback", "void Job(ptr<Map> map) { static function<bool()> ask {[map]() { return map->IsDestroyed(); }}; }", f"{LATER} map"),
    ("static_callback_of_thread", "void Job(ptr<Map> map) { static thread_local function<bool()> ask {[map]() { return map->IsDestroyed(); }}; }", f"{LATER} map"),
    ("static_callback_counted", "void Job(ptr<Map> map) { static function<bool()> ask {[map = count_ref(map)]() { return map->IsDestroyed(); }}; }", ""),
    ("static_lambda", "void Job(ptr<Map> map) { static auto ask {[map = count_ref(map)]() { return map->IsDestroyed(); }}; ask(); }", f"ask {VARIABLE}"),
    ("static_lambda_without_captures", "void Job(ptr<Map> map) { static auto ask {[](ptr<Map> given) { return given->IsDestroyed(); }}; ask(map); }", ""),
    ("static_of_call", "void Job(ptr<Critter> cr) { Squad squad {}; squad._members.emplace_back(cr); }", ""),
    # Callbacks
    ("later", "FO_SCRIPT_API void Job(ptr<Map> self) { Post([self]() { if (self->IsDestroyed()) { return; } }); }", f"{LATER} self"),
    ("later_counted", "FO_SCRIPT_API void Job(ptr<Map> self) { Post([self = count_ref(self)]() { if (self->IsDestroyed()) { return; } }); }", ""),
    ("later_list", "FO_SCRIPT_API void Job(vector<ptr<Map>> maps) { Post([maps]() { for (auto map : maps) { if (map->IsDestroyed()) { return; } } }); }", f"{LATER} maps"),
    ("later_inside", "FO_SCRIPT_API void Job(ptr<Map> self) { Post([self]() { auto ask {[&self]() { return self->IsDestroyed(); }}; if (ask()) { return; } }); }", f"{LATER} self"),
    ("later_own", "FO_SCRIPT_API void Job(ptr<Server> server) { Post([]() { ptr<Map> map {make_refcounted<Map>()}; if (map->IsDestroyed()) { return; } }); }", ""),
    ("later_number", "FO_SCRIPT_API void Job(int count) { Post([count]() { if (count > 0) { return; } }); }", ""),
    ("later_this", "class Timer_later_this : public ServerEntity { public: void Start() { Post([this]() { if (this->IsDestroyed()) { return; } }); } };\nvoid Job(ptr<Timer_later_this> timer) { }", f"{LATER} this"),
    ("later_this_engine", "class Timer_later_engine : public Server { public: void Start() { Post([this]() { _ticks++; }); } int _ticks {}; };\nvoid Job(ptr<Timer_later_engine> timer) { }", ""),
    ("later_static_item", "void Job(ptr<StaticItem> item) { Post([item]() { if (item->IsDestroyed()) { return; } }); }", f"{LATER} item"),
    ("later_prototype", "void Job(ptr<ProtoEntity> proto) { Post([proto]() { if (proto->IsDestroyed()) { return; } }); }", ""),
    ("later_field", "class Timer_later_field { public: void Start(ptr<Map> map) { _job = [map]() { if (map->IsDestroyed()) { return; } }; } function<void()> _job {}; };", f"{LATER} map"),
    ("at_once", "static void Now(FO_LTA_NO_SCRIPTS const function<bool()>& callback) { callback(); }\nFO_SCRIPT_API void Job(ptr<Map> self) { Now([self]() { return self->IsDestroyed(); }); }", ""),
    ("at_once_template", "template<typename T> void Now_template(ptr<Map> self, T value) { int ended {[&]() { return Pick(self->IsDestroyed() ? 1 : 0, value); }()}; }\nvoid Job(ptr<Map> self) { Now_template(self, 5); }", ""),
    ("later_lock", "FO_SCRIPT_API void Job(ptr<Map> self) { Post([lock = self->GetEntityLock()]() { lock->GetOwner(); }); }", f"{LATER} lock"),
    ("later_address_of_list", "FO_SCRIPT_API void Job(ptr<Critter> self) { const vector<ptr<Item>>* items {&self->_items}; Post([items]() { if (items->empty()) { return; } }); }", f"{LATER} items"),
    ("later_record", "FO_SCRIPT_API void Job(ptr<Map> self, nptr<Critter> cr) { Sight sight {1, cr}; Post([sight]() { if (sight.Range > 0) { return; } }); }", f"{LATER} sight"),
    ("later_lambda", "FO_SCRIPT_API void Job(ptr<Map> self) { auto held {count_ref(self)}; auto ask {[held]() { return held->IsDestroyed(); }}; Post([ask]() { if (ask()) { return; } }); }", ""),
    case("later_named_like_look_up", "class @ { public: void next(function<void()> job) { _job = job; } function<void()> _job {}; };\n"
        "FO_SCRIPT_API void Job(ptr<Map> self, @& chain) { chain.next([self]() { if (self->IsDestroyed()) { return; } }); }", f"{LATER} self"),
    # An object that is no entity ends as well, unless whatever has such objects never does
    case("object", CLOCK, f"{LATER} this"),
    case("object_of_entity", CLOCK + "class @Tower : public ServerEntity { public: @ _clock {}; };", f"{LATER} this"),
    case("object_of_engine", CLOCK + "class @Tower : public Server { public: @ _clock {}; };", ""),
    case("object_of_prototype", CLOCK + "class @Plan : public ProtoEntity { public: @ _clock {}; };", ""),
    case("object_of_static_item", CLOCK + "class @Stone : public StaticItem { public: @ _clock {}; };", f"{LATER} this"),
    case("object_of_part_of_engine", CLOCK + "class @Wall { public: unique_ptr<@> _clock {}; };\nclass @Tower : public Server { public: @Wall _wall {}; };", ""),
    case("object_of_engine_and_of_entity", CLOCK + "class @Tower : public Server { public: @ _clock {}; };\nclass @Hut : public ServerEntity { public: @ _clock {}; };", f"{LATER} this"),
    case("object_of_engine_by_base", "class @Base { public: virtual ~@Base() = default; };\n" + CLOCK.replace("class @ {", "class @ : public @Base {") + "class @Tower : public Server { public: vector<unique_ptr<@Base>> _clocks {}; };", ""),
    case("object_of_engine_and_of_call", CLOCK + "class @Tower : public Server { public: @ _clock {}; };\nvoid Job() { @ clock {}; clock.Start(); }", f"{LATER} this"),
    case("object_of_call_with_other_name", CLOCK.replace("[this]() { _ticks++; }", "[self = this]() { self->_ticks++; }") + "class @Tower : public Server { public: @ _clock {}; };\nvoid Job() { @ clock {}; clock.Start(); }", f"{LATER} self"),
    case("object_of_engine_beside_one_of_call", "struct @ { int Ticks {}; };\nclass @Tower : public Server { public: void Start() { ptr<@> place {&_clock}; Post([place]() { place->Ticks++; }); } @ _clock {}; };\nvoid Job() { @ own {}; own.Ticks++; }", ""),
    case("object_of_engine_and_other_of_call_by_handle", "struct @ { int Ticks {}; };\nclass @Tower : public Server { public: void Start() { @ own {}; ptr<@> place {&_clock}; place = &own; Post([place]() { place->Ticks++; }); } @ _clock {}; };", f"{LATER} place"),
    case("object_of_engine_and_other_by_handle", "struct @ { int Ticks {}; };\nclass @Tower : public Server { public: void Start() { ptr<@> place {&_clock}; place = &_other; Post([place]() { place->Ticks++; }); } @ _clock {}; @ _other {}; };", ""),
    case("object_static", CLOCK + "static @ Only@ {};", ""),
    case("object_static_in_function", CLOCK + "void Job() { static @ clock {}; clock.Start(); }", ""),
    case("object_of_thread", CLOCK + "static thread_local @ Own@ {};", f"{LATER} this"),
    # Or it has the callback itself, or a counted handle beside it, or it takes the callback back
    case("object_with_callback", "class @ { public: @() = default; STAYS(@) void Start() { _job = [this]() { _ticks++; }; } function<void()> _job {}; int _ticks {}; };", ""),
    case("object_with_callback_that_takes_all", "class @ { public: @() = default; STAYS(@) void Start() { _job = [&]() { _ticks++; }; } function<void()> _job {}; int _ticks {}; };", ""),
    case("object_that_comes_with_all", "class @ { public: @() = default; STAYS(@) void Start() { Post([=]() { _ticks++; }); } int _ticks {}; };", f"{LATER} this"),
    case("object_with_callback_given_on", "class @ { public: @() = default; STAYS(@) void Start() { auto job {[this]() { _ticks++; }}; _job = job; Post(job); } function<void()> _job {}; int _ticks {}; };", f"{LATER} this"),
    case("object_with_callback_of_other", "class @ { public: @() = default; STAYS(@) void Start(@& other) { other._job = [this]() { _ticks++; }; } function<void()> _job {}; int _ticks {}; };", f"{LATER} this"),
    case("object_with_callback_by_handle", "class @ { public: @() = default; STAYS(@) void Start() { ptr<@> self {this}; _job = [self]() { self->_ticks++; }; } function<void()> _job {}; int _ticks {}; };", ""),
    case("object_with_callback_for_other", "class @ { public: @() = default; STAYS(@) void Start(ptr<@> other) { ptr<@> self {this}; self = other; _job = [self]() { self->_ticks++; }; } function<void()> _job {}; int _ticks {}; };", f"{LATER} self"),
    case("object_with_thread", "class @ { public: @() = default; STAYS(@) void Start() { _worker = thread {[this]() { _ticks++; }}; } thread _worker {}; int _ticks {}; };", f"{LATER} this"),
    # A thread runs on when its handle goes or gets another value, so somebody has to wait for it before that
    worker("thread", END + START, ""),
    worker("thread_that_nobody_joins", START),
    worker("thread_joined_without_a_question", "~@() { _worker.join(); } " + START, ""),
    worker("thread_joined_on_one_way", f"~@() {{ if (_ticks > 0) {{ return; }} {WAIT}}} " + START),
    worker("thread_joined_on_another_condition", f"~@() {{ if (_ticks > 0) {{ {WAIT}}} }} " + START),
    worker("thread_joined_when_there_is_none", "~@() { if (!_worker.joinable()) { _worker.join(); } } " + START),
    worker("thread_beside_the_one_joined", "~@() { _other.join(); } " + START + "thread _other {}; "),
    worker("thread_only_asked_for", "~@() { _worker.joinable(); } " + START),
    worker("thread_joined_when_it_is_let_go", f"~@() {{ _worker.detach(); {WAIT}}} " + START),
    worker("thread_joined_in_a_try", f"~@() {{ try {{ {WAIT}}} catch (...) {{ }} }} " + START, ""),
    worker("thread_joined_in_a_safe_call", f"~@() {{ safe_call([this]() {{ {WAIT}}}); }} " + START, ""),
    worker("thread_joined_by_a_method", f"~@() {{ Stop(); }} void Stop() {{ {WAIT}}} " + START, ""),
    worker("thread_joined_by_a_method_on_one_way", f"~@() {{ Stop(); }} void Stop() {{ if (_ticks > 0) {{ return; }} {WAIT}}} " + START),
    worker("thread_joined_by_a_method_that_goes_back_without_it", "~@() { Stop(); } void Stop() { if (!_worker.joinable()) { return; } _worker.join(); } " + START, ""),
    worker("thread_joined_by_a_method_that_goes_back_with_it", "~@() { Stop(); } void Stop() { if (_worker.joinable()) { return; } _worker.join(); } " + START),
    worker("thread_started_by_a_variable", END + f"void Start() {{ {REFUSE}auto run {{[this]() {{ _ticks++; }}}}; _worker = run_thread(\"\", run); }} ", ""),
    worker("thread_started_by_the_destructor", f"~@() {{ {WAIT}{RUN}}} "),
    worker("thread_replaced_by_the_next", END + f"void Start() {{ {RUN}}} "),
    worker("thread_that_sends_the_next_back", END + f"void Start() {{ if (_worker.joinable()) {{ return; }} {RUN}}} ", ""),
    worker("thread_that_sends_the_first_back", END + f"void Start() {{ if (!_worker.joinable()) {{ return; }} {RUN}}} "),
    worker("thread_whose_next_ends_the_process", END + f"void Start() {{ if (!(!_worker.joinable())) {{ report_and_exit(\"\"); }} {RUN}}} ", ""),
    worker("thread_whose_next_waits", END + f"void Start() {{ {WAIT}{RUN}}} ", ""),
    worker("thread_whose_next_only_counts", END + f"void Start() {{ if (_worker.joinable()) {{ _ticks++; }} {RUN}}} "),
    # Only the side that knows of no thread may start one
    worker("thread_started_where_there_is_none", END + f"void Start() {{ if (!_worker.joinable()) {{ {RUN}}} }} ", ""),
    worker("thread_started_where_there_is_one", END + f"void Start() {{ if (_worker.joinable()) {{ {RUN}}} }} "),
    worker("thread_started_where_there_is_none_and_again", END + f"void Start() {{ if (!_worker.joinable()) {{ {RUN}{RUN}}} }} "),
    worker("thread_started_on_the_other_side", END + f"void Start() {{ if (_worker.joinable()) {{ return; }} else {{ {RUN}}} }} ", ""),
    worker("thread_started_where_there_is_none_and_more", END + f"void Start() {{ if (_ticks == 0 && !_worker.joinable()) {{ {RUN}}} }} ", ""),
    worker("thread_started_where_there_may_be_one", END + f"void Start() {{ if (_ticks == 0 || !_worker.joinable()) {{ {RUN}}} }} "),
    worker("thread_refused_by_either_answer", END + f"void Start() {{ if (_ticks > 0 || _worker.joinable()) {{ return; }} {RUN}}} ", ""),
    worker("thread_refused_by_both_answers", END + f"void Start() {{ if (_ticks > 0 && _worker.joinable()) {{ return; }} {RUN}}} "),
    # Another thread may start one as soon as the mutex is free
    shared("thread_with_a_mutex", f"{HOLD}{REFUSE}{RUN}", ""),
    shared("thread_with_a_mutex_joined_below_the_same_hold", f"{HOLD}{WAIT}{RUN}", ""),
    shared("thread_with_a_mutex_joined_below_another_hold", f"Stop(); {HOLD}{RUN}"),
    shared("thread_with_a_mutex_joined_in_a_block", f"{{ {HOLD}{WAIT}}} {HOLD}{RUN}"),
    shared("thread_with_a_mutex_refused_before_the_hold", f"{REFUSE}{HOLD}{RUN}"),
    shared("thread_with_a_mutex_joined_in_front_of_a_block_with_another", f"{HOLD}{WAIT}{{ scoped_lock other {{_other}}; _count = 0; }} {RUN}", ""),
    shared("thread_with_a_mutex_joined_before_it_was_given_away", f"unique_lock locker {{_locker}}; {WAIT}locker.unlock(); locker.lock(); {RUN}"),
    shared("thread_with_a_mutex_given_away_on_one_way", f"unique_lock locker {{_locker}}; {REFUSE}if (_ticks > 5) {{ locker.unlock(); locker.lock(); }} {RUN}"),
    shared("thread_with_a_mutex_given_away_beside_a_way_back", f"unique_lock locker {{_locker}}; {REFUSE}if (_ticks > 5) {{ return; }} else {{ locker.unlock(); locker.lock(); }} {RUN}"),
    shared("thread_with_a_mutex_given_away_on_the_way_back", f"unique_lock locker {{_locker}}; if (_worker.joinable()) {{ locker.unlock(); return; }} if (_ticks > 5) {{ locker.unlock(); return; }} {RUN}", ""),
    shared("thread_with_a_mutex_and_a_handle_that_is_locked", f"{HOLD}{REFUSE}auto client {{_client.lock()}}; if (auto other {{_client.lock()}}; other.operator->() == nullptr) {{ return; }} {RUN}", ""),
    shared("thread_with_a_mutex_refused_in_another_case", f"{HOLD}switch (_ticks) {{ case 0: {REFUSE}break; case 1: {{ scoped_lock other {{_other}}; _count = 0; }} {RUN}break; default: break; }} "),
    shared("thread_with_a_mutex_refused_in_a_block_of_another_case", f"{HOLD}switch (_ticks) {{ case 0: {{ {REFUSE}break; }} case 1: {{ {{ scoped_lock other {{_other}}; _count = 0; }} {RUN}break; }} default: break; }} "),
    # Nobody comes from one case of a switch to another one that stands behind a break
    in_switch("thread_joined_in_another_case", "_ticks = 0; _worker.join(); break; ", RUN),
    in_switch("thread_joined_first_in_another_case", "_worker.join(); break; ", RUN),
    in_switch("thread_refused_in_another_case", REFUSE + "break; ", RUN),
    in_switch("thread_refused_in_its_case", "break; ", REFUSE + RUN, ""),
    in_switch("thread_refused_in_a_block_of_its_case", "break; ", f"{{ {REFUSE}{RUN}}} ", ""),
    in_switch("thread_joined_in_its_case", "break; ", WAIT + RUN, ""),
    in_switch("thread_joined_by_a_method_in_its_case", "break; ", "Stop(); " + RUN, ""),
    in_switch("thread_refused_in_a_case_that_goes_on", REFUSE, RUN),
    worker("thread_emptied_in_another_case", END + START + "void Set(int mode) { switch (mode) { case 0: _ticks = 0; _worker.join(); break; case 1: _worker = thread {}; break; default: break; } } "),
    worker("thread_refused_once_for_many", END + f"void Start() {{ {REFUSE}for (int i {{}}; i < 3; i++) {{ {RUN}}} }} "),
    worker("thread_refused_each_time", END + f"void Start() {{ for (int i {{}}; i < 3; i++) {{ {REFUSE}{RUN}}} }} ", ""),
    worker("thread_refused_once_and_emptied", END + f"void Start() {{ {REFUSE}if (_ticks > 0) {{ {RUN}_worker = thread {{}}; }} }} "),
    worker("thread_started_behind_a_restart", END + f"void Again() {{ {WAIT}{RUN}}} void Start() {{ Again(); {RUN}}} "),
    worker("thread_given_away", END + START + "thread Give() { return move(_worker); } "),
    worker("thread_let_go_by_a_handle", END + START, after="void Job(ptr<@> own) { ptr<@> place {own}; place->_worker.detach(); }"),
    worker("thread_emptied_behind_a_refusal", END + START, "", after="void Job(ptr<@> own) { ptr<@> place {own}; if (place->_worker.joinable()) { return; } place->_worker = thread {}; }"),
    worker("thread_emptied_behind_a_refusal_of_another", END + START, after="void Job(ptr<@> own, ptr<@> other) { ptr<@> place {own}; if (place->_worker.joinable()) { return; } place = other; place->_worker = thread {}; }"),
    worker("thread_emptied_behind_a_refusal_of_another_by_a_field", END + START, after="struct @Tower { ptr<@> Own; };\n"
           "void Job(ptr<@Tower> tower, ptr<@Tower> other) { ptr<@Tower> which {tower}; if (which->Own->_worker.joinable()) { return; } which = other; which->Own->_worker = thread {}; }"),
    worker("thread_taken_along", END + START + "void Give() { Post([other = move(_worker)]() mutable { other.join(); }); } "),
    worker("thread_of_object_that_moves", "@() { } @(@&& other) = default; " + END + START, LOOSE, stays=""),
    worker("thread_of_object_that_stays", "@() { } @(@&& other) = delete; " + END + START, "", stays=""),
    worker("thread_of_object_that_is_replaced", END + START, after="void Job(ptr<@> own, ptr<@> other) { *own = *other; }", stays=""),
    case("thread_in_a_list", "class @ { public: ~@() { for (auto& one : _all) { one.join(); } } void Start() { _all.emplace_back(run_thread(\"\", [this]() { _ticks++; })); } vector<thread> _all {}; int _ticks {}; };",
        "give each thread a field of its own"),
    case("jthread", "class @ { public: ~@() { _worker.join(); } void Start() { if (_worker.joinable()) { throw 1; } _worker = jthread {[this]() { _ticks++; }}; } jthread _worker {}; int _ticks {}; };", ""),
    case("jthread_that_nobody_joins", "class @ { public: @() = default; STAYS(@) void Start() { if (_worker.joinable()) { throw 1; } _worker = jthread {[this]() { _ticks++; }}; } jthread _worker {}; int _ticks {}; };", f"{LATER} this"),
    # There is no destructor when a constructor fails
    worker("thread_of_constructor", f"@() {{ Check(); {RUN}}} " + END, ""),
    worker("thread_of_constructor_that_goes_on", f"@() {{ {RUN}Check(); }} " + END),
    worker("thread_of_constructor_that_joins_when_it_fails", f"@() {{ {WAIT_IF_IT_FAILS}{RUN}Check(); }} " + END, ""),
    worker("thread_of_constructor_that_guards_too_late", f"@() {{ {RUN}{WAIT_IF_IT_FAILS}Check(); }} " + END),
    worker("thread_of_constructor_that_guards_in_a_block", f"@() {{ {{ {WAIT_IF_IT_FAILS}{RUN}}} Check(); }} " + END),
    worker("thread_of_constructor_that_guards_by_a_safe_call", f"@() {{ auto undo {{scope_fail([this]() noexcept {{ safe_call([this]() {{ {WAIT}}}); }})}}; Start(); Check(); }} " + END + START, ""),
    worker("thread_of_constructor_whose_guard_starts_again", f"@() {{ auto undo {{scope_fail([this]() noexcept {{ {WAIT}Start(); }})}}; Start(); Check(); }} " + END + START),
    worker("thread_of_constructor_whose_guard_starts_again_by_a_lambda", f"@() {{ auto undo {{scope_fail([this]() noexcept {{ {WAIT}safe_call([this]() {{ Start(); }}); }})}}; Start(); Check(); }} " + END + START),
    worker("thread_of_constructor_in_front_of_another", f"@() {{ {RUN}_other = run_thread(\"\", []() {{ }}); }} " + END + "thread _other {}; "),
    worker("thread_of_constructor_in_front_of_another_with_a_guard", f"@() {{ {WAIT_IF_IT_FAILS}{RUN}_other = run_thread(\"\", []() {{ }}); }} " + END + "thread _other {}; ", ""),
    worker("thread_of_constructor_by_a_method", "@() { Start(); } " + END + START, ""),
    worker("thread_of_constructor_by_a_method_that_goes_on", f"@() {{ Start(); }} void Start() {{ {RUN}Check(); }} " + END),
    worker("thread_of_constructor_by_a_method_that_gets_a_start", "@() { Run([this]() { Start(); }); } void Run(function<void()> job) { job(); Start(); } " + END + START),
    worker("thread_of_constructor_by_its_only_start", f"@() {{ Start(); }} void Start() {{ {RUN}}} " + END, ""),
    worker("thread_of_constructor_by_a_start_with_an_address", f"@() {{ Start(); }} void Start() {{ {RUN}}} void Again() {{ void (@::*start)() {{&@::Start}}; (this->*start)(); }} " + END),
    worker("thread_of_constructor_in_a_safe_call", "@() { safe_call([this]() { Start(); }); Check(); Start(); } " + END + START),
    worker("thread_of_constructor_in_a_lambda", f"@() {{ auto begin {{[this]() {{ {REFUSE}{RUN}}}}}; begin(); Check(); }} " + END),
    worker("thread_of_constructor_in_a_lambda_that_guards_too_late", f"@() {{ auto begin {{[this]() {{ {REFUSE}{RUN}}}}}; begin(); {WAIT_IF_IT_FAILS}Check(); }} " + END),
    worker("thread_of_constructor_in_a_lambda_behind_a_guard", f"@() {{ {WAIT_IF_IT_FAILS}auto begin {{[this]() {{ {REFUSE}{RUN}}}}}; begin(); Check(); }} " + END, ""),
    worker("thread_of_constructor_in_a_loop", f"@() {{ {WAIT_IF_IT_FAILS}for (int i {{}}; i < 3; i++) {{ {RUN}}} }} " + END),
    worker("thread_of_constructor_in_a_try", f"@() {{ try {{ {RUN}Check(); }} catch (...) {{ throw; }} }} " + END),
    worker("thread_of_constructor_that_joins_in_a_handler", f"@() {{ try {{ {RUN}Check(); }} catch (...) {{ {WAIT}throw; }} }} " + END, ""),
    worker("thread_of_constructor_that_joins_in_a_handler_for_some", f"@() {{ try {{ {RUN}Check(); }} catch (int) {{ {WAIT}throw; }} }} " + END),
    worker("thread_of_constructor_that_starts_again_in_a_handler", f"@() {{ try {{ Start(); Check(); }} catch (...) {{ {WAIT}Start(); throw; }} }} " + END + START),
    worker("thread_of_constructor_and_emptied", f"@() {{ {RUN}}} void Leave() {{ _worker = thread {{}}; }} " + END),
    case("thread_by_first_value", "class @ { public: @() { if (_ticks > 5) { throw 1; } } ~@() { _worker.join(); } int _ticks {}; thread _worker {run_thread(\"\", [this]() { _ticks++; })}; };", f"{LATER} this"),
    worker("thread_of_engine", f"void Start() {{ {RUN}}} ", "", after="class @Tower : public Server { public: @ _own {}; };"),
    worker("thread_of_engine_by_constructor", f"@() {{ {RUN}Check(); }} ", after="class @Tower : public Server { public: @ _own {}; };"),
    worker("thread_of_engine_by_constructor_with_a_guard", f"@() {{ {WAIT_IF_IT_FAILS}{RUN}Check(); }} ", "", after="class @Tower : public Server { public: @ _own {}; };"),
    case("thread_of_engine_by_first_value", "class @ { public: STAYS(@) @() { if (_ticks > 5) { throw 1; } } int _ticks {}; thread _worker {[this]() { _ticks++; }}; };\nclass @Tower : public Server { public: @ _own {}; };", f"{LATER} this"),
    worker("thread_of_engine_without_a_field", "@() { thread other {[this]() { _ticks++; }}; other.detach(); Check(); } ", after="class @Tower : public Server { public: @ _own {}; };"),
    case("job_of_engine_by_constructor", "class @ { public: STAYS(@) @() { run_async([this]() { _ticks++; }); Check(); } " + CHECK + "int _ticks {}; };\nclass @Tower : public Server { public: @ _own {}; };", f"{LATER} this"),
    case("job_of_engine_by_constructor_as_last_step", "class @ { public: STAYS(@) @() { Check(); run_async([this]() { _ticks++; }); } " + CHECK + "int _ticks {}; };\nclass @Tower : public Server { public: @ _own {}; };", ""),
    # The parts of an heir go first, so its own code may not run any more when the base waits
    case("thread_of_base", RUNNER + "};", ""),
    case("thread_of_base_whose_heir_only_ends", RUNNER + "~@() override { _more = 0; } };", ""),
    case("thread_of_base_that_runs_the_heir", RUNNER + "void Tick() override { _more++; } };", f"{LATER} this"),
    case("thread_of_base_that_the_heir_joins", RUNNER + "~@() override { Stop(); } void Tick() override { _more++; } };", ""),
    case("thread_of_base_beside_one_of_the_heir", RUNNER + "~@() override { Stop(); _other.join(); } void Tick() override { _more++; } thread _other {}; };", ""),
    case("thread_of_base_beside_one_of_the_heir_with_its_name", RUNNER + f"~@() override {{ {WAIT}}} void Tick() override {{ _more++; }} thread _worker {{}}; }};", f"{LATER} this"),
    case("thread_of_base_that_the_heir_joins_by_an_override", RUNNER + "~@() override { Stop(); } void Stop() override { _more = 0; @Base::Stop(); } };", ""),
    case("thread_of_base_that_an_override_leaves_alone", RUNNER + "~@() override { Stop(); } void Stop() override { _more = 0; } };", f"{LATER} this"),
    case("thread_of_base_that_an_heir_does_not_stop", RUNNER.replace("{ Stop(); }", f"{{ {WAIT}}}", 1).replace(REFUSE, "Stop(); ") + f"~@() override {{ {WAIT}}} void Stop() override {{ _more = 0; }} }};", f"{LATER} this"),
    case("thread_of_abstract_base", RUNNER.replace("{ Stop(); }", "= default;", 1).replace("virtual void Tick() { _ticks++; }", "virtual void Tick() = 0;") + "~@() override { Stop(); } void Tick() override { _more++; } };", ""),
    case("thread_of_abstract_base_without_a_field", "class @ { public: @() = default; STAYS(@) virtual ~@() = default; virtual void Tick() = 0; void Start() { thread other {[this]() { Tick(); }}; other.detach(); } };", f"{LATER} this"),
    case("thread_of_base_that_calls_the_heir_back", RUNNER.replace("Tick(); }); }", "@Job(); }); }") + "void Wait() { @Job = [this]() { _more++; }; } };", f"{LATER} this"),
    case("thread_of_constructor_of_base", RUNNER.replace("@Base() = default;", "@Base() { Start(); }", 1) + "~@() override { Stop(); } void Tick() override { _more++; } };", f"{LATER} this"),
    case("thread_of_base_with_pure_destructor", RUNNER.replace("virtual ~@Base() { Stop(); }", "virtual ~@Base() = 0;") + "};\ninline @Base::~@Base() { }", f"{LATER} this"),
    case("object_without_thread", "class @ { public: @() = default; STAYS(@) void Start() { thread worker {[this]() { _ticks++; }}; worker.detach(); } int _ticks {}; };", f"{LATER} this"),
    case("object_beside_callback", "class @ { public: void Start() { thread worker {[](@* clock) { clock->_ticks++; }, this}; worker.detach(); } int _ticks {}; };", "thread uses this later and nothing keeps that in memory"),
    case("object_shared", "class @ : public enable_shared_from_this<@> { public: void Start() { Post([keeper = shared_from_this(), this]() { _ticks++; }); } int _ticks {}; };", ""),
    case("object_copied", "class @ { public: void Start() { Post([own = *this]() { if (own._ticks > 0) { return; } }); } int _ticks {}; };", ""),
    # A callback in a field of its own object stays there only if nobody gives it on
    own_job("own_job", KEEP + "void Tick() { if (@Job) { @Job(); } } void Stop() { @Job = {}; } ", ""),
    own_job("own_job_given_at_once", "void Start() { @Job = [this]() { _ticks++; }; Post(@Job); } "),
    own_job("own_job_given_by_another_method", KEEP + "void Again() { Post(@Job); } "),
    own_job("own_job_given_to_a_line", "void Start(ptr<@Line> line) { @Job = [this]() { _ticks++; }; line->Listen(@Job); } ", before=LINE_ALONE),
    own_job("own_job_given_to_a_thread", KEEP + "void Again() { thread worker {@Job}; worker.detach(); } "),
    own_job("own_job_given_in_a_capture", KEEP + "void Again() { Post([job = @Job]() { job(); }); } "),
    own_job("own_job_given_as_a_result", KEEP + "function<void()> Get() const { return @Job; } "),
    own_job("own_job_given_by_a_list", KEEP + "void Again(vector<function<void()>>& jobs) { jobs.emplace_back(@Job); } "),
    own_job("own_job_given_by_others", KEEP, after="void Job(ptr<@> own) { Post(own->@Job); }"),
    own_job("own_job_given_by_a_helper", KEEP, after="class @Helper { public: explicit @Helper(ptr<@> own) : _own {own} { } void Fire() { Post(_own->@Job); } const ptr<@> _own; };"),
    own_job("own_job_given_by_a_helper_with_a_reference", KEEP, after="class @Helper { public: explicit @Helper(@& own) : _own {own} { } void Fire() { Post(_own.@Job); } @& _own; };"),
    own_job("own_job_given_by_a_callback_of_a_helper", KEEP, after="class @Helper { public: void Fire() { Post([own = _own]() { Post(own->@Job); }); } shared_ptr<@> _own {}; };"),
    own_job("own_job_given_by_a_helper_that_finds_it", KEEP, after="class @Registry { public: ptr<@> Find(int id) { return _all[id]; } vector<ptr<@>> _all {}; };\n"
            "class @Helper { public: explicit @Helper(ptr<@Registry> registry) : _registry {registry} { } void Fire(int id) { ptr<@> own {_registry->Find(id)}; Post(own->@Job); } const ptr<@Registry> _registry; };"),
    own_job("own_job_called_by_a_helper", KEEP, "", after="class @Helper { public: explicit @Helper(ptr<@> own) : _own {own} { } void Fire() { function<void()> job {_own->@Job}; job(); _own->@Job(); } const ptr<@> _own; };"),
    own_job("own_job_in_a_list_given_by_others", JOBS, after="void Job(ptr<@> own) { Post(own->@Jobs[0]); }"),
    own_job("own_job_in_a_list_called_by_others", JOBS, "", after="void Job(ptr<@> own) { if (own->@Jobs.empty()) { own->Start(); } for (const auto& job : own->@Jobs) { job(); } }"),
    # An object that never ends may do so, but not before its constructor is through
    case("own_job_of_engine_given_on_later", "class @ { public: STAYS(@) @() { @Job = [this]() { _ticks++; }; Check(); } void Again() { Post(@Job); } " + CHECK + "function<void()> @Job {}; int _ticks {}; };\nclass @Tower : public Server { public: @ _own {}; };", ""),
    case("own_job_of_engine_given_on_by_its_constructor", "class @ { public: STAYS(@) @() { @Job = [this]() { _ticks++; }; Again(); Check(); } void Again() { Post(@Job); } " + CHECK
         + "function<void()> @Job {}; int _ticks {}; };\nclass @Tower : public Server { public: @ _own {}; };", f"{LATER} this"),
    case("own_job_of_engine_given_on_by_its_destructor", "class @ { public: STAYS(@) @() { @Job = [this]() { _ticks++; }; Check(); } ~@() { Again(); } void Again() { Post(@Job); } " + CHECK
         + "function<void()> @Job {}; int _ticks {}; };\nclass @Tower : public Server { public: @ _own {}; };", ""),
    case("own_job_of_engine_given_on_by_others", "class @ { public: STAYS(@) @() { @Job = [this]() { _ticks++; }; } function<void()> @Job {}; int _ticks {}; };\nclass @Tower : public Server { public: @ _own {}; };\n"
         "void Job(ptr<@> own) { Post(own->@Job); }", ""),
    own_job("own_job_in_a_thread_that_somebody_joins", END + KEEP + f"void Again() {{ {REFUSE}_worker = run_thread(\"\", [this]() {{ @Job(); }}); }} thread _worker {{}}; ", ""),
    own_job("own_job_in_a_thread_that_nobody_joins", KEEP + "void Again() { _worker = run_thread(\"\", @Job); } thread _worker {}; "),
    own_job("own_job_of_a_part", "void Start() { _desk.@Call = [this]() { _ticks++; }; } @Desk _desk {}; ", "", "struct @Desk { function<void()> @Call {}; };\n"),
    own_job("own_job_of_a_part_given_on", "void Start() { _desk.@Call = [this]() { _ticks++; }; Post(_desk.@Call); } @Desk _desk {}; ", before="struct @Desk { function<void()> @Call {}; };\n"),
    own_job("own_job_of_a_part_that_gives_it_on", "void Start() { _desk.@Call = [this]() { _ticks++; }; _desk.Tell(); } @Desk _desk {}; ", before="struct @Desk { void Tell() { Post(@Call); } function<void()> @Call {}; };\n"),
    own_job("own_job_of_a_part_that_gives_it_on_for_others", "void Start() { @Line.Listen([this]() { _ticks++; }); } @Desk @Line {}; ",
            before="class @Desk { public: void Listen(function<void()> call) { @Call = call; } void Fire() { Post(@Call); } function<void()> @Call {}; };\n", after="void Job(ptr<@> own) { own->@Line.Fire(); }"),
    own_job("own_job_of_a_part_that_calls_a_copy_for_others", "void Start() { @Line.Listen([this]() { _ticks++; }); } void Tick() { @Line.Fire(); } @Desk @Line {}; ", "",
            before="class @Desk { public: void Listen(function<void()> call) { scoped_lock locker {_locker}; @Call = call; } void Fire() { function<void()> call {}; { scoped_lock locker {_locker}; call = @Call; } if (call) { call(); } } "
            "mutex _locker {}; function<void()> @Call FO_TSA_GUARDED_BY(_locker) {}; };\n", after="void Job(ptr<@> own) { own->Tick(); own->@Line.Fire(); }"),
    own_job("own_job_of_a_part_in_a_list_given_on", "void Start() { _desks.emplace_back(@Desk {[this]() { _ticks++; }}); } void Again(int index) { @Desk desk {_desks[index]}; Post(desk.@Call); } vector<@Desk> _desks {}; ",
            before="struct @Desk { function<void()> @Call {}; };\n"),
    case("own_job_of_a_base_that_gives_it_on", "class @Base { public: void Tell() { Post(@Job); } function<void()> @Job {}; };\n"
         "class @ : public @Base { public: @() = default; STAYS(@) void Start() { @Job = [this]() { _ticks++; }; Tell(); } int _ticks {}; };", f"{LATER} this"),
    # And it leads to the old object when that is copied or moved
    own_job("own_job_of_an_object_that_others_copy", KEEP, LOOSE, stays=""),
    own_job("own_job_of_an_object_that_others_assign", KEEP, LOOSE, stays="@(const @&) = delete; "),
    own_job("own_job_of_an_object_that_others_move", KEEP + "unique_ptr<int> _count {}; ", LOOSE, stays=""),
    own_job("own_job_of_an_object_that_moves_by_its_own_code", KEEP, LOOSE, stays="@(@&& other) : _ticks {other._ticks} { } "),
    own_job("own_job_of_an_object_with_a_constant", KEEP + "const int _limit {5}; ", LOOSE, stays=""),
    own_job("own_job_of_an_object_with_a_mutex", KEEP + "mutex _locker {}; ", "", stays=""),
    own_job("own_job_of_an_object_with_an_atomic_field", KEEP + "atomic<int> _count {}; ", "", stays=""),
    own_job("own_job_of_an_object_with_a_list_of_mutexes", KEEP + "vector<unique_ptr<mutex>> _lockers {}; ", LOOSE, stays=""),
    own_job("own_job_of_an_object_with_a_part_that_stays", KEEP + "@Desk _desk {}; ", "", "struct @Desk { mutex Locker {}; int Count {}; };\n", stays=""),
    own_job("own_job_of_an_object_with_a_destructor", KEEP + "~@() { _ticks = 0; } ", LOOSE, stays=""),
    own_job("own_job_of_an_object_with_a_destructor_and_a_thread", KEEP + "~@() { _worker.join(); } thread _worker {}; ", "", stays=""),
    case("own_job_of_an_object_whose_base_stays", "class @Base { public: @Base() = default; STAYS(@Base) int _limit {}; };\n"
         "class @ : public @Base { public: void Start() { @Job = [this]() { _ticks++; }; } function<void()> @Job {}; int _ticks {}; };", ""),
    # Another class may have the same short name
    case("thread_of_a_class_with_the_name_of_another", "class @Reader { public: void Begin(); class Impl; unique_ptr<Impl> _impl {}; };\nclass @Writer { public: void Begin(); class Impl; unique_ptr<Impl> _impl {}; };\n"
         f"class @Reader::Impl {{ public: ~Impl() {{ {WAIT}}} {START}thread _worker {{}}; int _ticks {{}}; }};\nclass @Writer::Impl {{ public: Impl() = default; STAYS(Impl) {START}thread _worker {{}}; int _ticks {{}}; }};\n"
         "void @Reader::Begin() { _impl->Start(); }\nvoid @Writer::Begin() { _impl->Start(); }", f"{LATER} this"),
    case("thread_of_a_class_with_the_name_of_an_abstract_one", "class @Reader { public: class Impl { public: virtual ~Impl() = default; virtual void Tick() = 0; }; };\nclass @Writer { public: void Begin(); class Impl; unique_ptr<Impl> _impl {}; };\n"
         f"class @Writer::Impl {{ public: Impl() = default; STAYS(Impl) {START}thread _worker {{}}; int _ticks {{}}; }};\nvoid @Writer::Begin() {{ _impl->Start(); }}", f"{LATER} this"),
    # A destructor that empties the place of the callback waits there for a running one, if everybody calls it below the mutex
    case("object_that_takes_back", LINE + "~@() { _line->Drop(); } FO_LTA_ANY_THREAD ptr<@Line> _line; int _ticks {}; };", ""),
    case("object_whose_constructor_may_fail", LINE_ALONE + "class @ { public: STAYS(@) explicit @(ptr<@Line> line) : _line {line} { " + LISTEN + "} " + "~@() { _line->Drop(); } FO_LTA_ANY_THREAD ptr<@Line> _line; int _ticks {}; };", f"{LATER} this"),
    case("object_whose_constructor_undoes_too_late", LINE_ALONE + "class @ { public: STAYS(@) explicit @(ptr<@Line> line) : _line {line} { " + LISTEN + UNDO + "} " + "~@() { _line->Drop(); } FO_LTA_ANY_THREAD ptr<@Line> _line; int _ticks {}; };", f"{LATER} this"),
    case("object_whose_constructor_undoes_in_a_block", LINE_ALONE + "class @ { public: STAYS(@) explicit @(ptr<@Line> line) : _line {line} { { " + UNDO + "} " + LISTEN + "} " + "~@() { _line->Drop(); } FO_LTA_ANY_THREAD ptr<@Line> _line; int _ticks {}; };", f"{LATER} this"),
    case("object_whose_constructor_undoes_only_in_a_block", LINE_ALONE + "class @ { public: STAYS(@) explicit @(ptr<@Line> line) : _line {line} { { " + UNDO + LISTEN + "} Check(); } " + CHECK + "~@() { _line->Drop(); } " + WAY, f"{LATER} this"),
    case("object_whose_constructor_undoes_and_goes_on", LINE_ALONE + "class @ { public: STAYS(@) explicit @(ptr<@Line> line) : _line {line} { " + UNDO + LISTEN + "Check(); } " + CHECK + "~@() { _line->Drop(); } " + WAY, ""),
    case("object_whose_constructor_undoes_nothing", LINE_ALONE + "class @ { public: STAYS(@) explicit @(ptr<@Line> line) : _line {line} { auto undo {scope_fail([this]() noexcept { _ticks = 0; })}; " + LISTEN + "} " + "~@() { _line->Drop(); } FO_LTA_ANY_THREAD ptr<@Line> _line; int _ticks {}; };", f"{LATER} this"),
    case("object_whose_constructor_gives_its_guard_up", LINE_ALONE + "class @ { public: STAYS(@) explicit @(ptr<@Line> line) : _line {line} { " + UNDO + "undo.release(); " + LISTEN + "} " + "~@() { _line->Drop(); } FO_LTA_ANY_THREAD ptr<@Line> _line; int _ticks {}; };", f"{LATER} this"),
    case("object_that_starts_later", LINE_ALONE + "class @ { public: STAYS(@) explicit @(ptr<@Line> line) : _line {line} { } void Start() { " + LISTEN + "} " + "~@() { _line->Drop(); } FO_LTA_ANY_THREAD ptr<@Line> _line; int _ticks {}; };", ""),
    case("object_that_starts_at_once", LINE_ALONE + "class @ { public: STAYS(@) explicit @(ptr<@Line> line) : _line {line} { Start(); } void Start() { " + LISTEN + "} " + "~@() { _line->Drop(); } FO_LTA_ANY_THREAD ptr<@Line> _line; int _ticks {}; };", f"{LATER} this"),
    case("object_that_starts_at_once_and_undoes", LINE_ALONE + "class @ { public: STAYS(@) explicit @(ptr<@Line> line) : _line {line} { " + UNDO + "Start(); } void Start() { " + LISTEN + "} " + "~@() { _line->Drop(); } FO_LTA_ANY_THREAD ptr<@Line> _line; int _ticks {}; };", ""),
    case("object_that_starts_by_a_function", LINE_ALONE + "class @; static void @Begin(ptr<@> own);\nclass @ { public: STAYS(@) explicit @(ptr<@Line> line) : _line {line} { @Begin(this); Check(); } void Start() { " + LISTEN + "} " + CHECK
         + "~@() { _line->Drop(); } " + WAY + "\nstatic void @Begin(ptr<@> own) { own->Start(); }", f"{LATER} this"),
    case("object_that_starts_by_a_function_and_undoes", LINE_ALONE + "class @; static void @Begin(ptr<@> own);\nclass @ { public: STAYS(@) explicit @(ptr<@Line> line) : _line {line} { " + UNDO + "@Begin(this); Check(); } void Start() { " + LISTEN + "} " + CHECK
         + "~@() { _line->Drop(); } " + WAY + "\nstatic void @Begin(ptr<@> own) { own->Start(); }", ""),
    case("object_that_starts_by_its_base", LINE_ALONE + "class @Base { public: STAYS(@Base) explicit @Base(ptr<@Line> line) : _line {line} { } void Start() { " + LISTEN + "} " + CHECK + WAY
         + "\nclass @ : public @Base { public: STAYS(@) explicit @(ptr<@Line> line) : @Base(line) { Start(); Check(); } ~@() { _line->Drop(); } };", f"{LATER} this"),
    case("object_that_starts_by_a_first_value", LINE_ALONE + "class @ { public: STAYS(@) explicit @(ptr<@Line> line) : _line {line} { } ~@() { _line->Drop(); } int Begin() { " + LISTEN + "return 0; } FO_LTA_ANY_THREAD ptr<@Line> _line; int _ticks {}; int _first {Begin()}; };", f"{LATER} this"),
    case("object_that_starts_after_a_first_value", LINE_ALONE + "class @ { public: STAYS(@) explicit @(ptr<@Line> line) : _line {line} { } ~@() { _line->Drop(); } int Begin() { return 0; } void Start() { " + LISTEN + "} FO_LTA_ANY_THREAD ptr<@Line> _line; int _ticks {}; int _first {Begin()}; };", ""),
    case("object_of_engine_that_starts_at_once", LINE_ALONE + "class @ { public: STAYS(@) explicit @(ptr<@Line> line) : _line {line} { Check(); " + LISTEN + "} ~@() { _line->Drop(); } " + CHECK + WAY + "\nclass @Tower : public Server { public: explicit @Tower(ptr<@Line> line) : _own {line} { } @ _own; };", f"{LATER} this"),
    case("object_of_engine_that_starts_at_once_and_undoes", LINE_ALONE + "class @ { public: STAYS(@) explicit @(ptr<@Line> line) : _line {line} { " + UNDO + LISTEN + "Check(); } ~@() { _line->Drop(); } " + CHECK + WAY + "\nclass @Tower : public Server { public: explicit @Tower(ptr<@Line> line) : _own {line} { } @ _own; };", ""),
    case("object_of_engine_that_starts_later", LINE_ALONE + "class @ { public: STAYS(@) explicit @(ptr<@Line> line) : _line {line} { } void Start() { " + LISTEN + "Check(); } " + CHECK + WAY + "\nclass @Tower : public Server { public: explicit @Tower(ptr<@Line> line) : _own {line} { } @ _own; };", ""),
    case("object_of_engine_with_a_timer", "class @ { public: STAYS(@) @() { _clock.async_wait([this]() { _ticks++; }); Check(); } " + CHECK + "timer _clock {}; int _ticks {}; };\nclass @Tower : public Server { public: @ _own {}; };", ""),
    case("object_of_engine_with_a_timer_of_another", "class @ { public: STAYS(@) explicit @(ptr<timer> clock) : _clock {clock.get()} { _clock->async_wait([this]() { _ticks++; }); Check(); } " + CHECK + "FO_LTA_ANY_THREAD timer* _clock; int _ticks {}; };\n"
         "class @Tower : public Server { public: explicit @Tower(ptr<timer> clock) : _own {clock} { } @ _own; };", f"{LATER} this"),
    case("object_of_engine_with_a_desk_that_posts_it", "class @Desk { public: void Tell(function<void()> body) { Post(body); } };\nclass @ { public: STAYS(@) @() { _desk.Tell([this]() { _ticks++; }); Check(); } " + CHECK + "@Desk _desk {}; int _ticks {}; };\n"
         "class @Tower : public Server { public: @ _own {}; };", f"{LATER} this"),
    case("object_of_engine_that_posts_a_lambda_with_it", "class @ { public: STAYS(@) @() { auto job {[this]() { _ticks++; }}; Post([job]() { job(); }); Check(); } " + CHECK + "int _ticks {}; };\nclass @Tower : public Server { public: @ _own {}; };", f"{LATER} this"),
    case("object_that_only_ends", LINE + "~@() { _ticks = 0; } FO_LTA_ANY_THREAD ptr<@Line> _line; int _ticks {}; };", f"{LATER} this"),
    case("object_that_uses_the_line_at_its_end", LINE + "~@() { _line->Ring(); } FO_LTA_ANY_THREAD ptr<@Line> _line; int _ticks {}; };", f"{LATER} this"),
    case("object_that_takes_back_on_one_way", LINE + "~@() { if (_ticks > 0) { return; } _line->Drop(); } FO_LTA_ANY_THREAD ptr<@Line> _line; int _ticks {}; };", f"{LATER} this"),
    case("object_that_goes_back_without_a_line", LINE_ALONE + "class @ { public: STAYS(@) explicit @(nptr<@Line> line) : _line {line} { } void Start() { if (_line) { " + LISTEN + "} } ~@() { if (!_line) { return; } _line->Drop(); } FO_LTA_ANY_THREAD nptr<@Line> _line; int _ticks {}; };", ""),
    case("object_that_changes_its_line", LINE + "~@() { _line->Drop(); } void Move(ptr<@Line> line) { _line = line; } ptr<@Line> _line; int _ticks {}; };", f"{LATER} this"),
    case("object_with_a_line_that_may_change", TAKEN + "ptr<@Line> _line; int _ticks {}; };", f"{LATER} this"),
    case("object_with_a_constant_line", TAKEN + "const ptr<@Line> _line; int _ticks {}; };", ""),
    case("object_with_a_line_of_its_own", LINE_ALONE + "class @ { public: ~@() { _line.Drop(); } void Start() { " + LISTEN.replace("->", ".") + "} @Line _line {}; int _ticks {}; };", ""),
    case("object_that_fills_its_line_twice", LINE_ALONE + "class @ { public: STAYS(@) @(ptr<@Line> line, ptr<@Line> other) : _line {line} { " + UNDO + LISTEN + "_line = other; } ~@() { _line->Drop(); } " + WAY, f"{LATER} this"),
    case("object_that_begins_with_a_line", LINE_ALONE + "FO_LTA_ANY_THREAD extern @Line @First;\nclass @ { public: STAYS(@) @() { " + UNDO + LISTEN + "} ~@() { _line->Drop(); } " + WAY.replace("_line;", "_line {&@First};"), ""),
    case("object_that_begins_with_a_line_and_takes_another", LINE_ALONE + "FO_LTA_ANY_THREAD extern @Line @First;\nclass @ { public: STAYS(@) explicit @(ptr<@Line> line) { " + UNDO + LISTEN + "_line = line; } ~@() { _line->Drop(); } " + WAY.replace("_line;", "_line {&@First};"), f"{LATER} this"),
    case("object_whose_other_constructor_goes_on", LINE + "@(ptr<@Line> line, int ticks) : @(line) { _ticks = ticks; } ~@() { _line->Drop(); } " + WAY, ""),
    case("object_whose_other_constructor_changes_its_line", LINE + "@(ptr<@Line> line, ptr<@Line> other) : @(line) { _line = other; } ~@() { _line->Drop(); } " + WAY, f"{LATER} this"),
    case("object_whose_heir_changes_its_line", LINE + "virtual ~@() { _line->Drop(); } " + WAY + "\nclass @Heir : public @ { public: @Heir(ptr<@Line> line, ptr<@Line> other) : @(line) { _line = other; } };", f"{LATER} this"),
    case("object_whose_maker_changes_its_line", LINE + "~@() { _line->Drop(); } " + WAY + "\nvoid Job(ptr<@Line> line, ptr<@Line> other) { @ own {line}; own._line = other; }", f"{LATER} this"),
    case("object_that_is_replaced", OPEN + WAY + "\nvoid Job(ptr<@> own, ptr<@> other) { *own = *other; }", LOOSE),
    case("object_that_may_move", OPEN + "@(@&& other) = default; " + WAY, LOOSE),
    case("object_that_stays_in_its_place", OPEN + "@(@&& other) = delete; " + WAY, ""),
    case("object_that_takes_back_by_a_method", LINE + "~@() { Stop(); } void Stop() { _line->Drop(); } " + WAY, ""),
    case("object_that_takes_back_by_a_method_on_one_way", LINE + "~@() { Stop(); } void Stop() { if (_ticks > 0) { return; } _line->Drop(); } " + WAY, f"{LATER} this"),
    case("object_that_takes_back_in_a_safe_call", LINE + "~@() { safe_call([this]() { _line->Drop(); }); } " + WAY, ""),
    case("object_that_takes_back_by_its_base", CALLER + "};", f"{LATER} this"),
    case("object_that_takes_back_before_its_base", CALLER + "~@() override { _line->Drop(); } };", ""),
    case("object_that_gives_it_to_another_as_well", LINE.replace(LISTEN, "auto job {[this]() { _ticks++; }}; _line->Listen(job); Post([job]() { job(); }); ") + "~@() { _line->Drop(); } " + WAY, f"{LATER} this"),
    case("object_that_has_it_in_a_static_variable", "class @ { public: @() = default; STAYS(@) void Start() { static function<void()> later {[this]() { _ticks++; }}; } int _ticks {}; };", f"{LATER} this"),
    case("object_that_returns_it_as_well", LINE_ALONE + "class @ { public: STAYS(@) explicit @(ptr<@Line> line) : _line {line} { } function<void()> Start() { auto job {[this]() { _ticks++; }}; _line->Listen(job); return job; } ~@() { _line->Drop(); } " + WAY, f"{LATER} this"),
    case("line_that_takes_a_copy_along", LINE.replace(RING, "void Ring() { scoped_lock locker {_locker}; function<void()> body {_body}; Post([body]() { body(); }); }") + "~@() { _line->Drop(); } " + WAY, f"{LATER} this"),
    case("line_that_takes_a_new_copy_along", LINE.replace(RING, "void Ring() { scoped_lock locker {_locker}; Post([body = _body]() { body(); }); }") + "~@() { _line->Drop(); } " + WAY, f"{LATER} this"),
    case("line_that_listens_later", LINE.replace("scoped_lock locker {_locker}; _body = body;", "Post([keeper = shared_from_this(), this, body]() { scoped_lock locker {_locker}; _body = body; });").replace("class @Line {", "class @Line : public enable_shared_from_this<@Line> {") + "~@() { _line->Drop(); } " + WAY, f"{LATER} this"),
    case("line_that_gives_it_on", LINE.replace("_body = body;", "_body = body; Post([body]() { body(); });") + "~@() { _line->Drop(); } " + WAY, f"{LATER} this"),
    case("line_that_opens_its_mutex", LINE.replace(RING, "void Ring() { scoped_lock locker {_locker}; function<void()> body {_body}; _locker.unlock(); body(); }").replace("class @Line", "struct @Mutex : public mutex { void unlock() { } };\nclass @Line", 1).replace(
        "mutex _locker {};", "@Mutex _locker {};") + "~@() { _line->Drop(); } " + WAY, f"{LATER} this"),
    case("line_that_waits_with_its_mutex", LINE.replace(RING, "void Ring() { scoped_lock locker {_locker}; function<void()> body {_body}; _wake.wait(_locker); body(); } @Wake _wake {};").replace("class @Line", "struct @Wake { void wait(mutex& place) { } };\nclass @Line", 1)
         + "~@() { _line->Drop(); } " + WAY, f"{LATER} this"),
    case("line_that_waits_with_its_guard", LINE.replace(RING, "void Ring() { scoped_lock locker {_locker}; function<void()> body {_body}; _wake.wait(locker); body(); } @Wake _wake {};")
         .replace("class @Line", "struct @Wake { template<typename T> void wait(T& place) { } };\nclass @Line", 1) + "~@() { _line->Drop(); } " + WAY, f"{LATER} this"),
    case("line_that_waits_with_its_mutex_elsewhere", LINE.replace(RING, "void Ring() { scoped_lock locker {_locker}; function<void()> body {_body}; body(); } void Wait() { scoped_lock locker {_locker}; _wake.wait(_locker); } @Wake _wake {};")
         .replace("class @Line", "struct @Wake { void wait(mutex& place) { } };\nclass @Line", 1) + "~@() { _line->Drop(); } " + WAY, ""),
    case("line_that_waits_by_a_method", LINE.replace(RING, "void Ring() { scoped_lock locker {_locker}; function<void()> body {_body}; Wait(); body(); } void Wait() { _wake.wait(_locker); } @Wake _wake {};")
         .replace("class @Line", "struct @Wake { void wait(mutex& place) { } };\nclass @Line", 1) + "~@() { _line->Drop(); } " + WAY, f"{LATER} this"),
    case("line_that_waits_in_a_lambda", LINE.replace(RING, "void Ring() { scoped_lock locker {_locker}; function<void()> body {_body}; safe_call([this]() { _wake.wait(_locker); }); body(); } @Wake _wake {};")
         .replace("class @Line", "struct @Wake { void wait(mutex& place) { } };\nclass @Line", 1) + "~@() { _line->Drop(); } " + WAY, f"{LATER} this"),
    case("line_that_waits_by_a_method_before_it_copies", LINE.replace(RING, "void Ring() { scoped_lock locker {_locker}; Wait(); function<void()> body {_body}; body(); } void Wait() { _wake.wait(_locker); } @Wake _wake {};")
         .replace("class @Line", "struct @Wake { void wait(mutex& place) { } };\nclass @Line", 1) + "~@() { _line->Drop(); } " + WAY, ""),
    case("line_that_drops_by_another_callback", LINE.replace("_body = {};", "_body = _next;").replace("mutex _locker {};", "mutex _locker {}; function<void()> _next {};") + "~@() { _line->Drop(); } " + WAY, f"{LATER} this"),
    case("line_that_drops_by_a_method", LINE.replace(DROP, "void Drop() { Empty(); } void Empty() { scoped_lock locker {_locker}; _body = {}; }") + "~@() { _line->Drop(); } " + WAY, ""),
    case("line_that_calls_after_its_mutex", LINE.replace(RING, "void Ring() { function<void()> body {}; { scoped_lock locker {_locker}; body = _body; } body(); }")
         + "~@() { _line->Drop(); } FO_LTA_ANY_THREAD ptr<@Line> _line; int _ticks {}; };", f"{LATER} this"),
    case("line_that_calls_a_copy_below_its_mutex", LINE.replace(RING, "void Ring() { scoped_lock locker {_locker}; function<void()> body {_body}; if (body) { body(); } }")
         + "~@() { _line->Drop(); } FO_LTA_ANY_THREAD ptr<@Line> _line; int _ticks {}; };", ""),
    case("line_that_calls_a_copy_in_a_safe_call", LINE.replace(RING, "void Ring() { scoped_lock locker {_locker}; function<void()> body {_body}; safe_call([&body]() { body(); }); }") + "~@() { _line->Drop(); } " + WAY, ""),
    case("line_without_mutex", LINE.replace("scoped_lock locker {_locker}; ", "").replace(" FO_TSA_GUARDED_BY(_locker)", "") + "~@() { _line->Drop(); } FO_LTA_ANY_THREAD ptr<@Line> _line; int _ticks {}; };", f"{LATER} this"),
    case("line_that_drops_only_sometimes", LINE.replace(DROP, "void Drop() { scoped_lock locker {_locker}; if (_isOpen) { _body = {}; } } bool _isOpen {};")
         + "~@() { _line->Drop(); } FO_LTA_ANY_THREAD ptr<@Line> _line; int _ticks {}; };", f"{LATER} this"),
    case("object_shared_with_other_name", "class @ : public enable_shared_from_this<@> { public: void Start() { Post([keeper = shared_from_this(), self = this]() { self->_ticks++; }); } int _ticks {}; };", ""),
    # The caller has what it gives by a handle, but not the entity that this names
    case("object_of_caller", "struct @ { int Ticks {}; };\nvoid Job(ptr<@> given) { Post([given]() { given->Ticks++; }); }", ""),
    case("object_of_caller_in_a_capture_of_that_name", "struct @ { int Ticks {}; };\nvoid Job(ptr<@> place) { Post([place = place.get()]() { place->Ticks++; }); }", ""),
    case("object_of_call_in_a_capture_with_the_name_of_a_parameter", "struct @ { int Ticks {}; };\nvoid Job(ptr<@> place) { @ own {}; own.Ticks = place->Ticks; Post([place = &own]() { place->Ticks++; }); }", f"{LATER} place"),
    case("object_of_call_in_a_variable_with_the_name_of_a_parameter", "struct @ { int Ticks {}; };\nvoid Job(ptr<@> place) { if (place->Ticks > 0) { @ own {}; ptr<@> place {&own}; Post([place]() { place->Ticks++; }); } }", f"{LATER} place"),
    case("object_of_call_that_a_parameter_gets", "struct @ { int Ticks {}; };\nvoid Job(ptr<@> place) { @ own {}; place = &own; Post([place]() { place->Ticks++; }); }", f"{LATER} place"),
    case("object_of_caller_with_entity", "class @ { public: void Tick() { _ticks++; } int _ticks {}; private: refcount_ptr<Critter> _who; };\nvoid Job(ptr<@> given) { Post([given]() { given->Tick(); }); }", f"{LATER} given"),
    case("object_of_call_by_handle", "struct @ { int Ticks {}; };\nvoid Job() { @ own {}; ptr<@> place {&own}; Post([place]() { place->Ticks++; }); }", f"{LATER} place"),
    case("object_of_call_by_address", "struct @ { int Ticks {}; };\nclass @Tower : public Server { public: @ _clock {}; };\nvoid Job() { @ own {}; Post([place = &own]() { place->Ticks++; }); }", f"{LATER} place"),
    case("object_of_call_by_other_name", "struct @ { int Ticks {}; };\nclass @Tower : public Server { public: @ _clock {}; };\nvoid Job() { @ own {}; @& same {own}; ptr<@> place {&same}; Post([place]() { place->Ticks++; }); }", f"{LATER} place"),
    case("object_of_own_handle", "struct @ { int Ticks {}; };\nvoid Job() { unique_ptr<@> own {make_unique<@>()}; Post([place = own.get()]() { place->Ticks++; }); }", f"{LATER} place"),
    case("object_of_own_handle_with_thread", "struct @ { int Ticks {}; thread Worker {}; };\nclass @Tower { public: void Start(); vector<unique_ptr<@>> _clocks {}; };\n"
        "void @Tower::Start() { unique_ptr<@> own {make_unique<@>()}; @* place {own.get()}; _clocks.emplace_back(move(own)); place->Worker = thread {[place]() { place->Ticks++; }}; }", f"{LATER} place"),
    case("object_of_own_handle_that_joins_its_thread", "struct @ { ~@() { if (@Worker.joinable()) { @Worker.join(); } } int Ticks {}; thread @Worker {}; };\nclass @Tower { public: void Start(); vector<unique_ptr<@>> _clocks {}; };\n"
        "void @Tower::Start() { unique_ptr<@> own {make_unique<@>()}; @* place {own.get()}; _clocks.emplace_back(move(own)); if (place->@Worker.joinable()) { return; } place->@Worker = thread {[place]() { place->Ticks++; }}; }", ""),
    case("object_of_handle_whose_thread_another_refuses", "struct @ { ~@() { if (@Worker.joinable()) { @Worker.join(); } } int Ticks {}; thread @Worker {}; };\n"
        "void Job(ptr<@> own, ptr<@> other) { ptr<@> place {own}; if (place->@Worker.joinable()) { return; } place = other; place->@Worker = thread {[place]() { place->Ticks++; }}; }", f"{LATER} place"),
    case("object_of_handle_whose_job_another_runs", "struct @ { ~@() { if (@Worker.joinable()) { @Worker.join(); } } int Ticks {}; thread @Worker {}; };\n"
        "void Job(ptr<@> own, ptr<@> other) { ptr<@> place {own}; auto job {[place]() { place->Ticks++; }}; place = other; if (place->@Worker.joinable()) { return; } place->@Worker = thread {job}; }", f"{LATER} place"),
    case("object_of_handle_whose_job_a_namesake_runs", "struct @ { ~@() { if (@Worker.joinable()) { @Worker.join(); } } int Ticks {}; thread @Worker {}; };\n"
        "void Job(ptr<@> own, ptr<@> other) { ptr<@> place {own}; auto job {[place]() { place->Ticks++; }}; { ptr<@> place {other}; if (place->@Worker.joinable()) { return; } place->@Worker = thread {job}; } }", f"{LATER} place"),
    case("object_of_handle_that_runs_its_job", "struct @ { ~@() { if (@Worker.joinable()) { @Worker.join(); } } int Ticks {}; thread @Worker {}; };\n"
        "void Job(ptr<@> own) { ptr<@> place {own}; if (place->@Worker.joinable()) { return; } auto job {[place]() { place->Ticks++; }}; place->@Worker = thread {job}; }", ""),
    case("object_of_own_handle_with_callback", MADE + "own->@Call = [place]() { place->Ticks++; }; _clocks.emplace_back(move(own)); }", ""),
    case("object_of_own_handle_with_callback_given_on", MADE + "own->@Call = [place]() { place->Ticks++; }; _last = own->@Call; _clocks.emplace_back(move(own)); }", f"{LATER} place"),
    case("object_of_own_handle_with_callback_and_copy", MADE.replace("_clocks {};", "_clocks {}; vector<@> _copies {};") + "own->@Call = [place]() { place->Ticks++; }; _copies.emplace_back(*place); _clocks.emplace_back(move(own)); }", f"{LATER} place"),
    case("object_of_own_handle_with_callback_of_function", "function<void()> @Keep(function<void()> job);\n" + MADE + "own->@Call = @Keep([place]() { place->Ticks++; }); _clocks.emplace_back(move(own)); }", f"{LATER} place"),
    case("object_of_own_handle_with_callback_of_next", MADE + "own = make_unique<@>(); own->@Call = [place]() { place->Ticks++; }; _clocks.emplace_back(move(own)); }", f"{LATER} place"),
    case("object_of_own_handle_with_callback_of_other", MADE + "auto other {make_unique<@>()}; other->@Call = [place]() { place->Ticks++; }; _clocks.emplace_back(move(other)); }", f"{LATER} place"),
    case("object_of_own_handle_with_callback_called_elsewhere", MADE + "own->@Call = [place]() { place->Ticks++; }; _clocks.emplace_back(move(own)); }\nvoid Job(ptr<@> clock) { if (clock->@Call) { clock->@Call(); } }", ""),
    case("object_of_own_handle_with_callback_taken_elsewhere", MADE + "own->@Call = [place]() { place->Ticks++; }; _clocks.emplace_back(move(own)); }\nvoid Job(ptr<@> clock) { Post(clock->@Call); }", f"{LATER} place"),
    case("object_of_own_handle_with_callback_copied_elsewhere", MADE + "own->@Call = [place]() { place->Ticks++; }; _clocks.emplace_back(move(own)); }\nvoid Job(@& clock) { Post([clock]() { clock.@Call(); }); }", f"{LATER} place"),
    case("object_of_own_handle_with_callback_copied_by_library", MADE + "own->@Call = [place]() { place->Ticks++; }; _clocks.emplace_back(move(own)); }\nvoid Job(@Tower& tower, ptr<@> clock) { tower._clocks.emplace_back(make_unique<@>(*clock)); }", f"{LATER} place"),
    case("object_of_own_handle_with_callback_taken_by_pointer", MADE + "own->@Call = [place]() { place->Ticks++; }; _clocks.emplace_back(move(own)); }\nvoid Job(ptr<@> clock) { auto body {&@::@Call}; Post((*clock).*body); }", f"{LATER} place"),
    case("object_of_own_handle_with_callback_taken_apart", MADE + "own->@Call = [place]() { place->Ticks++; }; _clocks.emplace_back(move(own)); }\nvoid Job(ptr<@> clock) { const auto& [ticks, body] {*clock}; if (ticks > 0) { Post(body); } }", f"{LATER} place"),
    case("object_in_list_with_callback", "struct @ { int Ticks {}; function<void()> @Call {}; };\n"
        "class @Tower { public: void Start() { ptr<@> place {&_clocks.emplace_back()}; place->@Call = [place]() { place->Ticks++; }; } vector<@> _clocks {}; };", f"{LATER} place"),
    case("object_in_array_with_callback", "struct @ { int Ticks {}; function<void()> @Call {}; };\n"
        "class @Tower { public: void Start() { ptr<@> place {&_clocks[0]}; place->@Call = [place]() { place->Ticks++; }; } unique_arr_ptr<@> _clocks {}; };", f"{LATER} place"),
    case("object_of_caller_in_record", "struct @ { int Ticks {}; };\nstruct @Order { ptr<@> Whose; };\nvoid Job(const @Order& given) { @Order order {given}; Post([order]() { order.Whose->Ticks++; }); }", ""),
    case("object_with_entity_in_record", "class @ { public: void Tick() { _ticks++; } int _ticks {}; private: refcount_ptr<Critter> _who; };\nstruct @Order { ptr<@> Whose; };\nvoid Job(const @Order& given) { @Order order {given}; Post([order]() { order.Whose->Tick(); }); }", f"{LATER} order"),
    # What it refers to is gone as well, whatever type it has
    ("later_reference_counted", "FO_SCRIPT_API void Job(ptr<Map> self) { auto held {count_ref(self)}; Post([&held]() { if (held->IsDestroyed()) { return; } }); }", f"{LATER} held"),
    ("later_reference_number", "FO_SCRIPT_API void Job(int start) { int count {start}; Post([&count]() { if (count > 0) { return; } }); }", f"{LATER} count"),
    ("later_reference_all", "FO_SCRIPT_API void Job(int start) { int count {start}; Post([&]() { if (count > 0) { return; } }); }", f"{LATER} count"),
    ("later_pointer_to_number", "FO_SCRIPT_API void Job(int start) { int count {start}; Post([place = &count]() { if (*place > 0) { return; } }); }", f"{LATER} place"),
    ("later_pointer_to_list", "FO_SCRIPT_API void Job(int start) { vector<int> all {}; Post([place = &all]() { if (place->empty()) { return; } }); }", f"{LATER} place"),
    ("later_pointer_to_flag", "FO_SCRIPT_API void Job(int start) { atomic<bool> stop {}; Post([place = &stop]() { if (place->load()) { return; } }); }", f"{LATER} place"),
    ("later_pointer_to_mutex", "FO_SCRIPT_API void Job(int start) { mutex own {}; Post([place = &own]() { scoped_lock locker {*place}; }); }", f"{LATER} place"),
    case("later_pointer_to_own_flag", "class @ { public: @() = default; STAYS(@) void Start() { Post([stop = &_isStopped]() { if (stop->load()) { return; } }); } atomic<bool> _isStopped {}; };", f"{LATER} stop"),
    ("later_copy_of_list", "FO_SCRIPT_API void Job(int start) { vector<int> all {}; Post([all]() { if (all.empty()) { return; } }); }", ""),
    case("later_pointer_in_record", "struct @ { int* Where; };\nvoid Job(int start) { int count {start}; @ place {&count}; Post([place]() { if (*place.Where > 0) { return; } }); }", f"{LATER} place"),
    case("later_number_in_record", "struct @ { int Where; };\nvoid Job(int start) { @ place {start}; Post([place]() { if (place.Where > 0) { return; } }); }", ""),
    ("later_reference_of_caller", "void Job(int& count) { Post([&count]() { if (count > 0) { return; } }); }", ""),
    ("later_reference_with_the_name_of_a_parameter", "void Job(int& count) { if (count > 0) { int count {}; Post([&count]() { if (count > 0) { return; } }); } }", f"{LATER} count"),
    ("later_entity_of_caller", "void Job(const refcount_ptr<Map>& held) { Post([&held]() { if (held->IsDestroyed()) { return; } }); }", f"{LATER} held"),
    ("later_joined", "FO_SCRIPT_API void Job(int start) { int count {start}; thread worker {[&count]() { if (count > 0) { return; } }}; worker.join(); }", ""),
    ("later_detached", "FO_SCRIPT_API void Job(int start) { int count {start}; thread worker {[&count]() { if (count > 0) { return; } }}; worker.detach(); }", f"{LATER} count"),
    ("later_joined_other", "FO_SCRIPT_API void Job(int start) { int count {start}; thread worker {[]() { }}; Post([&count]() { if (count > 0) { return; } }); worker.join(); }", f"{LATER} count"),
    ("later_joined_in_list", "FO_SCRIPT_API void Job(int start) { int count {start}; vector<thread> workers {}; workers.emplace_back([&count]() { if (count > 0) { return; } }); for (auto& worker : workers) { worker.join(); } }", ""),
    ("later_argument", "static void Work_plain(ptr<Map> map) { if (map->IsDestroyed()) { return; } }\nFO_SCRIPT_API void Job(ptr<Map> self) { thread worker {&Work_plain, self}; worker.detach(); }", "thread uses self later and nothing keeps that in memory"),
    ("later_argument_number", "static void Work_number(int* place) { (*place)++; }\nFO_SCRIPT_API void Job(int start) { int count {start}; thread worker {&Work_number, &count}; worker.detach(); }", "thread uses count later and nothing keeps that in memory"),
    ("later_argument_copied", "static void Work_copied(int count) { count++; }\nFO_SCRIPT_API void Job(int start) { int count {start}; thread worker {&Work_copied, count}; worker.detach(); }", ""),
    ("later_argument_counted", "static void Work_counted(refcount_ptr<Map> map) { if (map->IsDestroyed()) { return; } }\nFO_SCRIPT_API void Job(ptr<Map> self) { thread worker {&Work_counted, count_ref(self)}; worker.detach(); }", ""),
    ("later_in_macro", "#define BOTH_LATER(...) Post(__VA_ARGS__)\nvoid Job(ptr<Map> map, ptr<Server> server) { BOTH_LATER([map, server]() { if (map->IsDestroyed()) { return; } }); }", f"{LATER} BOTH_LATER"),
    ("later_template", "template<typename T> void Later_template(ptr<Map> self, T value) { Post([self, value]() { Pick(self->IsDestroyed() ? 1 : 0, value); }); }\nvoid Job(ptr<Map> self) { Later_template(self, 5); }", f"{LATER} self"),
]


@pytest.fixture(scope="module")
def memory_rows(tooling, tmp_path_factory) -> dict[str, list[dict[str, str]]]:  # noqa: F811
    return find_by_case(tmp_path_factory.mktemp("entity-memory"), CASES, {"UnheldEntityReference", "UnfollowedEntityCode"}, HEADER, LIBRARY, unread=("ServerEntity::GetEntityLock",))


@pytest.mark.parametrize("name, expected", [(name, expected) for name, _body, expected in CASES], ids=[case[0] for case in CASES])
def test_memory(memory_rows, name: str, expected: str) -> None:
    messages = [row["message"] for row in memory_rows[name] if row["rule"] == "UnheldEntityReference"]

    if expected:
        assert len(messages) == 1 and expected in messages[0], messages
    else:
        assert messages == []


def test_library_builds_nothing_unseen(memory_rows) -> None:
    messages = [row["message"] for row in memory_rows["foreign_look_of_library"]]
    assert len(messages) == 1 and "an object that a library makes in place around a pointer to an entity" in messages[0], messages


@pytest.mark.parametrize("name, count", [("handles_by_method", 1), ("handles_by_new", 1), ("handle_by_new", 1), ("handle_by_new_in_parentheses", 1), ("handle_in_place", 0), ("list_in_place", 0), ("static_items", 1), ("queue", 1), ("prototypes_by_new", 0)])
def test_handles_on_the_heap_are_named(memory_rows, name: str, count: int) -> None:
    messages = [row["message"] for row in memory_rows[f"heap_{name}"]]
    assert len(messages) == count and all("a list of entities that only a handle names" in message for message in messages), messages


def test_address_of_a_factory_is_refused(memory_rows) -> None:
    messages = [row["message"] for row in memory_rows["heap_object_by_address_of_factory"]]
    assert len(messages) == 1 and "the address of make_unique, through which an object is made that no rule sees" in messages[0], messages


def test_client_entities_are_left_alone(tooling, tmp_path) -> None:  # noqa: F811
    views = "class View : public Entity { public: vector<ptr<Entity>> _items {}; };\n"
    uses = '#include "ServerEntity.h"\n#include "{}"\nvoid Use(ptr<View> view) {{ }}\n'
    sources = {"Essentials/Containers.h": CONTAINERS, "Server/ServerEntity.h": HEADER}

    write_tree(tmp_path, {**sources, "Client/View.h": views, "Server/Uses.cpp": uses.format("../Client/View.h")})
    assert [row for row in run_audit(tmp_path)[1] if row["rule"] == "UnheldEntityReference"] == []

    write_tree(tmp_path, {**sources, "Server/View.h": views, "Server/Uses.cpp": uses.format("View.h")})
    assert [row["path"] for row in run_audit(tmp_path)[1] if row["rule"] == "UnheldEntityReference"] == ["Engine/Source/Server/View.h"]


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, "-q"]))
