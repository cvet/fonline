"""Tests for the entity-lifetime audit: scripts change the world only after native code has asked whether they may."""

from __future__ import annotations

import sys

import pytest

from test_native_source_audit_entity_lifetime import tooling  # noqa: F401
from test_native_source_audit_entity_locks import LOCKS_HEADER, find_by_case


MOVE = "    void Move() { _steps++; }\n"
HEADER = LOCKS_HEADER.replace(MOVE, MOVE + "    void AddAttachedCritter(ptr<Critter> cr) { _friends.emplace_back(cr); }\n") + r'''
class Bag : public ServerEntity
{
public:
    void Put(ptr<Item> item) { item->SetParent(this); _items.emplace_back(item); }
    void Move(ptr<Item> item) { WorldChangeBan::VerifyInactive(); Put(item); }
    int Count() const { return _count; }
    FO_LTA_PROVIDES_COVER vector<ptr<Item>> _items {};
    int _count {};
};
class Ship;
class Pilot : public ServerEntity
{
public:
    FO_LTA_PROVIDES_COVER atomic<Ship*> _ship {};
};
class Ship : public ServerEntity
{
public:
    FO_LTA_PROVIDES_COVER atomic<Pilot*> _pilot {};
};
class Prop
{
public:
    void AddPostSetter(function<void(ptr<Item>)> callback);
};
inline void CheckBan() { WorldChangeBan::VerifyInactive(); }
class Door
{
public:
    static void VerifyInactive() { }
};
class StaticItem : public Item
{
};
class StaticMap
{
public:
    void AddItem(ptr<StaticItem> item) { _all.emplace_back(item); }
    vector<ptr<StaticItem>> _all {};
};
class Land : public ServerEntity
{
public:
    vector<ptr<StaticItem>> _shown {};
    nptr<StaticMap> _statics {};
};
class work_thread
{
public:
    void add_job(function<void()> job);
};
class WorkerPool
{
public:
    void Submit(function<void()> job) { _job = job; }
    function<void()> _job {};
};
class Board
{
public:
    void add_job(function<void()> job) { _job = job; }
    function<void()> _job {};
};
class Box
{
public:
    virtual void Open(ptr<Bag> bag, ptr<Item> item) = 0;
};
function<void(ptr<Item>)> MakeUnread(ptr<Bag> bag);
void TakeUnread(ptr<Item> item);
'''

ASK = "WorldChangeBan::VerifyInactive();"
PUT = "Bag::Put -> ServerEntity::SetParent"
CAST = "template<typename T> T cast_from_void(void* value) { return static_cast<T>(value); }\ninline function<void(void*)> Bridge {};\n"
MOVED = "ptr<Bag> self, ptr<Item> item"
HANDLER = "[bag](ptr<Item> item) FO_DEFERRED { bag->Put(item); }"
JOB = "[bag, item]() FO_DEFERRED { bag->Put(item); }"

