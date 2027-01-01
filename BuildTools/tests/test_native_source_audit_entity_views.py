"""Tests for the ways into entity data in the entity-lifetime audit: nobody goes on along one after the data may have changed."""

from __future__ import annotations

import sys

import pytest

from test_native_source_audit_entity_lifetime import tooling  # noqa: F401
from test_native_source_audit_entity_locks import LOCKS_HEADER, find_by_case


LIBRARY = r'''
template<typename T> struct span
{
    span() = default;
    span(const vector<T>& items);
    span(T* items, int size);
    T* begin() const;
    T* end() const;
    T& operator[](int index) const;
    int size() const;
    T* _items {};
};
template<typename T> struct list_iterator
{
    T& operator*() const;
    T* operator->() const;
    list_iterator& operator++();
    bool operator!=(const list_iterator& other) const;
    T* _place {};
};
template<typename T> struct deque
{
    list_iterator<T> begin() const;
    list_iterator<T> end() const;
    T& front();
};
template<typename T> struct unique_ptr
{
    ~unique_ptr();
    T* get() const;
    T* operator->() const;
    void reset();
};
template<typename T> struct optional
{
    optional(const T& value);
    T& operator*();
    T* operator->();
};
struct basic_string
{
    const char* c_str() const;
    int size() const;
};
struct basic_string_view
{
    basic_string_view(const basic_string& text);
    int size() const;
    const char* _text {};
};
template<typename T> struct refcount_ptr
{
    refcount_ptr(const refcount_ptr& other);
    ~refcount_ptr();
    T* get() const;
    T* operator->() const;
};
template<typename T> struct shared_ptr
{
    shared_ptr();
    shared_ptr(T* pointer, function<void(T*)> end);
    shared_ptr(const shared_ptr& other);
    ~shared_ptr();
    T* get() const;
    T* operator->() const;
};
template<typename T> struct weak_ptr
{
    weak_ptr(const shared_ptr<T>& other);
    weak_ptr(const weak_ptr& other);
    ~weak_ptr();
};
template<typename T> struct enable_shared_from_this
{
    shared_ptr<T> shared_from_this();
    weak_ptr<T> weak_from_this();
};
template<typename T, typename... Args> shared_ptr<T> make_shared(Args&&... args);
template<typename T, typename... Args> unique_ptr<T> make_unique(Args&&... args);
struct safe_alloc { template<typename T, typename... Args> static shared_ptr<T> make_shared(Args&&... args); };
template<typename T> void swap(T& one, T& two);
template<typename T> T exchange(T& place, T value);
template<typename T> T* addressof(T& value);
int CountLetters(const char* text);
template<typename T, typename Order> struct sorted_list { bool contains(const T& value) const; };
template<typename T> struct taken_node { T& mapped() const; T* _place {}; };
template<typename T> struct node_list { taken_node<T> extract(int key); };
'''

HEADER = LOCKS_HEADER + r'''
struct Base
{
    int Count {};
};
struct Part : public Base
{
    void Set(int count) { Count = count; }
    void AddLate() { Scripts(); Count++; }
};
struct Way
{
    Part* Where {};
    void Find(Part& part) { Where = &part; }
};
struct Note
{
    span<int> Range {};
    int Size {};
    void Set(span<int> range) { Range = range; }
    Note* Self() { return this; }
};
class FO_LTA_ENTITY_STORAGE Plan
{
public:
    void Step() { _steps++; }
    int _steps {};
};
class FO_LTA_ENTITY_STORAGE Content
{
public:
    const vector<Part>& GetParts() const { return _parts; }
    vector<Part> _parts {};
};
class FO_LTA_NEVER_DESTROYED Proto : public ServerEntity
{
public:
    const vector<Part>& GetParts() const { return _parts; }
    vector<Part> _parts {};
};
class Wire
{
public:
    void Stop() { _stops.store(1); }
    atomic<int> _stops {};
};
class Hidden;
class Host : public ServerEntity
{
public:
    Part& GetPart() { return _part; }
    const vector<Part>& GetParts() const { return _parts; }
    nptr<Plan> GetPlan() const { return _plan.get(); }
    Wire* GetWire() const { return _wire.get(); }
    virtual Part& FindPart() { return _part; }
    void Each(FO_LTA_NO_SCRIPTS const function<void(Part&)>& callback) { callback(_part); }
    const int _size {};
    int _count {};
    int _counts[4] {};
    Part _part {};
    Part _other {};
    Part* _current {};
    Way _way {};
    vector<Part> _parts {};
    vector<int> _numbers {};
    span<int> _range {};
    unordered_map<int, Part> _slots {};
    deque<Part> _queue {};
    basic_string _name {};
    vector<unsigned char> _bytes {};
    unique_ptr<Part> _owned {};
    refcount_ptr<Plan> _plan;
    Content _content {};
    const shared_ptr<const Content> _shared {};
    shared_ptr<const Hidden> _hidden {};
    vector<shared_ptr<const Note>> _notes {};
    shared_ptr<Wire> _wire {};
};
class Guest : public ServerEntity
{
public:
    Wire* GetWire() const FO_TSA_NO_ANALYSIS { return _wire.get(); }
    shared_ptr<Wire> HoldWire() const { scoped_lock locker {_locker}; return _wire; }
    mutable mutex _locker {};
    FO_LTA_ENTITY_STORAGE shared_ptr<Wire> _wire FO_TSA_GUARDED_BY(_locker) {};
    FO_LTA_ENTITY_STORAGE vector<int> _marks FO_TSA_GUARDED_BY(_locker) {};
};
void Touch();
ptr<const Proto> FindProto();
inline int Next() { Scripts(); return 1; }
inline void Ask() { WorldChangeBan ban {}; Scripts(); }
inline int AskNext() { Ask(); return 1; }
struct AskingOrder { bool operator()(int one, int two) const { Ask(); return one < two; } };
struct QuietOrder { bool operator()(int one, int two) const { return one < two; } };
'''

CHANGED = "may have changed; read it again"
LATE = "goes on along it after"
KEPT = "a place that others may read at any time"
LATER = "to a callback that runs later"
BYTES = "so nothing tells where that leads"
UNSEEN = "runs scripts below a ban where nothing shows it"


def job(body: str, before: str = "", others: str = "") -> str:
    return f"{before}\nFO_SCRIPT_API void Job(ptr<Host> self{others}) {{ {body} }}"


def radio(name: str, capture: str, before: str = "") -> str:
    """A counted object of an entity gives a callback away that uses the object later."""

    return (
        f"class {name}Radio : public enable_shared_from_this<{name}Radio> {{ public: void Stop() {{ {before} Post([{capture}]() FO_DEFERRED {{ _stops.store(1); }}); }} "
        f"atomic<int> _stops {{}}; }};\n"
        f"class {name}Tower : public ServerEntity {{ public: {name}Radio* GetRadio() const {{ return _radio.get(); }} "
        f"shared_ptr<{name}Radio> _radio {{}}; }};\n"
        f"FO_SCRIPT_API void Job(ptr<{name}Tower> self) {{ self->GetRadio()->Stop(); }}"
    )


def grid(name: str, write: str) -> str:
    """A grid of an entity keeps its data in blocks, which it reaches through a base that is a class template."""

    return (
        f"template<typename T> struct FO_LTA_ENTITY_STORAGE {name}Sheet {{ virtual ~{name}Sheet() = default; virtual void Write(int index) = 0; }};\n"
        f"template<typename T> class FO_LTA_ENTITY_STORAGE {name}Grid final : public {name}Sheet<T> {{ public: struct FO_LTA_ENTITY_STORAGE Block {{ T Cells[4] {{}}; int Count {{}}; }}; "
        f"void Write(int index) override {{ {write} }} vector<unique_ptr<Block>> _blocks {{}}; }};\n"
        f"class {name}Yard : public ServerEntity {{ public: {name}Grid<int> _grid {{}}; }};\n"
        f"FO_SCRIPT_API void Job(ptr<{name}Yard> self) {{ {name}Sheet<int>& sheet {{self->_grid}}; sheet.Write(1); }}"
    )