# Name of the case, functions of its file, text that the only expected finding must contain (empty for a clean file)
CASES = [
    # When the question comes
    ("asked", f"FO_SCRIPT_API void Job(ptr<Bag> self, ptr<Item> item) {{ {ASK} self->Put(item); }}", ""),
    ("asked_by_operation", "FO_SCRIPT_API void Job(ptr<Bag> self, ptr<Item> item) { self->Move(item); }", ""),
    ("asked_by_callee", "FO_SCRIPT_API void Job(ptr<Bag> self, ptr<Item> item) { CheckBan(); self->Put(item); }", ""),
    ("not_asked", "FO_SCRIPT_API void Job(ptr<Bag> self, ptr<Item> item) { self->Put(item); }", PUT),
    ("asked_too_late", f"FO_SCRIPT_API void Job(ptr<Bag> self, ptr<Item> item) {{ self->Put(item); {ASK} }}", PUT),
    ("changed_in_argument", f"static int Give(ptr<Bag> bag, ptr<Item> item) {{ bag->Put(item); return 1; }}\nstatic void Take(int count) {{ {ASK} }}\n"
     "FO_SCRIPT_API void Job(ptr<Bag> self, ptr<Item> item) { Take(Give(self, item)); }", "Give -> " + PUT),
    # On which paths
    ("asked_on_one_branch", f"FO_SCRIPT_API void Job(ptr<Bag> self, ptr<Item> item, bool there) {{ if (there) {{ {ASK} }} self->Put(item); }}", PUT),
    ("asked_on_both_branches", f"FO_SCRIPT_API void Job(ptr<Bag> self, ptr<Item> item, bool there) {{ if (there) {{ {ASK} }} else {{ CheckBan(); }} self->Put(item); }}", ""),
    ("asked_after_refusal", f"FO_SCRIPT_API void Job(ptr<Bag> self, ptr<Item> item, bool there) {{ if (!there) {{ return; }} {ASK} self->Put(item); }}", ""),
    ("asked_in_loop", f"FO_SCRIPT_API void Job(ptr<Bag> self, ptr<Item> item, int count) {{ for (int i = 0; i < count; i++) {{ {ASK} }} self->Put(item); }}", PUT),
    ("changed_in_loop", f"FO_SCRIPT_API void Job(ptr<Bag> self, ptr<Item> item, int count) {{ {ASK} for (int i = 0; i < count; i++) {{ self->Put(item); }} }}", ""),
    ("asked_in_switch", f"FO_SCRIPT_API void Job(ptr<Bag> self, ptr<Item> item, int kind) {{ switch (kind) {{ case 1: {ASK} break; default: break; }} self->Put(item); }}", PUT),
    ("refusal_caught", f"FO_SCRIPT_API void Job(ptr<Bag> self, ptr<Item> item) {{ try {{ {ASK} }} catch (...) {{ }} self->Put(item); }}", PUT),
    ("asked_in_condition", "static bool Check() { CheckBan(); return true; }\nFO_SCRIPT_API void Job(ptr<Bag> self, ptr<Item> item, bool there) { if (there && Check()) { } self->Put(item); }", PUT),
    # A callee has asked when every way out of it has
    ("callee_returns_first", f"static bool Ask(bool quiet) {{ if (quiet) {{ return false; }} {ASK} return true; }}\nFO_SCRIPT_API void Job({MOVED}, bool quiet) {{ Ask(quiet); self->Put(item); }}", PUT),
    ("callee_asks_first", f"static bool Ask(bool quiet) {{ {ASK} if (quiet) {{ return false; }} return true; }}\nFO_SCRIPT_API void Job({MOVED}, bool quiet) {{ Ask(quiet); self->Put(item); }}", ""),
    ("callee_throws_first", f"static bool Ask(bool quiet) {{ if (quiet) {{ throw 1; }} {ASK} return true; }}\nFO_SCRIPT_API void Job({MOVED}, bool quiet) {{ Ask(quiet); self->Put(item); }}", ""),
    ("operation_returns_first", f"static void Drop(ptr<Item> old) {{ if (old->IsDestroying()) {{ return; }} {ASK} old->MarkAsDestroying(); }}\nFO_SCRIPT_API void Job({MOVED}, ptr<Item> old) {{ Drop(old); self->Put(item); }}", PUT),
    ("callee_leaves_loop", f"static void Ask(int count) {{ for (int i = 0; i < count; i++) {{ if (i == 3) {{ return; }} }} {ASK} }}\nFO_SCRIPT_API void Job({MOVED}, int count) {{ Ask(count); self->Put(item); }}", PUT),
    ("callee_leaves_asked_loop", f"static void Ask(int count) {{ {ASK} for (int i = 0; i < count; i++) {{ if (i == 3) {{ return; }} }} }}\nFO_SCRIPT_API void Job({MOVED}, int count) {{ Ask(count); self->Put(item); }}", ""),
    ("lambda_asks", f"FO_SCRIPT_API void Job({MOVED}) {{ auto ask {{[]() {{ {ASK} }}}}; ask(); self->Put(item); }}", ""),
    ("lambda_returns_first", f"FO_SCRIPT_API void Job({MOVED}, bool quiet) {{ auto ask {{[&]() {{ if (quiet) {{ return; }} {ASK} }}}}; ask(); self->Put(item); }}", PUT),
    ("other_question", f"FO_SCRIPT_API void Job({MOVED}) {{ Door::VerifyInactive(); self->Put(item); }}", PUT),
    # What changes the world
    ("destroyed", "FO_SCRIPT_API void Job(ptr<Item> self) { self->MarkAsDestroying(); }", "Entity::MarkAsDestroying"),
    ("linked", "FO_SCRIPT_API void Job(ptr<Pilot> self, ptr<Ship> ship) { self->_ship.store(ship.get()); ship->_pilot.store(self.get()); }", "_ship"),
    ("read", "FO_SCRIPT_API int Job(ptr<Bag> self) { return self->Count(); }", ""),
    ("written", "FO_SCRIPT_API void Job(ptr<Item> self) { self->SetValue(1); }", ""),
    ("listed", f"FO_SCRIPT_API void Job({MOVED}) {{ self->_items.emplace_back(item); }}", ""),
    ("attached", "FO_SCRIPT_API void Job(ptr<Critter> self, ptr<Critter> other) { self->AddAttachedCritter(other); }", "Critter::AddAttachedCritter"),
    ("static_list", "FO_SCRIPT_API void Job(ptr<Land> self) { self->_shown.clear(); }", "_shown"),
    ("static_list_asked", f"FO_SCRIPT_API void Job(ptr<Land> self) {{ {ASK} self->_shown.clear(); }}", ""),
    ("static_list_by_name", "FO_SCRIPT_API void Job(ptr<Land> self) { vector<ptr<StaticItem>>& shown {self->_shown}; shown.clear(); }", "shown"),
    ("static_list_of_its_own", "FO_SCRIPT_API void Job(ptr<Land> self) { vector<ptr<StaticItem>> found {}; for (ptr<StaticItem> item : self->_shown) { found.emplace_back(item); } }", ""),
    ("static_map", "FO_SCRIPT_API void Job(ptr<Land> self, ptr<StaticItem> item) { self->_statics->AddItem(item); }", "_statics"),
    ("static_map_given", "static void Fill(ptr<StaticMap> made, ptr<StaticItem> item) { made->AddItem(item); }\nFO_SCRIPT_API void Job(ptr<Land> self, ptr<StaticItem> item) { Fill(self->_statics.take_not_null(), item); }", "Fill -> made"),
    ("static_map_given_with_question", f"static void Fill(ptr<StaticMap> made, ptr<StaticItem> item) {{ {ASK} made->AddItem(item); }}\nFO_SCRIPT_API void Job(ptr<Land> self, ptr<StaticItem> item) {{ Fill(self->_statics.take_not_null(), item); }}", ""),
    ("static_map_given_by_reference", f"static void Fill(StaticMap& made, ptr<StaticItem> item) {{ made.AddItem(item); }}\nFO_SCRIPT_API void Job(ptr<Land> self, ptr<StaticItem> item) {{ Fill(*self->_statics.get(), item); }}", "Job reaches _statics"),
    ("static_map_of_its_maker", "FO_SCRIPT_API void Job(ptr<StaticItem> self) { ptr<StaticMap> made {make_refcounted<StaticMap>()}; made->AddItem(self); }", ""),
    ("static_list_of_new_object", "class Grid { public: explicit Grid(ptr<StaticItem> item) { _cells.emplace_back(item); } vector<ptr<StaticItem>> _cells {}; };\n"
     "FO_SCRIPT_API void Job(ptr<StaticItem> self) { Grid grid {self}; }", ""),
    ("static_list_given_to_new_object", "class Filler { public: explicit Filler(vector<ptr<StaticItem>>& list) { list.clear(); } };\n"
     "FO_SCRIPT_API void Job(ptr<Land> self) { Filler filler {self->_shown}; }", "_shown"),
    ("static_list_by_address", "inline function<void(void*)> Bridge {};\nstatic void Native(void* list) { reinterpret_cast<vector<ptr<StaticItem>>*>(list)->clear(); }\nvoid Job() { Bridge = &Native; }", "Native reaches a list of static items"),
    ("static_list_that_no_object_has", "inline function<void(void*)> Bridge {};\nstatic void Native(void* list) { reinterpret_cast<vector<nptr<const StaticItem>>*>(list)->clear(); }\nvoid Job() { Bridge = &Native; }", ""),
    ("static_list_by_cast", CAST + "static void Native(void* list) { cast_from_void<vector<ptr<StaticItem>>*>(list)->clear(); }\nvoid Job() { Bridge = &Native; }", "Native reaches a list of static items"),
    ("static_list_that_no_object_has_by_cast", CAST + "static void Native(void* list) { cast_from_void<vector<nptr<const StaticItem>>*>(list)->clear(); }\nvoid Job() { Bridge = &Native; }", ""),
    ("static_list_of_a_template", "template<typename T> class Shelf { public: vector<nptr<T>> _rows {}; };\nclass Yard : public ServerEntity { public: Shelf<StaticItem> _shelf {}; };\n"
     "inline function<void(void*)> Bridge {};\nstatic void Native(void* list) { reinterpret_cast<vector<nptr<StaticItem>>*>(list)->clear(); }\nvoid Job() { Bridge = &Native; }", "Native reaches a list of static items"),
    ("static_list_that_an_event_gets", "template<typename... Args> class Signal { public: function<void(Args...)> _handler {}; };\n"
     "class Yard : public ServerEntity { public: Signal<vector<ptr<const StaticItem>>&> _signal {}; };\n" + CAST
     + "static void Native(void* list) { cast_from_void<vector<ptr<const StaticItem>>*>(list)->clear(); }\nvoid Job() { Bridge = &Native; }", ""),
    ("static_list_of_a_program", "static vector<nptr<StaticItem>> All {};\ninline function<void(void*)> Bridge {};\nstatic void Native(void* list) { reinterpret_cast<vector<nptr<StaticItem>>*>(list)->clear(); }\nvoid Job() { Bridge = &Native; }", "Native reaches a list of static items"),
    # Who may run below a ban
    ("job", "void Job(ptr<Bag> bag, ptr<Item> item) { bag->Put(item); }", ""),
    ("bridge", "inline function<void(void*)> Bridge {};\nstatic void Native(void* value) { ptr<Bag> bag {reinterpret_cast<Bag*>(value)}; bag->Put(make_refcounted<Item>()); }\nvoid Job() { Bridge = &Native; }", "Native reaches " + PUT),
    ("property_handler", "void Job(ptr<Prop> prop, ptr<Bag> bag) { prop->AddPostSetter([bag](ptr<Item> item) FO_DEFERRED { bag->Put(item); }); }", "a callback of Job"),
    ("property_handler_asks", "void Job(ptr<Prop> prop, ptr<Bag> bag) { prop->AddPostSetter([bag](ptr<Item> item) FO_DEFERRED { bag->Move(item); }); }", ""),
    ("handler_after_question", f"void Job(ptr<Prop> prop, ptr<Bag> bag) {{ {ASK} prop->AddPostSetter({HANDLER}); }}", "a callback of Job"),
    ("handler_by_name", f"void Job(ptr<Prop> prop, ptr<Bag> bag) {{ auto handler {{{HANDLER}}}; prop->AddPostSetter(handler); }}", "a callback of Job"),
    ("handler_by_helper", f"static void Hang(ptr<Prop> prop, function<void(ptr<Item>)> callback) {{ prop->AddPostSetter(move(callback)); }}\nvoid Job(ptr<Prop> prop, ptr<Bag> bag) {{ Hang(prop, {HANDLER}); }}", "a callback of Job"),
    ("handler_from_factory", f"static function<void(ptr<Item>)> Make(ptr<Bag> bag) {{ return {HANDLER}; }}\nvoid Job(ptr<Prop> prop, ptr<Bag> bag) {{ prop->AddPostSetter(Make(bag)); }}", "a callback of Make"),
    ("handler_from_field", f"class Kept {{ public: function<void(ptr<Item>)> _callback {{}}; }};\nvoid Job(ptr<Prop> prop, ptr<Kept> kept, ptr<Bag> bag) {{ kept->_callback = {HANDLER}; prop->AddPostSetter(kept->_callback); }}", "a callback of Job"),
    ("handler_in_job", f"void Job(ptr<WorkerPool> pool, ptr<Prop> prop, ptr<Bag> bag) {{ pool->Submit([prop, bag]() FO_DEFERRED {{ prop->AddPostSetter({HANDLER}); }}); }}", "a callback of Job"),
    ("handler_nobody_read", "void Job(ptr<Prop> prop, ptr<Bag> bag) { prop->AddPostSetter(MakeUnread(bag)); }", "a callback from MakeUnread"),
    ("handler_function_nobody_read", "void Job(ptr<Prop> prop) { prop->AddPostSetter(&TakeUnread); }", "hands on TakeUnread, whose body"),
    ("handler_is_the_change", "void Job(ptr<Prop> prop) { prop->AddPostSetter(&Item::MarkAsDestroying); }", "hands on Entity::MarkAsDestroying, which"),
    # Jobs and threads start on a stack of their own
    ("job_of_pool", f"void Job(ptr<WorkerPool> pool, ptr<Bag> bag, ptr<Item> item) {{ pool->Submit({JOB}); }}", ""),
    ("job_of_thread", f"void Job(ptr<work_thread> thread, ptr<Bag> bag, ptr<Item> item) {{ thread->add_job({JOB}); }}", ""),
    ("job_wrapped", f"static function<void()> Wrap(function<void()> job) {{ return [job]() FO_DEFERRED {{ job(); }}; }}\nvoid Job(ptr<work_thread> thread, ptr<Bag> bag, ptr<Item> item) {{ thread->add_job(Wrap({JOB})); }}", ""),
    ("job_of_another_class", f"void Job(ptr<Board> board, ptr<Bag> bag, ptr<Item> item) {{ board->add_job({JOB}); }}", "a callback of Job"),
    ("job_kept", f"void Job(ptr<Bag> bag, ptr<Item> item) {{ Post({JOB}); }}", "a callback of Job"),
    # Bans of a function's own
    ("below_own_ban", f"FO_SCRIPT_API void Job({MOVED}) {{ {ASK} WorldChangeBan ban {{}}; self->Put(item); }}", "below a WorldChangeBan of its own"),
    ("helper_that_never_returns_below_own_ban", "static void Fail() { throw 1; }\nFO_SCRIPT_API void Job(ptr<Bag> self) { WorldChangeBan ban {}; if (self->Count() == 0) { Fail(); } }", ""),
    ("after_own_ban", f"FO_SCRIPT_API void Job({MOVED}) {{ {ASK} {{ WorldChangeBan ban {{}}; self->Count(); }} self->Put(item); }}", ""),
    ("job_below_own_ban", f"void Job({MOVED}) {{ WorldChangeBan ban {{}}; self->Put(item); }}", "below a WorldChangeBan of its own"),
    # Functions that run where no tree shows the call
    ("destructor", "class PutsAtEnd { public: ~PutsAtEnd() { _bag->Put(_item); } ptr<Bag> _bag; ptr<Item> _item; };\nFO_SCRIPT_API void Job(ptr<Bag> self, ptr<Item> item) { PutsAtEnd putter {self, item}; }", "the compiler may call it"),
    ("constructor", "class PutsAtStart { public: PutsAtStart(ptr<Bag> bag, ptr<Item> item) { bag->Put(item); } };\nvoid Job(ptr<Bag> bag, ptr<Item> item) { PutsAtStart putter {bag, item}; }", "the compiler may call it"),
    ("constructor_asks", "class MovesAtStart { public: MovesAtStart(ptr<Bag> bag, ptr<Item> item) { bag->Move(item); } };\nvoid Job(ptr<Bag> bag, ptr<Item> item) { MovesAtStart putter {bag, item}; }", ""),
    ("override_for_library", "class Crate : public Subscriber<ptr<Item>> { public: explicit Crate(ptr<Bag> bag) : _bag {bag} { } void OnEvent(ptr<Item> item) override { _bag->Put(item); } ptr<Bag> _bag; };", "a library may call it"),
    ("override_for_library_asked", f"class Crate : public Subscriber<ptr<Item>> {{ public: explicit Crate(ptr<Bag> bag) : _bag {{bag}} {{ }} void OnEvent(ptr<Item> item) override {{ {ASK} _bag->Put(item); }} ptr<Bag> _bag; }};", ""),
    # Functions that somebody else calls
    ("local_function", "FO_SCRIPT_API void Job(ptr<Bag> self, ptr<Item> item) { auto put {[&]() { self->Put(item); }}; put(); }", PUT),
    ("local_function_asked", f"FO_SCRIPT_API void Job(ptr<Bag> self, ptr<Item> item) {{ auto put {{[&]() {{ self->Put(item); }}}}; {ASK} put(); }}", ""),
    ("function_handed_on", "static void Each(const function<void()>& callback) { callback(); }\nFO_SCRIPT_API void Job(ptr<Bag> self, ptr<Item> item) { Each([&]() { self->Put(item); }); }", PUT),
    ("function_of_library", f"FO_SCRIPT_API void Job(ptr<Bag> self) {{ any_of(self->_items, [&](ptr<Item> item) {{ self->Put(item); return true; }}); }}", PUT),
    ("function_of_library_asked", f"FO_SCRIPT_API void Job(ptr<Bag> self) {{ {ASK} any_of(self->_items, [&](ptr<Item> item) {{ self->Put(item); return true; }}); }}", ""),
    ("at_the_end", f"FO_SCRIPT_API void Job({MOVED}) {{ scope_exit back {{[&]() {{ self->Put(item); }}}}; {ASK} }}", PUT),
    ("at_the_end_asked", f"FO_SCRIPT_API void Job({MOVED}) {{ {ASK} scope_exit back {{[&]() {{ self->Put(item); }}}}; }}", ""),
    ("template", f"template<typename T> static void Hand(ptr<T> bag, ptr<Item> item) {{ bag->Put(item); }}\nFO_SCRIPT_API void Job({MOVED}) {{ Hand<Bag>(self, item); }}", "Hand -> " + PUT),
    ("template_asked", f"template<typename T> static void Hand(ptr<T> bag, ptr<Item> item) {{ bag->Move(item); }}\nFO_SCRIPT_API void Job({MOVED}) {{ Hand<Bag>(self, item); }}", ""),
    ("overridden", "class Lid { public: virtual void Open(ptr<Bag> bag, ptr<Item> item) = 0; };\nclass Chest : public Lid { public: void Open(ptr<Bag> bag, ptr<Item> item) override { bag->Put(item); } };\n"
     "FO_SCRIPT_API void Job(ptr<Bag> self, ptr<Item> item, ptr<Lid> lid) { lid->Open(self, item); }", "Chest::Open -> " + PUT),
    ("overridden_asks_sometimes", f"class Guard {{ public: virtual void Ask() {{ {ASK} }} }};\nclass Lazy : public Guard {{ public: void Ask() override {{ }} }};\n"
     "FO_SCRIPT_API void Job(ptr<Bag> self, ptr<Item> item, ptr<Guard> guard) { guard->Ask(); self->Put(item); }", PUT),
    ("recursion", f"static void Next(ptr<Bag> bag, ptr<Item> item, int count) {{ {ASK} bag->Put(item); if (count > 0) {{ Next(bag, item, count - 1); }} }}\n"
     "FO_SCRIPT_API void Job(ptr<Bag> self, ptr<Item> item) { Next(self, item, 3); }", ""),
]


@pytest.fixture(scope="module")
def ban_rows(tooling, tmp_path_factory) -> dict[str, list[dict[str, str]]]:  # noqa: F811
    cases = [(name, body.replace("Native", f"Native_{name}").replace("Bridge", f"Bridge_{name}"), expected) for name, body, expected in CASES]
    return find_by_case(tmp_path_factory.mktemp("entity-bans"), cases, {"WorldChangeWithoutBanCheck"}, HEADER)


@pytest.mark.parametrize("name, expected", [(name, expected) for name, _body, expected in CASES], ids=[case[0] for case in CASES])
def test_ban_rule(ban_rows, name: str, expected: str) -> None:
    messages = [row["message"].replace(f"_{name}", "") for row in ban_rows[name]]

    if expected:
        assert len(messages) == 1 and expected in messages[0], messages
    else:
        assert messages == []


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, "-q"]))