def engine(name: str, body: str, helper: str = "") -> str:
    """A job of the server with nothing but the lock of the engine that it takes itself."""

    return f"{helper}\nstatic void {name}(ptr<Server> server) {{ {body} }}\nvoid Job(ptr<Server> server) {{ Post([server]() FO_DEFERRED {{ {name}(server); }}); }}"


def event(name: str, argument: str, body: str) -> str:
    """An entity with an event that gets an argument of this type."""

    return (
        f"class {name}Host : public ServerEntity {{ public: Part _wing {{}}; EntityEventWrapper<\"On{name}\", {argument}> On{name} {{}}; }};\n"
        f"FO_SCRIPT_API void Job(ptr<{name}Host> self) {{ {body} }}"
    )


ADD = "static void Add(Part& part) { part.Count++; }"
ADD_LATE = "static void Add(Part& part) { Scripts(); part.Count++; }"
NUMBERS = "span<int>(self->_numbers)"
FILL = f"note.Range = {NUMBERS};"
USE = "note.Range[0]++;"
TELL = "static void Tell(FO_LTA_NO_SCRIPTS const function<void()>& callback) { callback(); }"
VISIT = "static void Visit(const vector<Part>& parts, FO_LTA_NO_SCRIPTS const function<void(Part&)>& callback) { for (Part& part : parts) { callback(part); } }"
FIND = "static void Use(FO_LTA_NO_SCRIPTS const function<Part&()>& find) { Part& part {find()}; Scripts(); part.Count++; }"
WITH = "template<typename F> Part& With(ptr<Host> host, F&& body) { return body(host); }"
FREE = "WorldChangeBan::VerifyInactive(); nptr<Item> item {cr->GetItem()}; if (!item) { return; }"

# Name of the case, functions of its file, text that every finding must contain (empty for a file without any)
CASES = [
    # What leads into the data
    ("reference", job("Part& part {self->_part}; Scripts(); part.Count++;"), CHANGED),
    ("reference_to_reference", job("Part& part {self->_part}; Part& same {part}; Scripts(); same.Count++;"), CHANGED),
    ("pointer", job("Part* part {&self->_part}; Scripts(); part->Count++;"), CHANGED),
    ("pointer_copied", job("Part* part {&self->_part}; Scripts(); Part* same {part}; same->Count++;"), CHANGED),
    ("pointer_assigned", job("Part* part {&self->_part}; Part* same {}; same = part; Scripts(); same->Count++;"), CHANGED),
    ("pointer_target_written", job("Part* part {&self->_part}; Scripts(); *part = Part {};"), CHANGED),
    ("handle", job("ptr<Part> part {&self->_part}; Scripts(); part->Count++;"), CHANGED),
    ("number", job("int& count {self->_count}; Scripts(); count++;"), CHANGED),
    ("number_pointer", job("int* count {&self->_part.Count}; Scripts(); *count = 1;"), CHANGED),
    ("element", job("Part& part {self->_parts[0]}; Scripts(); part.Count++;"), CHANGED),
    ("array_element", job("int& count {self->_counts[1]}; Scripts(); count++;"), CHANGED),
    ("map_place", job("auto* found {self->_slots.find(1)}; Scripts(); found->second.Count++;"), CHANGED),
    ("iterator", job("auto it {self->_queue.begin()}; Scripts(); it->Count++;"), CHANGED),
    ("range", job("span<int> numbers {self->_numbers}; Scripts(); numbers[0]++;"), CHANGED),
    ("text", job("basic_string_view name {self->_name}; Scripts(); name.size();"), CHANGED),
    ("letters", job("const char* name {self->_name.c_str()}; Scripts(); CountLetters(name);"), CHANGED),
    ("owned_object", job("Part* part {self->_owned.get()}; Scripts(); part->Count++;"), CHANGED),
    ("counted_part", job("nptr<Plan> plan {self->GetPlan()}; if (!plan) { return; } Scripts(); plan->Step();"), CHANGED),
    ("one_of_two", job("Part& part {self->_count > 0 ? self->_part : self->_other}; Scripts(); part.Count++;"), CHANGED),
    ("base", job("Base& base {static_cast<Base&>(self->_part)}; Scripts(); base.Count++;"), CHANGED),
    ("without_const", job("const Part& part {self->_part}; Scripts(); const_cast<Part&>(part).Count++;"), CHANGED),
    ("behind_comma", job("Part& part {(Touch(), self->_part)}; Scripts(); part.Count++;"), CHANGED),
    ("handle_in_list", job("const shared_ptr<const Note>& note {self->_notes[0]}; Scripts(); note->Range.size();"), CHANGED),
    # What does not
    ("copy", job("Part part {self->_part}; Scripts(); part.Count++;"), ""),
    ("copied_list", job("vector<Part> parts {self->_parts}; for (Part& part : parts) { Scripts(); part.Count++; }"), ""),
    ("copied_text", job("basic_string name {self->_name}; basic_string_view letters {name}; Scripts(); letters.size();"), ""),
    ("copied_handles", job("const vector<shared_ptr<const Note>> notes {self->_notes}; Scripts(); notes[0]->Range.size();"), ""),
    ("counted_copy", job("refcount_ptr<Plan> plan {self->_plan}; Scripts(); plan->Step();"), ""),
    ("size", job("int size {self->_name.size()}; Scripts(); size++;"), ""),
    ("const_field", job("const int& size {self->_size}; Scripts(); int copy {size};"), ""),
    ("part_of_entity", job("Properties& props {self->_props}; Scripts(); props.SetValue(1);"), ""),
    ("literal", job("const char* text {\"abc\"}; Scripts(); CountLetters(text);"), ""),
    ("prototype", job("int total {}; ptr<const Proto> proto {FindProto()}; for (const auto& part : proto->GetParts()) { Scripts(); total += part.Count; }"), ""),
    ("shared_content", job("shared_ptr<const Content> content {self->_shared}; int total {}; for (const auto& part : content->GetParts()) { Scripts(); total += part.Count; }"), ""),
    ("content_of_entity", job("ptr<const Content> content {&self->_content}; int total {}; for (const auto& part : content->GetParts()) { Scripts(); total += part.Count; }"), CHANGED),
    # What changes the data meanwhile
    ("used_before", job("Part& part {self->_part}; part.Count++; Scripts();"), ""),
    ("read_again", job("Part* part {&self->_part}; part->Count++; Scripts(); part = &self->_part; part->Count++;"), ""),
    ("banned_scripts", job("Part& part {self->_part}; WorldChangeBan ban {}; Scripts(); part.Count++;"), CHANGED),
    ("banned_scripts_in_helper", job("Part& part {self->_part}; Ask(); part.Count++;"), CHANGED),
    ("ban_alone", job("Part& part {self->_part}; WorldChangeBan ban {}; part.Count++;"), ""),
    ("order_asks_scripts", job("Part& part {self->_part}; sorted_list<int, AskingOrder> known {}; known.contains(1); part.Count++;"), CHANGED),
    ("order_asks_nobody", job("Part& part {self->_part}; sorted_list<int, QuietOrder> known {}; known.contains(1); part.Count++;"), ""),
    ("wait", job("ScopedSyncContext sync {}; sync.Sync(self.get()); Part& part {self->_part}; part.Count++; sync.Sync(self.get()); part.Count++;"), CHANGED),
    ("end_of_nested_scope", job("Read(self);", "static void Read(ptr<Host> host) { Part* part {}; { ScopedSyncContext sync {}; sync.Sync(host.get()); part = &host->_part; } part->Count++; }"), "the end of the nested lock scope"),
    ("one_branch", job("Part& part {self->_part}; if (self->_count > 0) { Scripts(); } part.Count++;"), CHANGED),
    ("switch", job("Part& part {self->_part}; switch (self->_count) { case 1: Scripts(); break; default: break; } part.Count++;"), CHANGED),
    ("catch_block", job("Part& part {self->_part}; try { Scripts(); } catch (...) { part.Count++; }"), CHANGED),
    ("after_try_block", job("Part& part {self->_part}; try { Scripts(); } catch (...) { } part.Count++;"), CHANGED),
    ("later_pass", job("Part& part {self->_part}; int count {}; for (int i {}; i < 3; i++) { if (i == 2) { count = part.Count; } if (i == 1) { Scripts(); } }"), CHANGED),
    ("loop_condition", job("Part& part {self->_part}; do { Scripts(); } while (part.Count < 5);"), CHANGED),
    ("new_value", job("Part& part {self->_parts[0]}; part.Count = Next();"), CHANGED),
    # A callback that promises to run no scripts may ask some below a ban, and what really gets into its place tells whether it does
    ("quiet_callback_asks", job("Part& part {self->_part}; Tell([] { Ask(); }); part.Count++;", TELL), CHANGED),
    ("quiet_callback_asks_nobody", job("Part& part {self->_part}; Tell([] { Touch(); }); part.Count++;", TELL), ""),
    ("quiet_callback_by_name", job("Part& part {self->_part}; Tell(&Ask); part.Count++;", TELL), CHANGED),
    ("quiet_callback_deeper", job("Part& part {self->_part}; Over([] { Ask(); }); part.Count++;", f"{TELL}\nstatic void Over(FO_LTA_NO_SCRIPTS const function<void()>& callback) {{ Tell([&callback] {{ callback(); }}); }}"), CHANGED),
    ("quiet_field_asks", job("Part& part {self->_part}; LoudSearch search {.IsLoud = [] { Ask(); }}; Run(search); part.Count++;", "struct LoudSearch { FO_LTA_NO_SCRIPTS function<void()> IsLoud {}; };\nstatic void Run(const LoudSearch& search) { search.IsLoud(); }"), CHANGED),
    ("quiet_field_asks_nobody", job("Part& part {self->_part}; CalmSearch search {.IsCalm = [] { Touch(); }}; Run(search); part.Count++;", "struct CalmSearch { FO_LTA_NO_SCRIPTS function<void()> IsCalm {}; };\nstatic void Run(const CalmSearch& search) { search.IsCalm(); }"), ""),
    ("quiet_handler_asks", job("Part& part {self->_part}; LoudHook(); part.Count++;", "FO_LTA_NO_SCRIPTS inline function<void()> LoudHook {};\nstatic void Start() { LoudHook = [] { Ask(); }; }"), "LoudHook at line 4"),
    ("quiet_handler_asks_nobody", job("Part& part {self->_part}; CalmHook(); part.Count++;", "FO_LTA_NO_SCRIPTS inline function<void()> CalmHook {};\nstatic void Start() { CalmHook = [] { Touch(); }; }"), ""),
    ("quiet_handler_that_nobody_sets", job("Part& part {self->_part}; OpenHook(); part.Count++;", "FO_LTA_NO_SCRIPTS inline function<void()> OpenHook {};"), ""),
    ("quiet_handler_of_entity_asks", job("for (Part& part : other->_parts) { other->SetMode(1); part.Count++; }", "class LoudPanel : public Host { public: void SetMode(int mode) { _mode = mode; if (_loud) { _loud(); } } int _mode {}; FO_LTA_NO_SCRIPTS function<void()> _loud {}; };\nFO_SCRIPT_API void StartPanel(ptr<LoudPanel> self) { self->_loud = [] { Ask(); }; }", ", ptr<LoudPanel> other"), "may have changed"),
    ("quiet_parameter_that_nobody_gives", job("Part& part {self->_part}; callback(); part.Count++;", "", ", FO_LTA_NO_SCRIPTS const function<void()>& callback"), CHANGED),
    ("callback_after_banned_scripts", job("Part& part {self->_part}; AskAndTell([&part]() { part.Count++; });", "static void AskAndTell(FO_LTA_NO_SCRIPTS const function<void()>& callback) { Ask(); callback(); }"), CHANGED),
    # An entity that gets another holder or none needs a lock of its own from then on, and the engine has one that comes and goes
    ("holder_lost", job(f"{FREE} int& uses {{item->_uses}}; {{ ScopedSyncContext locks {{}}; EnsureEntitySynced(item.get()); cr->_item = nullptr; item->SetParent(nullptr); }} uses++;", "", ", ptr<Critter> cr"), CHANGED),
    ("holder_lost_and_locked", job(f"{FREE} EnsureEntitySynced(item.get()); int& uses {{item->_uses}}; cr->_item = nullptr; item->SetParent(nullptr); uses++;", "", ", ptr<Critter> cr"), ""),
    ("holder_of_other_entity_lost", job(f"{FREE} int& steps {{cr->_steps}}; {{ ScopedSyncContext locks {{}}; EnsureEntitySynced(item.get()); cr->_item = nullptr; item->SetParent(nullptr); }} steps++;", "", ", ptr<Critter> cr"), ""),
    ("placed_before_wait", job("int& steps {cr->_steps}; Take(cr, item); steps++;", "static void Take(ptr<Critter> cr, ptr<Item> item) { cr->AddItem(item); ScopedSyncContext sync {}; sync.Sync(cr.get()); }", ", ptr<Critter> cr, ptr<Item> item"), CHANGED),
    ("ended_by_helper", job("int& uses {item->_uses}; Finish(item); uses++;", "static void Finish(ptr<Item> item) { item->MarkAsDestroyed(); }", ", ptr<Item> item"), CHANGED),
    ("other_entity_ended_by_helper", job("int& count {self->_count}; Finish(item); count++;", "static void Finish(ptr<Item> item) { item->MarkAsDestroyed(); }", ", ptr<Item> item"), ""),
    ("engine_unlocked", engine("StepUnlocked", "server->LockForPropertyAccess(); int& mark {server->_mark}; server->UnlockForPropertyAccess(); mark++;"), CHANGED),
    ("engine_unlocked_by_helper", engine("StepFreed", "server->LockForPropertyAccess(); int& mark {server->_mark}; Free(server); mark++;", "static void Free(ptr<Server> server) { server->UnlockForPropertyAccess(); }"), CHANGED),
    ("engine_locked", engine("StepLocked", "server->LockForPropertyAccess(); int& mark {server->_mark}; mark++; server->UnlockForPropertyAccess();"), ""),
    # Scripts that no call shows
    ("iterator_asks", job("int& count {self->_count}; for (int n : LoudSteps {}) { count += n; }", "struct LoudSteps { struct Place { int operator*() const { return At; } Place& operator++() { Ask(); ++At; return *this; } bool operator!=(const Place& other) const { return At != other.At; } int At {}; }; Place begin() const { return Place {}; } Place end() const { return Place {3}; } };"), UNSEEN),
    ("iterator_asks_nobody", job("int& count {self->_count}; for (int n : CalmSteps {}) { count += n; }", "struct CalmSteps { struct Place { int operator*() const { return At; } Place& operator++() { ++At; return *this; } bool operator!=(const Place& other) const { return At != other.At; } int At {}; }; Place begin() const { return Place {}; } Place end() const { return Place {3}; } };"), ""),
    ("initial_value_asks", job("int& count {self->_count}; Asked asked {1}; count += asked.Number;", "struct Asked { explicit Asked(int given) : Given {given} { } int Given; int Number {AskNext()}; };"), UNSEEN),
    ("default_argument_asks", job("int& count {self->_count}; const int more {More()}; count += more;", "static int More(int number = AskNext()) { return number; }"), UNSEEN),
    ("copy_of_compiler_asks", job("int& count {self->_count}; BellTower one {}; BellTower two {one}; count++;", "struct CopiedBell { CopiedBell() = default; CopiedBell(const CopiedBell& other) { Ask(); } };\nstruct BellTower { CopiedBell Bell {}; };"), UNSEEN),
    ("assignment_of_compiler_asks", job("int& count {self->_count}; RingTower one {}; RingTower two {}; two = one; count++;", "struct AssignedBell { AssignedBell& operator=(const AssignedBell& other) { Ask(); return *this; } };\nstruct RingTower { AssignedBell Bell {}; };"), UNSEEN),
    ("assignment_of_compiler_asks_nobody", job("int& count {self->_count}; CalmTower one {}; CalmTower two {}; two = one; count++;", "struct TouchedBell { TouchedBell& operator=(const TouchedBell& other) { Touch(); return *this; } };\nstruct CalmTower { TouchedBell Bell {}; };"), ""),
    ("handle_ends_asking_object", job("unique_ptr<HeldBell> bell {}; int& count {self->_count}; bell.reset(); count++;", "class HeldBell { public: ~HeldBell() { Ask(); } };"), CHANGED),
    ("list_ends_asking_objects", job("vector<unique_ptr<ListedBell>> bells {}; int& count {self->_count}; bells.clear(); count++;", "class ListedBell { public: ~ListedBell() { Ask(); } };"), CHANGED),
    ("handle_of_asking_object_looked_at", job("unique_ptr<SeenBell> bell {}; int& count {self->_count}; count += bell->Size;", "class SeenBell { public: ~SeenBell() { Ask(); } int Size {}; };"), ""),
    ("destructor_asks", job("int& count {self->_count}; EndedBell bell {}; bell.~EndedBell(); count++;", "class EndedBell { public: ~EndedBell() { Ask(); } };"), CHANGED),
    ("destructor_goes_along", job("LateGuard guard {self->_count}; Scripts(); guard.~LateGuard();", "class LateGuard { public: explicit LateGuard(int& count) : _count {count} { } ~LateGuard() { _count--; } int& _count; };"), CHANGED),
    ("destructor_goes_along_before", job("{ EarlyGuard guard {self->_count}; } Scripts();", "class EarlyGuard { public: explicit EarlyGuard(int& count) : _count {count} { } ~EarlyGuard() { _count--; } int& _count; };"), ""),
    # Loops go along the list between their passes
    ("loop", job("for (Part& part : self->_parts) { Scripts(); part.Count++; }"), CHANGED),
    ("loop_without_use", job("for (const auto& [key, part] : self->_slots) { int count {part.Count}; Scripts(); count++; }"), CHANGED),
    ("loop_of_iterator", job("for (auto it {self->_queue.begin()}; it != self->_queue.end(); ++it) { Scripts(); }"), CHANGED),
    ("loop_of_getter", job("for (const Part& part : self->GetParts()) { Scripts(); }"), CHANGED),
    ("loop_that_returns", job("for (Part& part : self->_parts) { if (part.Count > 0) { Scripts(); return; } }"), ""),
    ("loop_that_breaks", job("for (Part& part : self->_parts) { if (part.Count > 0) { Scripts(); break; } }"), ""),
    ("loop_before", job("for (Part& part : self->_parts) { part.Count++; } Scripts();"), ""),
    ("loop_of_index", job("for (int i {}; i < self->_count; i++) { self->_parts[i].Count++; Scripts(); }"), ""),
    # Functions that show the data or get them
    ("getter", job("Part& part {self->GetPart()}; Scripts(); part.Count++;"), CHANGED),
    ("getter_again", job("self->GetPart().Count++; Scripts(); self->GetPart().Count++;"), ""),
    ("getter_of_helper", job("Part& part {Find(self)}; Scripts(); part.Count++;", "static Part& Find(ptr<Host> host) { return host->GetPart(); }"), CHANGED),
    ("getter_after_scripts", job("Part& part {Find(self)}; part.Count++;", "static Part& Find(ptr<Host> host) { Scripts(); return host->_part; }"), ""),
    ("virtual_getter", job("Part& part {self->FindPart()}; Scripts(); part.Count++;"), CHANGED),
    ("helper", job("Add(self->_part); Scripts();", ADD), ""),
    ("helper_late", job("Add(self->_part);", ADD_LATE), LATE),
    ("helper_late_deeper", job("AddTwice(self->_part);", f"{ADD_LATE}\nstatic void AddTwice(Part& part) {{ Add(part); }}"), LATE),
    ("helper_recursive", job("Add(self->_part, true);", "static void Add(Part& part, bool again) { if (again) { Scripts(); Add(part, false); } part.Count++; }"), LATE),
    ("helper_template", job("Add(self->_part);", "template<typename T> static void Add(T& part) { Scripts(); part.Count++; }"), LATE),
    ("helper_pack", job("Add(self->_part, self->_other);", "template<typename... T> static void Add(T&... parts) { Scripts(); ((parts.Count++), ...); }"), LATE),
    ("helper_of_copy", job("Add(self->_part);", "static void Add(Part part) { Scripts(); part.Count++; }"), ""),
    ("helper_of_two_places", job("Part own {}; Part& part {Pick(self->_part, own)}; Scripts(); part.Count++;", "static Part& Pick(Part& one, Part& two) { return one.Count > 0 ? one : two; }"), CHANGED),
    ("helper_of_other_type", job("Way own {}; Way& way {Pick(self->_parts, own)}; Scripts(); way.Where = nullptr;", "static Way& Pick(const vector<Part>& parts, Way& way) { return way; }"), ""),
    ("method_late", job("self->_part.AddLate();"), LATE),
    ("override_late", job("base->Run(self->_count);", "class Runner { public: virtual void Run(int& count) { count++; } };\nclass LoudRunner : public Runner { public: void Run(int& count) override { Scripts(); count++; } };", ", ptr<Runner> base"), LATE),
    ("argument", job("Set(self->_part, Next());", "static void Set(Part& part, int count) { part.Count = count; }"), CHANGED),
    ("argument_of_element", job("self->_parts[0].Set(Next());"), CHANGED),
    ("argument_asks_for_element", job("self->_parts[0].Set(AskNext());"), CHANGED),
    ("argument_asks_for_field", job("self->_part.Set(AskNext());"), ""),
    ("argument_asks_for_list", job("self->_numbers.emplace_back(AskNext());"), ""),
    ("argument_asks_for_part_of_content", job("self->_content._parts.emplace_back(MakePart());", "static Part MakePart() { Ask(); return Part {}; }"), ""),
    ("argument_asks_for_range", job("self->_count = Sum(self->_numbers, AskNext());", "static int Sum(span<int> numbers, int more) { return numbers[0] + more; }"), CHANGED),
    ("argument_asks_for_object_behind_field", job("self->_current->Set(AskNext());"), CHANGED),
    ("argument_runs_scripts_for_list", job("self->_numbers.emplace_back(Next());"), CHANGED),
    ("event_with_reference", event("Bent", "Part&", "self->OnBent.Fire(self->_wing);"), LATE),
    ("event_with_pointer", event("Hit", "Part*", "Part* wing {&self->_wing}; self->OnHit.Fire(wing);"), LATE),
    ("event_with_value", event("Moved", "Part", "self->OnMoved.Fire(self->_wing);"), ""),
    ("event_with_reference_to_copy", event("Turned", "Part&", "Part wing {self->_wing}; self->OnTurned.Fire(wing);"), ""),
    ("unread_function", job("const Part* part {First(self->_parts)}; Scripts(); int count {part->Count};", "const Part* First(const vector<Part>& parts);"), CHANGED),
    ("unread_function_gives_number", job("int count {Count(self->_parts)}; Scripts(); count++;", "int Count(const vector<Part>& parts);"), ""),
    ("unread_function_fills", job("Way way {}; Fill(way, self->_part); Scripts(); way.Where->Count++;", "void Fill(Way& way, const Part& part);"), CHANGED),
    # What carries the way: records, lists and lambdas
    ("record", job("Way way {&self->_part}; Scripts(); way.Where->Count++;"), CHANGED),
    ("record_filled", job("Way way {}; way.Find(self->_part); Scripts(); way.Where->Count++;"), CHANGED),
    ("record_filled_by_helper", job("Way way {}; Fill(self, way); Scripts(); way.Where->Count++;", "static void Fill(ptr<Host> host, Way& way) { way.Where = &host->_part; }"), CHANGED),
    ("record_returned", job("Way way {Make(self)}; Scripts(); way.Where->Count++;", "static Way Make(ptr<Host> host) { Way way {}; way.Where = &host->_part; return way; }"), CHANGED),
    ("record_again", job("Way way {&self->_part}; way.Where->Count++; Scripts(); way = Way {&self->_part}; way.Where->Count++;"), ""),
    ("record_of_number", job("Note note {}; note.Size = self->_count; Scripts(); note.Size++;"), ""),
    ("record_filled_before_scripts", job("Way way {}; Fill(self, way); way.Where->Count++;", "static void Fill(ptr<Host> host, Way& way) { way.Where = &host->_part; Scripts(); }"), CHANGED),
    ("record_filled_after_scripts", job("Way way {}; Fill(self, way); way.Where->Count++;", "static void Fill(ptr<Host> host, Way& way) { Scripts(); way.Where = &host->_part; }"), ""),
    ("record_emptied", job("Way way {&self->_part}; Scripts(); way = Way {}; way.Where = &self->_part; way.Where->Count++;"), ""),
    # Braces find their values from left to right
    ("braces_ask_last", job("AskedLast both {&self->_parts[0], AskNext()}; both.Where->Count += both.Size;", "struct AskedLast { Part* Where; int Size; };"), CHANGED),
    ("braces_ask_first", job("AskedFirst both {AskNext(), &self->_parts[0]}; both.Where->Count += both.Size;", "struct AskedFirst { int Size; Part* Where; };"), ""),
    ("braces_with_entity", job("AskedOfHost both {self, &self->_parts[0], AskNext()}; both.Where->Count += both.Size;", "struct AskedOfHost { ptr<Host> Owner; Part* Where; int Size; };"), CHANGED),
    ("braces_of_array", job("Part* parts[2] {&self->_parts[0], Second(self)}; parts[0]->Count++;", "static Part* Second(ptr<Host> host) { Ask(); return &host->_part; }"), CHANGED),
    ("braces_of_numbers", job("AskedNumbers both {self->_count, AskNext()}; self->_count = both.One + both.Two;", "struct AskedNumbers { int One; int Two; };"), ""),
    ("braces_assigned", job("AskedAgain both {}; both = AskedAgain {&self->_parts[0], AskNext()}; both.Where->Count += both.Size;", "struct AskedAgain { Part* Where; int Size; };"), CHANGED),
    ("braces_for_function", job("Take(AskedGiven {&self->_parts[0], AskNext()});", "struct AskedGiven { Part* Where; int Size; };\nstatic void Take(const AskedGiven& both) { both.Where->Count += both.Size; }"), CHANGED),
    ("braces_returned", job("AskedMade both {Make(self)}; both.Where->Count += both.Size;", "struct AskedMade { Part* Where; int Size; };\nstatic AskedMade Make(ptr<Host> host) { return AskedMade {&host->_parts[0], AskNext()}; }"), CHANGED),
    ("braces_of_captures", job("const auto use {[where = &self->_parts[0], count = AskNext()]() { where->Count += count; }}; use();"), CHANGED),
    ("braces_of_captures_ask_first", job("const auto use {[count = AskNext(), where = &self->_parts[0]]() { where->Count += count; }}; use();"), ""),
    ("constructor", job("Finder finder {self}; Scripts(); finder.Where->Count++;", "struct Finder { explicit Finder(ptr<Host> host) : Where {&host->_part} { } Part* Where; };"), CHANGED),
    ("constructor_of_base", job("NearFinder finder {self->_part}; Scripts(); finder.Where->Count++;", "struct FarFinder { explicit FarFinder(Part& part) : Where {&part} { } Part* Where; };\nstruct NearFinder : public FarFinder { using FarFinder::FarFinder; };"), CHANGED),
    ("object_late", job("Worker worker {self->_part}; worker.Run();", "class Worker { public: explicit Worker(Part& part) : _part {part} { } void Run() { Scripts(); _part.Count++; } Part& _part; };"), LATE),
    ("class_template", job("Cell<Part> cell {}; cell.Set(self->_part); Scripts(); cell.Where->Count++;", "template<typename T> struct Cell { T* Where {}; void Set(T& value) { Where = &value; } };"), CHANGED),
    ("list", job("vector<Part*> parts {}; parts.emplace_back(&self->_part); Scripts(); for (Part* part : parts) { part->Count++; }"), CHANGED),
    ("list_filled_by_helper", job("vector<Part*> parts {}; Collect(self, parts); Scripts(); parts[0]->Count++;", "static void Collect(ptr<Host> host, vector<Part*>& parts) { parts.emplace_back(&host->_part); }"), CHANGED),
    ("list_emptied", job("vector<Part*> parts {}; parts.emplace_back(&self->_part); Scripts(); parts.clear(); parts.emplace_back(&self->_part); for (Part* part : parts) { part->Count++; }"), ""),
    ("list_replaced", job("vector<Part*> parts {}; parts.emplace_back(&self->_part); Scripts(); parts = vector<Part*> {}; parts.emplace_back(&self->_part); for (Part* part : parts) { part->Count++; }"), ""),
    ("list_never_emptied", job("vector<Part*> parts {}; for (int i {}; i < 3; i++) { parts.emplace_back(&self->_part); parts[0]->Count++; Scripts(); }"), CHANGED),
    ("list_emptied_in_loop", job("vector<Part*> parts {}; for (int i {}; i < 3; i++) { parts.clear(); parts.emplace_back(&self->_part); parts[0]->Count++; Scripts(); }"), ""),
    ("list_of_copies", job("vector<Part> parts {}; Collect(self, parts); Scripts(); parts[0].Count++;", "static void Collect(ptr<Host> host, vector<Part>& parts) { parts.emplace_back(host->_part); }"), ""),
    ("array", job("Part* parts[2] {}; parts[0] = &self->_part; Scripts(); parts[0]->Count++;"), CHANGED),
    ("optional", job("optional<Part*> part {&self->_part}; Scripts(); (*part)->Count++;"), CHANGED),
    ("exchange", job("Part* part {&self->_part}; Part* none {}; Part* old {exchange(part, none)}; Scripts(); old->Count++;"), CHANGED),
    ("exchange_of_new_value", job("Part* own {}; exchange(own, &self->_part); Scripts(); own->Count++;"), CHANGED),
    ("exchange_of_list", job("vector<Part> parts {exchange(self->_parts, vector<Part> {})}; Scripts(); for (Part& part : parts) { part.Count++; }"), ""),
    ("element_taken_out", "class NodeHost : public ServerEntity { public: node_list<Part> _nodes {}; };\nFO_SCRIPT_API void Job(ptr<NodeHost> self) { auto node {self->_nodes.extract(1)}; Scripts(); node.mapped().Count++; }", ""),
    ("union", job("PartOrNumber any {&self->_part}; Scripts(); any.Where->Count++;", "union PartOrNumber { Part* Where; int Number; };"), CHANGED),
    ("union_without_name", job("Tagged any {}; any.Where = &self->_part; Scripts(); any.Where->Count++;", "struct Tagged { int Kind {}; union { Part* Where; int Number; }; };"), CHANGED),
    ("union_of_numbers", job("LetterOrNumber any {self->_count}; Scripts(); self->_count = any.Number;", "union LetterOrNumber { int Number; char Letter; };"), ""),
    ("assignment_goes_along", job("LatePlace place {self->_count}; Scripts(); place = 5;", "class LatePlace { public: explicit LatePlace(int& value) : _value {&value} { } LatePlace& operator=(int value) { *_value = value; return *this; } int* _value; };"), CHANGED),
    ("assignment_goes_along_before", job("EarlyPlace place {self->_count}; place = 5; Scripts();", "class EarlyPlace { public: explicit EarlyPlace(int& value) : _value {&value} { } EarlyPlace& operator=(int value) { *_value = value; return *this; } int* _value; };"), ""),
    ("assignment_asks", job("LoudSink sink {}; int& count {self->_count}; sink = 1; count++;", "struct LoudSink { LoudSink& operator=(int) { Ask(); return *this; } };"), CHANGED),
    ("assignment_of_element_asks_for_place", job("ElementSink sinks[2] {}; sinks[AskNext()] = self->_parts[0];", "struct ElementSink { ElementSink& operator=(const Part& part) { _value = part.Count; return *this; } int _value {}; };"), "the other side of the assignment"),
    ("assignment_of_field_asks_for_place", job("FieldSink sinks[2] {}; sinks[AskNext()] = self->_part;", "struct FieldSink { FieldSink& operator=(const Part& part) { _value = part.Count; return *this; } int _value {}; };"), ""),
    # The right side of an assignment runs before the left one, whoever wrote the operator
    ("assignment_through_function_asks", job("Part own {}; PickPart(own, AskNext()) = self->_parts[0];", "static Part& PickPart(Part& part, int index) { return part; }"), "the other side of the assignment"),
    ("assignment_through_function", job("Part own {}; TakePart(own, 1) = self->_parts[0];", "static Part& TakePart(Part& part, int index) { return part; }"), ""),
    ("assignment_of_pointer_asks_for_place", job("Part* parts[2] {}; parts[AskNext()] = &self->_parts[0]; parts[0]->Count++;"), "the other side of the assignment"),
    ("assignment_without_body_asks_for_place", job("OpenSink sinks[2] {}; sinks[AskNext()] = self->_parts[0];", "struct OpenSink { OpenSink& operator=(const Part& part); };"), "the other side of the assignment"),
    ("assignment_asks_for_value", job("self->_sinks[0] = AskNext();", "struct NumberSink { NumberSink& operator=(int value) { _value = value; return *this; } int _value {}; };\nclass NumberHost : public Host { public: vector<NumberSink> _sinks {}; };").replace("ptr<Host> self", "ptr<NumberHost> self"), ""),
    ("assignment_in_place", job("other->_sink = 1;", "struct SlowSink { SlowSink& operator=(int value) { Ask(); _value = value; return *this; } int _value {}; };\nclass SinkHost : public Host { public: SlowSink _sink {}; };", ", ptr<SinkHost> other"), LATE),
    ("assignment_in_place_asks_nobody", job("other->_plug = 1;", "struct CalmPlug { CalmPlug& operator=(int value) { Touch(); _value = value; return *this; } int _value {}; };\nclass PlugHost : public Host { public: CalmPlug _plug {}; };", ", ptr<PlugHost> other"), ""),
    # The address of an object is found without any of its operators
    ("address_of_asking_object", job("AskingSink sink {}; int& count {self->_count}; AskingSink* place {addressof(sink)}; count++; place->_value++;", "struct AskingSink { AskingSink& operator=(int) { Ask(); return *this; } int _value {}; };"), ""),
    ("assignment_late", job("LateSink sink {}; sink = self->_part;", "struct LateSink { LateSink& operator=(Part& part) { Scripts(); part.Count++; return *this; } };"), LATE),
    ("swap", job("Part* own {}; Part* part {&self->_part}; swap(own, part); Scripts(); own->Count++;"), CHANGED),
    ("lambda", job("Part& part {self->_part}; auto add {[&part]() { part.Count++; }}; Scripts(); add();"), CHANGED),
    ("lambda_with_older_copy", job("Part* part {&self->_part}; const auto add {[part]() { part->Count++; }}; Scripts(); part = &self->_part; add();"), CHANGED),
    ("lambda_with_older_copy_of_all", job("Part* part {&self->_part}; const auto add {[=]() { part->Count++; }}; Scripts(); part = &self->_part; add();"), CHANGED),
    ("lambda_with_older_copy_of_record", job("Way way {&self->_part}; Way& same {way}; const auto add {[same]() { same.Where->Count++; }}; Scripts(); way = Way {&self->_part}; add();"), CHANGED),
    ("lambda_reads_its_copy_again", job("Part* part {&self->_part}; auto add {[part, self]() mutable { part = &self->_part; part->Count++; }}; Scripts(); add();"), ""),
    ("lambda_reads_only_its_copy_again", job("Part* part {&self->_part}; auto add {[part, self]() mutable { part = &self->_part; part->Count++; }}; Scripts(); add(); part->Count++;"), CHANGED),
    ("lambda_with_variable_read_again", job("Part* part {&self->_part}; const auto add {[&part]() { part->Count++; }}; Scripts(); part = &self->_part; add();"), ""),
    ("lambda_with_copy_of_part", job("Part& part {self->_part}; const auto count {[part]() { return part.Count; }}; Scripts(); self->_count = count();"), ""),
    ("lambda_with_own_capture", job("auto add {[part = &self->_part]() { Scripts(); part->Count++; }}; add();"), CHANGED),
    ("lambda_with_own_reference", job("auto add {[&part = self->_part]() { part.Count++; }}; Scripts(); add();"), CHANGED),
    ("lambda_with_own_reference_before", job("auto add {[&part = self->_part]() { part.Count++; }}; add(); Scripts();"), ""),
    ("lambda_with_parameter", job("auto add {[](auto& part) { Scripts(); part.Count++; }}; add(self->_part);"), CHANGED),
    ("lambda_that_finds", job("auto find {[&]() -> Part& { return self->_part; }}; Part& part {find()}; Scripts(); part.Count++;"), CHANGED),
    ("guard", job("Part& part {self->_part}; scope_exit done {[&part]() { part.Count++; }}; Scripts();"), CHANGED),
    ("callback", job("self->Each([](Part& part) { part.Count++; });"), ""),
    ("callback_late", job("Each(self, [](Part& part) { Scripts(); part.Count++; });", "static void Each(ptr<Host> host, const function<void(Part&)>& callback) { callback(host->_part); }"), "may have changed"),
    ("callback_keeps_address", job("Part* found {}; Visit(self->_parts, [&found](Part& part) { found = &part; }); Scripts(); found->Count++;", VISIT), CHANGED),
    ("callback_keeps_address_until_scripts", job("Part* found {}; Visit(self->_parts, [&found](Part& part) { found = &part; }); found->Count++; Scripts();", VISIT), ""),
    ("callback_keeps_number", job("int most {}; Visit(self->_parts, [&most](Part& part) { most = part.Count; }); Scripts(); self->_count = most;", VISIT), ""),
    ("callback_keeps_address_in_own_list", job("vector<Part> parts {self->_parts}; Part* found {}; Visit(parts, [&found](Part& part) { found = &part; }); Scripts(); found->Count++;", VISIT), ""),
    ("callback_handed_on_keeps_address", job("Part* found {}; Each(self, [&found](Part& part) { found = &part; }); Scripts(); found->Count++;", f"{VISIT}\nstatic void Each(ptr<Host> host, FO_LTA_NO_SCRIPTS const function<void(Part&)>& callback) {{ Visit(host->_parts, callback); }}"), CHANGED),
    ("callback_of_template_keeps_address", job("Part* found {}; Each(self, [&found](Part& part) { found = &part; }); Scripts(); found->Count++;", "template<typename F> void Each(ptr<Host> host, F&& callback) { for (Part& part : host->_parts) { callback(part); } }"), CHANGED),
    ("callback_returns_way", job("Use([self]() -> Part& { return self->_part; });", FIND), LATE),
    ("callback_returns_own_part", job("Part own {self->_part}; Use([&own]() -> Part& { return own; });", FIND), ""),
    ("callback_result_given_back", job("Part& part {With(self, [](ptr<Host> host) -> Part& { return host->_part; })}; Scripts(); part.Count++;", WITH), CHANGED),
    ("callback_result_given_back_and_used", job("Part& part {With(self, [](ptr<Host> host) -> Part& { return host->_part; })}; part.Count++; Scripts();", WITH), ""),
    ("algorithm_goes_on", job("any_of(self->_parts, [](const Part& part) { Scripts(); return true; });"), LATE),
    # Another name of an own variable leads to what the variable has by then
    ("own_by_reference", job(f"Note note {{}}; Note& same {{note}}; {FILL} Scripts(); same.Range[0]++;"), CHANGED),
    ("own_filled_by_reference", job(f"Note note {{}}; Note& same {{note}}; same.Range = {NUMBERS}; Scripts(); {USE}"), CHANGED),
    ("own_by_pointer", job(f"Note note {{}}; Note* way {{&note}}; {FILL} Scripts(); way->Range[0]++;"), CHANGED),
    ("own_filled_by_pointer", job(f"Note note {{}}; ptr<Note> way {{&note}}; way->Range = {NUMBERS}; Scripts(); {USE}"), CHANGED),
    ("own_range_by_pointer", job(f"span<int> range {{}}; span<int>* way {{&range}}; *way = {NUMBERS}; Scripts(); range[0]++;"), CHANGED),
    ("own_part_by_name", job(f"Note note {{}}; auto& [range, size] {{note}}; range = {NUMBERS}; Scripts(); {USE}"), CHANGED),
    ("own_by_element", job(f"Note note {{}}; vector<Note*> ways {{}}; ways.emplace_back(&note); for (Note* way : ways) {{ way->Range = {NUMBERS}; }} Scripts(); {USE}"), CHANGED),
    ("own_by_method", job(f"Note note {{}}; note.Self()->Range = {NUMBERS}; Scripts(); {USE}"), KEPT),
    ("own_by_helper", job(f"Note note {{}}; Fill(&note, {NUMBERS}); Scripts(); {USE}", "static void Fill(Note* note, span<int> range) { note->Range = range; }"), CHANGED),
    ("own_by_interface", job(f"Keeper keeper {{}}; Sink& sink {{keeper}}; sink.Set({NUMBERS}); Scripts(); keeper.Range[0]++;", "struct Sink { virtual void Set(span<int> range) = 0; };\nstruct Keeper : public Sink { span<int> Range {}; void Set(span<int> range) override { Range = range; } };"), CHANGED),
    ("own_by_lambda", job(f"Note note {{}}; auto fill {{[&]() {{ {FILL} }}}}; fill(); Scripts(); {USE}"), CHANGED),
    ("own_by_unread_function", job(f"Note note {{}}; vector<Note*> ways {{}}; Collect(ways, note); ways[0]->Range = {NUMBERS}; Scripts(); {USE}", "void Collect(vector<Note*>& ways, Note& note);"), KEPT),
    ("own_on_heap", job(f"auto note {{make_unique<Note>()}}; Note* way {{note.get()}}; way->Range = {NUMBERS}; Scripts(); note->Range[0]++;"), CHANGED),
    ("own_used_before", job(f"Note note {{}}; Note& same {{note}}; {FILL} same.Range[0]++; Scripts();"), ""),
    ("own_without_way", job("Note note {}; note.Size = self->_count; Note* way {&note}; Scripts(); way->Size++;"), ""),
    ("own_range_of_own_list", job("vector<int> numbers {self->_numbers}; Note note {}; Note& same {note}; same.Range = span<int>(numbers); Scripts(); note.Range[0]++;"), ""),
    # A storage object of the function is nobody else's, as long as it keeps what it has
    ("own_content", job("Content content {self->_content}; for (Part& part : content._parts) { Scripts(); part.Count++; }"), ""),
    ("own_content_of_helper", job("self->_count = Sum(self->_content);", "static int Sum(Content content) { int total {}; for (const Part& part : content._parts) { Scripts(); total += part.Count; } return total; }"), ""),
    ("own_content_by_name", job("const Content& content {self->_content}; for (const Part& part : content._parts) { Scripts(); int count {part.Count}; }"), CHANGED),
    ("own_content_moved", job("Content content {self->_content}; Part& part {content._parts[0]}; self->_content = move(content); Scripts(); part.Count++;"), CHANGED),
    ("own_content_swapped", job("Content content {self->_content}; Part& part {content._parts[0]}; swap(self->_content, content); Scripts(); part.Count++;"), CHANGED),
    # Whether a handle is null tells nothing about what it leads to; a raw pointer looks the same as the number that it leads to
    ("null_test_of_pointer", job("Part* part {self->_count > 0 ? &self->_part : nullptr}; Scripts(); if (part != nullptr) { self->_count++; }"), CHANGED),
    ("number_behind_pointer_asked", job("int* count {&self->_count}; Scripts(); if (*count) { Touch(); }"), CHANGED),
    ("number_behind_pointer_returned", job("ReadNumber(self);", "static int ReadNumber(ptr<Host> host) { int* count {&host->_count}; Scripts(); return *count; }"), CHANGED),
    ("null_test_of_handle", job("nptr<Part> part {self->_count > 0 ? &self->_part : nullptr}; Scripts(); if (part) { self->_count++; }"), ""),
    ("null_test_before_use", job("nptr<Part> part {&self->_part}; Scripts(); if (part) { part->Count++; }"), CHANGED),
    ("null_test_of_part", job("auto& [id, where] {other->_named}; Scripts(); if (where) { Touch(); }", "struct NamedWay { int Id {}; nptr<Part> Where; };\nclass NamedHost : public Host { public: NamedWay _named {}; };", ", ptr<NamedHost> other"), CHANGED),
    ("null_test_of_parameter", job("LookOnly(&self->_part);", "static void LookOnly(nptr<Part> part) { Scripts(); if (part) { Touch(); } }"), ""),
    ("null_test_of_name", job("Part*& part {self->_way.Where}; Scripts(); if (part != nullptr) { self->_count++; }"), CHANGED),
    # A whole new value along a pointer leaves the pointer where it leads
    ("new_value_along_pointer", job("Part* part {&self->_part}; *part = Part {}; Scripts(); part->Count++;"), CHANGED),
    ("new_value_along_handle", job("ptr<Part> part {&self->_part}; *part = self->_other; Scripts(); part->Count++;"), CHANGED),
    ("new_value_along_reference", job("Part& part {self->_part}; part = Part {}; Scripts(); part.Count++;"), CHANGED),
    ("new_value_along_pointer_of_helper", job("Clear(&self->_part);", "static void Clear(ptr<Part> part) { *part = Part {}; Scripts(); part->Count++; }"), LATE),
    ("new_value_in_loop", job("ptr<int> count {&self->_counts[1]}; for (int i {}; i < 3; i++) { *count = i; Scripts(); }"), CHANGED),
    ("new_value_of_own_way", job("Way own {}; ptr<Way> way {&own}; *way = Way {&self->_part}; Scripts(); own.Where->Count++;"), CHANGED),
    ("new_value_of_own_copy", job("Part own {}; Part* part {&own}; *part = self->_part; Scripts(); part->Count++;"), ""),
    ("new_value_then_read_again", job("ptr<Part> part {&self->_part}; *part = self->_other; Scripts(); part = &self->_part; part->Count++;"), ""),
    # Nobody but its own text answers for a virtual method of a class template
    ("grid", grid("Plain", "Block& block {*_blocks[index].get()}; block.Count++;"), ""),
    ("grid_block_before_scripts", grid("Late", "Block& block {*_blocks[index].get()}; Scripts(); block.Count++;"), CHANGED),
    ("grid_place_before_scripts", grid("Placed", "unique_ptr<Block>& found {_blocks[index]}; Scripts(); Block& block {*found.get()}; block.Count++;"), CHANGED),
    # Places where others may find it at any time
    ("field", job("self->_current = &self->_part;"), KEPT),
    ("field_of_record", job("self->_way = Way {&self->_part};"), KEPT),
    ("field_swapped", job(f"span<int> range {{self->_numbers}}; swap(self->_range, range);"), KEPT),
    ("static_variable", job("Current = &self->_part;", "static Part* Current {};"), KEPT),
    ("static_variable_of_helper", job("Keep(self->_part);", "static Part* Current {};\nstatic void Keep(Part& part) { Current = &part; }"), KEPT),
    ("object_of_caller", job("desk.Keep(self->_part);", "class Desk { public: void Keep(Part& part) { _part = &part; } Part* _part {}; };", ", Desk& desk"), KEPT),
    ("own_object_shown", job(f"Note note {{}}; Shown = &note; {FILL}", "static Note* Shown {};"), KEPT),
    ("counted_object", job(f"auto note {{make_shared<Note>()}}; note->Range = {NUMBERS};"), KEPT),
    ("counted_object_by_method", job(f"auto note {{make_shared<Note>()}}; note->Set({NUMBERS});"), KEPT),
    ("counted_object_made", job(f"auto note {{make_shared<Reader>({NUMBERS})}};", "struct Reader { explicit Reader(span<int> range) : Range {range} { } span<int> Range; };"), KEPT),
    ("counted_object_around_address", job("make_shared<Frame>(&self->_part);", "struct Frame { Part* Seen; };"), KEPT),
    ("counted_object_around_copy", job("make_shared<Print>(self->_part);", "struct Print { Part Seen; };"), ""),
    ("counted_object_made_of_address", job("make_shared<Lens>(&self->_part);", "struct Lens { explicit Lens(Part* watched) : Watched {watched} { } Part* Watched; };"), KEPT),
    ("counted_object_made_by_method", job("safe_alloc::make_shared<Mirror>(self->_part);", "struct Mirror { explicit Mirror(Part& facing) : Facing {facing} { } Part& Facing; };"), KEPT),
    ("atomic_way", job("atomic<Part*> way {}; way.store(&self->_part); Scripts(); way.load()->Count++;"), KEPT),
    ("atomic_way_of_file", job("Latest.store(&self->_part);", "static atomic<Part*> Latest {};"), KEPT),
    ("atomic_number", job("atomic<int> count {}; count.store(self->_count); Scripts(); self->_count = count.load();"), ""),
    ("handle_with_end_of_its_own", job("shared_ptr<Part> part {&self->_part, [](Part* old) { old->Count--; }}; Scripts();"), KEPT),
    ("hidden_objects_swapped", job("swap(self->_hidden, other->_hidden);", "", ", FO_LTA_REQUIRES_COVER ptr<Host> other"), ""),
    # Callbacks that are kept for later
    ("later", job("Part& part {self->_part}; Post([&part]() FO_DEFERRED { part.Count++; });"), LATER),
    ("later_copy", job("Part part {self->_part}; Post([part]() FO_DEFERRED { part.Count; });"), ""),
    ("later_object", job("Wire* wire {self->GetWire()}; Post([wire]() FO_DEFERRED { wire->Stop(); });"), LATER),
    ("later_unheld_object", radio("Unheld", "this"), LATER),
    ("later_held_object", radio("Held", "this, life = shared_from_this()"), ""),
    ("later_weakly_held_object", radio("Weak", "weak, this", "auto weak {weak_from_this()};"), ""),
    ("later_other_object_held", radio("Mixed", "life, this", "auto life {shared_from_this()}; life = shared_ptr<MixedRadio> {};"), LATER),
    # Scripts may come into the same function again, or into another one that uses the list, and they find it as it is
    ("list_of_thread", job("static thread_local vector<int> seen {}; seen.emplace_back(1); for (int n : seen) { Ask(); self->_count += n; }"), "leads into the static variable seen, which Ask at line"),
    ("list_of_thread_in_file", job("for (int n : SeenInFile) { Ask(); self->_count += n; }", "static thread_local vector<int> SeenInFile {};"), "leads into the static variable SeenInFile, which Ask at line"),
    ("list_of_thread_in_record", job("static thread_local Shelf shelf {}; for (int n : shelf.Seen) { Ask(); self->_count += n; }", "struct Shelf { vector<int> Seen {}; };"), "leads into the static variable shelf, which Ask at line"),
    ("list_of_thread_in_array", job("static thread_local vector<int> lists[2] {}; for (int n : lists[1]) { Ask(); self->_count += n; }"), "leads into the static variable lists, which Ask at line"),
    ("list_of_thread_behind_handle", job("static thread_local unique_ptr<vector<int>> seen {}; for (int n : *seen.get()) { Ask(); self->_count += n; }"), "leads into the static variable seen, which Ask at line"),
    # A constant handle, or a constant record, says nothing about what others still change there
    ("list_of_thread_behind_constant_handle", job("static thread_local const unique_ptr<vector<int>> seen {}; for (int n : *seen.get()) { Ask(); self->_count += n; }"), "leads into the static variable seen, which Ask at line"),
    ("mutable_list_of_thread_in_constant_record", job("static thread_local const Shelf shelf {}; for (int n : shelf.Seen) { Ask(); self->_count += n; }", "struct Shelf { mutable vector<int> Seen {}; };"), "leads into the static variable shelf, which Ask at line"),
    ("list_of_thread_in_constant_record", job("static thread_local const Shelf shelf {}; for (int n : shelf.Seen) { Ask(); self->_count += n; }", "struct Shelf { vector<int> Seen {}; };"), ""),
    ("constant_list_of_thread_behind_constant_handle", job("static thread_local const unique_ptr<const vector<int>> seen {}; for (int n : *seen.get()) { Ask(); self->_count += n; }"), ""),
    ("list_of_thread_by_method", job("static thread_local Shelf shelf {}; for (int n : shelf.GetSeen()) { Ask(); self->_count += n; }", "class Shelf { public: const vector<int>& GetSeen() const { return _seen; } private: vector<int> _seen {}; };"), "leads into the static variable shelf, which Ask at line"),
    ("text_of_thread_in_record", job("static thread_local Shelf shelf {}; basic_string_view name {shelf.Name}; Ask(); self->_count += name.size();", "struct Shelf { basic_string Name {}; };"), "leads into the static variable shelf, which Ask at line"),
    ("number_of_thread_in_record", job("static thread_local Shelf shelf {}; int& calls {shelf.Calls}; Ask(); self->_count += calls;", "struct Shelf { int Calls {}; };"), ""),
    ("list_of_thread_copied", job("static thread_local vector<int> seen {}; seen.emplace_back(1); const vector<int> mine {seen}; for (int n : mine) { Ask(); self->_count += n; }"), ""),
    ("list_of_thread_in_record_copied", job("static thread_local Shelf shelf {}; const vector<int> mine {shelf.Seen}; for (int n : mine) { Ask(); self->_count += n; }", "struct Shelf { vector<int> Seen {}; };"), ""),
    ("list_of_thread_without_scripts", job("static thread_local vector<int> seen {}; seen.emplace_back(1); for (int n : seen) { self->_count += n; } Ask();"), ""),
    ("constant_list_of_function", job("static const vector<int> steps {}; for (int n : steps) { Ask(); self->_count += n; }"), ""),
    ("constant_list_in_record", job("static const Shelf shelf {}; for (int n : shelf.Seen) { Ask(); self->_count += n; }", "struct Shelf { vector<int> Seen {}; };"), ""),
    ("constant_callback_of_class", job("Bell<function<void()>> bell {}; const function<void()>& ring {bell.Get()}; ring(); ring();", "template<typename T> struct Bell { static inline const T None {}; const T& Get() const { return None; } };"), ""),
    ("way_of_thread_put_back", job("const nptr<const Order> outer {LastOrder}; LastOrder = &order; scope_exit leave {[outer]() noexcept { LastOrder = outer; }}; Ask();", "struct Order { nptr<Critter> Who; };\nstatic thread_local nptr<const Order> LastOrder {};", ", const Order& order"), ""),
    # A field may have a mutex besides the lock of its entity, and scripts change it under both
    ("both_marks", "FO_SCRIPT_API void Job(ptr<Guest> self) { Wire* wire {self->GetWire()}; Ask(); wire->Stop(); }", CHANGED),
    ("both_marks_given_on", "static void StopLate(Wire* wire) { Ask(); wire->Stop(); }\nFO_SCRIPT_API void Job(ptr<Guest> self) { StopLate(self->GetWire()); }", LATE),
    ("both_marks_list", "FO_SCRIPT_API void Job(ptr<Guest> self) { int sum {}; for (int mark : self->_marks) { Ask(); sum += mark; } }", CHANGED),
    ("both_marks_counted", "FO_SCRIPT_API void Job(ptr<Guest> self) { shared_ptr<Wire> wire {self->HoldWire()}; Ask(); wire->Stop(); }", ""),
    # Bytes hold plain values only
    ("bytes", job("Part* part {reinterpret_cast<Part*>(&self->_bytes[0])}; Scripts(); part->Count++;"), CHANGED),
    ("bytes_of_pointer", job("Way* way {reinterpret_cast<Way*>(&self->_bytes[0])}; way->Where->Count++;"), BYTES),
    ("bytes_of_function", job("unsigned char bytes[64] {}; Way* way {reinterpret_cast<Way*>(bytes)}; Scripts(); way->Where->Count++;"), ""),
]


@pytest.fixture(scope="module")
def view_findings(tooling, tmp_path_factory) -> dict[str, list[dict[str, str]]]:  # noqa: F811
    return find_by_case(tmp_path_factory.mktemp("entity-views"), CASES, {"StaleEntityView"}, HEADER, LIBRARY)


@pytest.mark.parametrize("name, expected", [(name, expected) for name, _body, expected in CASES], ids=[case[0] for case in CASES])
def test_view(view_findings, name: str, expected: str) -> None:
    messages = [row["message"] for row in view_findings[name]]
    assert bool(messages) == bool(expected) and all(expected in message for message in messages), messages


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, "-q"]))
