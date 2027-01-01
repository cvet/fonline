"""Tests for the last proof of the entity-lifetime audit: nothing new is given to an entity whose destruction has begun, and whoever begins one ends it."""

from __future__ import annotations

import sys

import pytest

from test_native_source_audit_entity_lifetime import run_audit, tooling, write_tree  # noqa: F401
from test_native_source_audit_entity_locks import CONTAINERS, FIND, LOCKS_HEADER, RUNNERS, find_by_case, with_counted_registry


# A critter takes riders and items, so it must not be in the middle of its own destruction by then
HEADER = LOCKS_HEADER
HEADER = HEADER.replace("    void Move() { _steps++; }\n", "    void Move() { _steps++; }\n    FO_LTA_BEFORE_DESTRUCTION void Mount() { _steps++; }\n")
HEADER = HEADER.replace("    void MarkAsDestroying() noexcept { _destroying.store(true); }\n", "    void MarkAsDestroying() noexcept { _destroying.store(true); }\n    void MarkAsUnloading() noexcept { _destroying.store(true); }\n")
HEADER = HEADER.replace("    void Sync(nptr<ServerEntity> entity);\n", "    void Sync(nptr<ServerEntity> entity);\n    void SyncHolder(nptr<ServerEntity> entity);\n")
HEADER += "class FO_LTA_NEVER_DESTROYED Stone : public ServerEntity { };\n"
HEADER += "class Twin : public ServerEntity { public: FO_LTA_PROVIDES_COVER atomic<Twin*> _twin {}; };\n"
LOCKED = f"{FIND} ScopedSyncContext locks {{}}; locks.Sync(cr.get());"
ASKED = "if (self->IsDestroying()) { return; }"
LISTED = "ptr<Map> self, FO_LTA_REQUIRES_COVER vector<ptr<Critter>> all"
BEGIN_ALL = "for (ptr<Critter> cr : all) { if (cr->IsDestroying()) { report_and_exit(\"\"); } cr->MarkAsDestroying(); }"
END_ALL = "for (ptr<Critter> cr : all) { cr->MarkAsDestroyed(); }"
ASK_ITEMS = "for (ptr<Item> item : self->GetItems()) { if (item->IsDestroying()) { throw 1; } }"
BEGIN_ITEMS = "for (ptr<Item> item : self->GetItems()) { item->MarkAsDestroying(); }"
END_ITEMS = "for (ptr<Item> item : self->GetItems()) { item->MarkAsDestroyed(); }"
DESTROY_WITH_ITEMS = f"{ASKED} self->MarkAsDestroying(); {BEGIN_ITEMS} {END_ITEMS} self->MarkAsDestroyed();"
FINISH = "static void Finish(FO_LTA_OWNS_DESTRUCTION ptr<Critter> cr) { cr->MarkAsDestroyed(); }\n"
KEEPER = "class {0} : public Critter {{ public: void Keep(FO_LTA_BEFORE_DESTRUCTION ptr<Item> item) {{ _kept = item->GetId(); }} int _kept {{}}; }};\n"
# A factory gives its arguments to the constructor of the new object, which only its body names
FACTORY = "template<typename T> struct unique_ptr { T* _value; };\ntemplate<typename T, typename... Args> unique_ptr<T> make_unique(Args&&... args) { return {new T {args...}}; }\n"

# Name of the case, functions of its file, text that the only expected finding must contain, or one text for each (empty for a clean file)
CASES = [
    ("export", "FO_SCRIPT_API void Job(ptr<Critter> self) { self->Mount(); }", "self may be in the middle of its destruction (the caller)"),
    ("export_checked", "FO_SCRIPT_API void Job(ptr<Critter> self) { if (self->IsDestroying()) { return; } self->Mount(); }", ""),
    ("destroyed_is_another_question", "FO_SCRIPT_API void Job(ptr<Critter> self) { if (self->IsDestroyed()) { return; } self->Mount(); }", "self may be"),
    ("other_method", "FO_SCRIPT_API void Job(ptr<Critter> self) { self->Move(); }", ""),
    ("one_branch", "FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) { if (flag && self->IsDestroying()) { return; } self->Mount(); }", "self may be"),
    ("after_scripts", "FO_SCRIPT_API void Job(ptr<Critter> self) { if (self->IsDestroying()) { return; } Scripts(); self->Mount(); }", "Scripts at line"),
    ("after_wait", f"void Job(ptr<Server> server, nptr<Critter> other) {{ {LOCKED} if (cr->IsDestroying()) {{ return; }} locks.Sync(other); locks.Sync(cr.get()); cr->Mount(); }}", "Sync at line"),
    ("after_wait_held", "FO_SCRIPT_API void Job(ptr<Critter> self, nptr<Critter> other) { if (self->IsDestroying()) { return; } { ScopedSyncContext locks {}; locks.Sync(other); } self->Mount(); }", "Sync at line"),
    ("under_ban", "FO_SCRIPT_API void Job(ptr<Critter> self) { if (self->IsDestroying()) { return; } WorldChangeBan ban {}; Scripts(); self->Mount(); }", ""),
    ("registry", f"void Job(ptr<Server> server) {{ {LOCKED} cr->Mount(); }}", "cr may be"),
    ("registry_checked", f"void Job(ptr<Server> server) {{ {LOCKED} if (cr->IsDestroying()) {{ return; }} cr->Mount(); }}", ""),
    ("created", "void Job() { ptr<Critter> cr {make_refcounted<Critter>()}; cr->Mount(); }", ""),
    ("created_after_scripts", "void Job(ptr<Server> server) { ptr<Critter> cr {make_refcounted<Critter>()}; EnsureFreshEntitySynced(cr.get()); server->RegisterCritter(cr); Scripts(); cr->Mount(); }", "Scripts at line"),
    ("mounted_by_new_instance", "template<typename T> class Rider { public: Rider(ptr<Critter> cr, T) { cr->Mount(); } };\nFO_SCRIPT_API void Job(ptr<Critter> self) { auto made {make_unique<Rider<int>>(self, 1)}; }", "self may be in the middle of its destruction (the caller) and is used by make_unique"),
    ("mounted_by_new_instance_checked", f"template<typename T> class Groom {{ public: Groom(ptr<Critter> cr, T) {{ cr->Mount(); }} }};\nFO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} auto made {{make_unique<Groom<int>>(self, 1)}}; }}", ""),
    ("own_destruction", "FO_SCRIPT_API void Job(ptr<Critter> self) { if (self->IsDestroying()) { return; } self->MarkAsDestroying(); self->Mount(); self->MarkAsDestroyed(); }", "its own destruction"),
    ("remembered", "FO_SCRIPT_API void Job(ptr<Critter> self) { bool ending {self->IsDestroying()}; if (!ending) { self->Mount(); } }", ""),
    ("remembered_before_scripts", "FO_SCRIPT_API void Job(ptr<Critter> self) { bool ending {self->IsDestroying()}; Scripts(); if (!ending) { self->Mount(); } }", "self may be"),
    # What a function asks of its callers and what it tells them
    ("helper", "static void Ride(ptr<Critter> cr) { cr->Mount(); }\nFO_SCRIPT_API void Job(ptr<Critter> self) { Ride(self); }", "is used by Ride"),
    ("helper_checked", "static void Ride(ptr<Critter> cr) { cr->Mount(); }\nFO_SCRIPT_API void Job(ptr<Critter> self) { if (self->IsDestroying()) { return; } Ride(self); }", ""),
    ("helper_of_helper", "static void Ride(ptr<Critter> cr) { cr->Mount(); }\nstatic void Trot(ptr<Critter> cr) { Ride(cr); }\nFO_SCRIPT_API void Job(ptr<Critter> self) { Trot(self); }", "is used by Trot; ask IsDestroying() first; the use is Critter::Mount in Ride at helper_of_helper.cpp:2"),
    ("helper_of_helper_checked", "static void Ride(ptr<Critter> cr) { cr->Mount(); }\nstatic void Trot(ptr<Critter> cr) { if (cr->IsDestroying()) { return; } Ride(cr); }\nFO_SCRIPT_API void Job(ptr<Critter> self) { Trot(self); }", ""),
    ("helper_launches", "static void Ride(ptr<Critter> cr) { Scripts(); cr->Mount(); }\nFO_SCRIPT_API void Job(ptr<Critter> self) { if (self->IsDestroying()) { return; } Ride(self); }", "Ride: cr may be"),
    ("helper_answers", "static bool Lives(ptr<Critter> cr) { return !cr->IsDestroying(); }\nFO_SCRIPT_API void Job(ptr<Critter> self) { if (!Lives(self)) { return; } self->Mount(); }", ""),
    ("helper_finds", "static nptr<Critter> Find(ptr<Server> server) { nptr<Critter> cr {server->FindCritter(1)}; if (!cr || cr->IsDestroying()) { return nptr<Critter> {}; } return cr; }\nvoid Job(ptr<Server> server) { nptr<Critter> cr {Find(server)}; if (cr) { cr->Mount(); } }", ""),
    ("helper_finds_before_scripts", "static nptr<Critter> Find(ptr<Server> server) { nptr<Critter> cr {server->FindCritter(1)}; if (!cr || cr->IsDestroying()) { return nptr<Critter> {}; } scope_exit after {[]() noexcept { Scripts(); }}; return cr; }\nvoid Job(ptr<Server> server) { nptr<Critter> cr {Find(server)}; if (cr) { cr->Mount(); } }", "the result of Find"),
    ("function_value", "static void Ride(ptr<Critter> cr) { cr->Mount(); }\nusing Handler = void (*)(ptr<Critter>);\nHandler Choose() { return &Ride; }", "Ride: cr may be"),
    ("override_for_library", "class Rig : public Subscriber<ptr<Critter>> { public: void OnEvent(ptr<Critter> cr) override { cr->Mount(); } };", "Rig::OnEvent: cr may be"),
    ("override_for_library_checked", "class Rig : public Subscriber<ptr<Critter>> { public: void OnEvent(ptr<Critter> cr) override { if (cr->IsDestroying()) { return; } cr->Mount(); } };", ""),
    ("override_read", "class Latch { public: virtual void OnCritter(ptr<Critter> cr) = 0; };\nclass Raft : public Latch { public: void OnCritter(ptr<Critter> cr) override { cr->Mount(); } };\nFO_SCRIPT_API void Job(ptr<Critter> self, Raft& raft) { if (self->IsDestroying()) { return; } raft.OnCritter(self); }", ""),
    ("deferred", "FO_SCRIPT_API void Job(ptr<Critter> self) { if (self->IsDestroying()) { return; } Post([self]() FO_DEFERRED { self->Mount(); }); }", "self may be"),
    ("deferred_checked", "FO_SCRIPT_API void Job(ptr<Critter> self) { Post([self]() FO_DEFERRED { if (self->IsDestroying()) { return; } self->Mount(); }); }", ""),
    # A new holder must live on too, and the entity itself may already be ending
    ("new_holder", "FO_SCRIPT_API void Job(ptr<Item> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) { self->SetParent(other.get()); }", ("other may be", "self may be")),
    ("new_holder_checked", "FO_SCRIPT_API void Job(ptr<Item> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) { if (self->IsDestroying() || other->IsDestroying()) { return; } self->SetParent(other.get()); }", ""),
    ("new_holder_of_ending", "FO_SCRIPT_API void Job(ptr<Item> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) { if (other->IsDestroying()) { return; } self->SetParent(other.get()); }", "self may be in the middle of its destruction (the caller) and is used by ServerEntity::SetParent"),
    ("new_holder_by_helper", "static void Hang(ptr<Item> item, ptr<Critter> cr) { item->SetParent(cr.get()); }\nFO_SCRIPT_API void Job(ptr<Item> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) { if (other->IsDestroying()) { return; } Hang(self, other); }", "self may be in the middle of its destruction (the caller) and is used by Hang"),
    ("new_holder_in_own_destruction", f"FO_SCRIPT_API void Job(ptr<Item> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) {{ if (self->IsDestroying() || other->IsDestroying()) {{ return; }} self->MarkAsDestroying(); self->SetParent(other.get()); self->MarkAsDestroyed(); }}", "self may be in the middle of its destruction (its own destruction"),
    ("no_holder", "FO_SCRIPT_API void Job(ptr<Item> self) { self->SetParent(nptr<ServerEntity> {}); }", ""),
    # The same for neighbours and links, of which each one names the other
    ("new_neighbour", "FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) { self->_friends.emplace_back(other); }", ("other may be", "self may be")),
    ("new_neighbour_checked", "FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) { if (self->IsDestroying() || other->IsDestroying()) { return; } self->_friends.emplace_back(other); }", ""),
    ("new_neighbour_of_ending", f"FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) {{ {ASKED} self->_friends.emplace_back(other); }}", "other may be in the middle of its destruction (the caller) and is used by Critter::_friends"),
    ("new_neighbour_by_reference", f"FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) {{ {ASKED} auto& friends {{self->_friends}}; vec_add_unique_value(friends, other); }}", "other may be in the middle of its destruction"),
    ("new_neighbour_in_place", f"FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) {{ {ASKED} self->_friends[0] = other; }}", "other may be in the middle of its destruction"),
    ("new_neighbour_by_element", f"FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) {{ {ASKED} for (auto& each : self->_friends) {{ each = other; }} }}", "other may be in the middle of its destruction"),
    ("copy_of_neighbours", f"FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) {{ vector<ptr<Critter>> copy {{copy_hold_ref(self->_friends)}}; copy.emplace_back(other); }}", ""),
    ("variable_of_a_neighbour", f"FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) {{ ptr<Critter> next {{self->_friends[0]}}; next = other; next->Move(); }}", ""),
    ("neighbour_lost", "FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) { vec_remove_unique_value(self->_friends, other); }", ""),
    ("new_link", "FO_SCRIPT_API void Job(ptr<Twin> self, FO_LTA_REQUIRES_COVER ptr<Twin> other) { self->_twin.store(other.get()); }", ("other may be", "self may be")),
    ("new_link_checked", "FO_SCRIPT_API void Job(ptr<Twin> self, FO_LTA_REQUIRES_COVER ptr<Twin> other) { if (self->IsDestroying() || other->IsDestroying()) { return; } self->_twin.store(other.get()); }", ""),
    ("link_lost", "FO_SCRIPT_API void Job(ptr<Twin> self) { self->_twin.store(nullptr); }", ""),
    # Lists
    ("list", "FO_SCRIPT_API void Job(ptr<Map> self, vector<ptr<Critter>> all) { for (ptr<Critter> cr : all) { cr->Mount(); } }", "cr may be"),
    ("list_checked", "FO_SCRIPT_API void Job(ptr<Map> self, vector<ptr<Critter>> all) { for (ptr<Critter> cr : all) { if (cr->IsDestroying()) { continue; } cr->Mount(); } }", ""),
    # An entity stays covered and is not destroyed during its whole destruction, so these answers are not enough
    ("access_checked", "FO_SCRIPT_API void Job(ptr<Map> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) { ValidateEntityAccess(other.get()); other->Mount(); }", "other may be"),
    ("list_access_checked", "FO_SCRIPT_API void Job(ptr<Map> self, FO_LTA_REQUIRES_COVER vector<ptr<Critter>> all) { for (ptr<Critter> cr : all) { ValidateEntityAccess(cr.get()); } for (ptr<Critter> cr : all) { cr->Mount(); } }", "cr may be"),
    ("holder_compared", "FO_SCRIPT_API void Job(ptr<ServerEntity> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) { if (other->GetParent() == self.get()) { other->Mount(); } }", "other may be"),
    ("list_next_element", "FO_SCRIPT_API void Job(ptr<Map> self, vector<ptr<Critter>> all) { for (ptr<Critter> cr : all) { cr->Mount(); if (cr->IsDestroying()) { return; } } }", "cr may be"),
    # Nobody begins a destruction that may have begun already
    ("begun_unasked", "FO_SCRIPT_API void Job(ptr<Critter> self) { self->MarkAsDestroying(); self->MarkAsDestroyed(); }", "self may be in the middle of its destruction (the caller) and is used by Entity::MarkAsDestroying"),
    ("begun_after_scripts", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} Scripts(); self->MarkAsDestroying(); self->MarkAsDestroyed(); }}", "Scripts at line"),
    ("begun_maybe_twice", "FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) { if (self->IsDestroying() || other->IsDestroying()) { return; } other->MarkAsDestroying(); self->MarkAsDestroying(); self->MarkAsDestroyed(); other->MarkAsDestroyed(); }", "self may be in the middle of its destruction (the destruction of other"),
    ("begun_new", "void Job() { ptr<Critter> cr {make_refcounted<Critter>()}; cr->MarkAsDestroying(); cr->MarkAsDestroyed(); }", ""),
    # And nobody ends one that somebody else has begun
    ("ended_unasked", "FO_SCRIPT_API void Job(ptr<Critter> self) { self->MarkAsDestroyed(); }", "self may be in the middle of its destruction (the caller) and is used by Entity::MarkAsDestroyed"),
    ("ended_asked", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} self->MarkAsDestroyed(); }}", ""),
    ("ended_after_other_question", "FO_SCRIPT_API void Job(ptr<Critter> self) { if (self->IsDestroyed()) { return; } self->MarkAsDestroyed(); }", "self may be in the middle of its destruction (the caller) and is used by Entity::MarkAsDestroyed"),
    ("ended_after_scripts", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} Scripts(); self->MarkAsDestroyed(); }}", "Scripts at line"),
    ("ended_new", "void Job() { ptr<Critter> cr {make_refcounted<Critter>()}; cr->MarkAsDestroyed(); }", ""),
    ("ended_by_helper_unasked", "static void End(ptr<Critter> cr) { cr->MarkAsDestroyed(); }\nFO_SCRIPT_API void Job(ptr<Critter> self) { End(self); }", "self may be in the middle of its destruction (the caller) and is used by End"),
    ("ended_by_helper_asked", f"static void End(ptr<Critter> cr) {{ cr->MarkAsDestroyed(); }}\nFO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} End(self); }}", ""),
    ("ended_in_list", f"FO_SCRIPT_API void Job({LISTED}) {{ {END_ALL} }}", "cr may be in the middle of its destruction (the caller) and is used by Entity::MarkAsDestroyed"),
    ("ended_in_list_asked", f"FO_SCRIPT_API void Job({LISTED}) {{ for (ptr<Critter> cr : all) {{ if (cr->IsDestroying()) {{ continue; }} cr->MarkAsDestroyed(); }} }}", ""),
    ("begun_sometimes", "FO_SCRIPT_API void Job(ptr<Critter> self) { if (!self->IsDestroying()) { self->MarkAsDestroying(); } Scripts(); self->MarkAsDestroyed(); }", "ends self, although it has begun that only on some ways"),
    ("begun_and_ended_sometimes", "FO_SCRIPT_API void Job(ptr<Critter> self) { if (!self->IsDestroying()) { self->MarkAsDestroying(); Scripts(); self->MarkAsDestroyed(); } }", ""),
    ("begun_by_helper", "static void End(ptr<Critter> cr) { cr->MarkAsDestroying(); cr->MarkAsDestroyed(); }\nFO_SCRIPT_API void Job(ptr<Critter> self) { End(self); }", "Job_begun_by_helper: self may be in the middle of its destruction (the caller) and is used by End"),
    ("begun_by_helper_checked", f"static void End(ptr<Critter> cr) {{ cr->MarkAsDestroying(); cr->MarkAsDestroyed(); }}\nFO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} End(self); }}", ""),
    ("unloaded_unasked", "FO_SCRIPT_API void Job(ptr<Critter> self) { self->MarkAsUnloading(); self->MarkAsDestroyed(); }", "is used by Entity::MarkAsUnloading"),
    ("unloaded_then_destroyed", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} self->MarkAsUnloading(); self->MarkAsDestroying(); self->MarkAsDestroyed(); }}", ""),
    # Whoever begins a destruction ends it on every normal way out
    ("ended", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} self->MarkAsDestroying(); Scripts(); self->MarkAsDestroyed(); }}", ""),
    ("never_ended", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} self->MarkAsDestroying(); }}", "begins the destruction of self, but may return without ending it"),
    ("never_unloaded", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} self->MarkAsUnloading(); }}", "begins the destruction of self"),
    ("early_return", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ASKED} self->MarkAsDestroying(); if (flag) {{ return; }} self->MarkAsDestroyed(); }}", "begins the destruction of self"),
    ("thrown", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ASKED} self->MarkAsDestroying(); if (flag) {{ throw 1; }} self->MarkAsDestroyed(); }}", "throws while self is being destroyed"),
    ("thrown_before", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ASKED} if (flag) {{ throw 1; }} self->MarkAsDestroying(); self->MarkAsDestroyed(); }}", ""),
    ("thrown_and_caught", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ASKED} self->MarkAsDestroying(); try {{ if (flag) {{ throw 1; }} }} catch (...) {{ }} self->MarkAsDestroyed(); }}", ""),
    ("thrown_among_list", f"FO_SCRIPT_API void Job({LISTED}, bool flag) {{ {BEGIN_ALL} if (flag) {{ throw 1; }} {END_ALL} }}", "throws while an element of all is being destroyed"),
    ("thrown_between_elements", f"FO_SCRIPT_API void Job({LISTED}) {{ for (ptr<Critter> cr : all) {{ if (cr->IsDestroying()) {{ throw 1; }} cr->MarkAsDestroying(); cr->MarkAsDestroyed(); }} }}", ""),
    ("thrown_when_ended_meanwhile", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} self->MarkAsDestroying(); Scripts(); if (self->IsDestroyed()) {{ throw 1; }} self->MarkAsDestroyed(); }}", ""),
    ("thrown_onward", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} self->MarkAsDestroying(); try {{ Scripts(); }} catch (...) {{ throw; }} self->MarkAsDestroyed(); }}", "throws while self is being destroyed"),
    ("thrown_onward_and_caught", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} self->MarkAsDestroying(); try {{ try {{ Scripts(); }} catch (...) {{ throw; }} }} catch (...) {{ }} self->MarkAsDestroyed(); }}", ""),
    ("thrown_onward_when_ended", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} self->MarkAsDestroying(); try {{ Scripts(); }} catch (...) {{ self->MarkAsDestroyed(); throw; }} self->MarkAsDestroyed(); }}", ""),
    ("thrown_by_finisher", f"static void Finish(FO_LTA_OWNS_DESTRUCTION ptr<Critter> cr, bool flag) {{ if (flag) {{ throw 1; }} cr->MarkAsDestroyed(); }}\nFO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ASKED} self->MarkAsDestroying(); Finish(self, flag); }}", "Finish throws while cr is being destroyed"),
    ("thrown_by_finisher_at_last", f"static void Finish(FO_LTA_OWNS_DESTRUCTION ptr<Critter> cr, bool flag) {{ cr->MarkAsDestroyed(); if (flag) {{ throw 1; }} }}\nFO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ASKED} self->MarkAsDestroying(); Finish(self, flag); }}", ""),
    ("thrown_by_callback_and_swallowed", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ASKED} self->MarkAsDestroying(); safe_call([&]() {{ if (flag) {{ throw 1; }} }}); self->MarkAsDestroyed(); }}", ""),
    # A handler takes only what it names, and what it does itself counts as well
    ("thrown_for_other_handler", f"struct Fault1 {{ }};\nstruct Flaw1 : public Fault1 {{ }};\nFO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ASKED} self->MarkAsDestroying(); try {{ if (flag) {{ throw Fault1 {{}}; }} }} catch (const Flaw1&) {{ }} self->MarkAsDestroyed(); }}", "throws while self is being destroyed"),
    ("thrown_for_handler_of_base", f"struct Fault2 {{ }};\nstruct Flaw2 : public Fault2 {{ }};\nFO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ASKED} self->MarkAsDestroying(); try {{ if (flag) {{ throw Flaw2 {{}}; }} }} catch (const Fault2&) {{ }} self->MarkAsDestroyed(); }}", ""),
    # A callback that is not kept for later throws like the function itself
    ("thrown_by_lambda", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ASKED} self->MarkAsDestroying(); auto check {{[&]() {{ if (flag) {{ throw 1; }} }}}}; check(); self->MarkAsDestroyed(); }}", "throws while self is being destroyed"),
    ("thrown_by_callback", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ASKED} self->MarkAsDestroying(); invoke([&]() {{ if (flag) {{ throw 1; }} }}); self->MarkAsDestroyed(); }}", "throws while self is being destroyed"),
    ("thrown_by_callback_of_algorithm", f"FO_SCRIPT_API void Job(ptr<Critter> self, vector<int>& steps) {{ {ASKED} self->MarkAsDestroying(); any_of(steps, [](int step) {{ if (step) {{ throw 1; }} return false; }}); self->MarkAsDestroyed(); }}", "throws while self is being destroyed"),
    ("thrown_by_function_without_return", f"static void Fail1(bool flag) {{ while (true) {{ if (flag) {{ throw 1; }} }} }}\nFO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ASKED} self->MarkAsDestroying(); if (flag) {{ Fail1(flag); }} self->MarkAsDestroyed(); }}", "throws while self is being destroyed"),
    ("thrown_in_guard_and_caught", f"static void Check1(bool flag) {{ if (flag) {{ throw 1; }} }}\nFO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ASKED} scope_exit last {{[&]() noexcept {{ try {{ self->MarkAsDestroying(); Check1(flag); self->MarkAsDestroyed(); }} catch (...) {{ }} }}}}; }}", "begins the destruction of self"),
    ("ended_by_guard_when_thrown", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ASKED} self->MarkAsDestroying(); scope_exit last {{[&]() noexcept {{ self->MarkAsDestroyed(); }}}}; if (flag) {{ throw 1; }} }}", ""),
    ("other_name_may_be_null", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ nptr<Critter> maybe {{flag ? self.get() : nullptr}}; {ASKED} self->MarkAsDestroying(); if (!maybe) {{ return; }} self->MarkAsDestroyed(); }}", "begins the destruction of self"),
    ("thrown_by_deferred", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ Post([self, flag]() FO_DEFERRED {{ {ASKED} self->MarkAsDestroying(); if (flag) {{ throw 1; }} self->MarkAsDestroyed(); }}); }}", "throws while self is being destroyed"),
    ("caught", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} try {{ self->MarkAsDestroying(); Scripts(); self->MarkAsDestroyed(); }} catch (...) {{ }} }}", "begins the destruction of self"),
    ("ended_meanwhile", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} self->MarkAsDestroying(); Scripts(); if (self->IsDestroyed()) {{ return; }} self->MarkAsDestroyed(); }}", ""),
    ("ended_if_there", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ nptr<Item> item {{self->GetItem()}}; if (item) {{ if (item->IsDestroying()) {{ return; }} item->MarkAsDestroying(); }} Scripts(); if (item) {{ item->MarkAsDestroyed(); }} }}", ""),
    ("not_ended_if_there", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ nptr<Item> item {{self->GetItem()}}; if (item) {{ if (item->IsDestroying()) {{ return; }} item->MarkAsDestroying(); }} Scripts(); if (item && flag) {{ item->MarkAsDestroyed(); }} }}", "begins the destruction of item"),
    ("guard_ends", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ASKED} self->MarkAsDestroying(); scope_exit finish {{[self]() noexcept {{ self->MarkAsDestroyed(); }}}}; if (flag) {{ return; }} self->Move(); }}", ""),
    ("failure_guard_ends", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} self->MarkAsDestroying(); scope_fail finish {{[self]() noexcept {{ self->MarkAsDestroyed(); }}}}; self->Move(); }}", "begins the destruction of self"),
    ("other_name_ends", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} ptr<Critter> cr {{self}}; cr->MarkAsDestroying(); self->MarkAsDestroyed(); }}", ""),
    ("reused_name_ends", f"FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) {{ {ASKED} ptr<Critter> cr {{self}}; cr->MarkAsDestroying(); cr = other; cr->MarkAsDestroyed(); }}", ("begins the destruction of cr", "cr may be in the middle of its destruction (the caller) and is used by Entity::MarkAsDestroyed")),
    ("without_name", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} self->GetItem()->MarkAsDestroying(); }}", "keep it in a variable"),
    ("helper_begins", f"static void Begin(ptr<Critter> cr) {{ cr->MarkAsDestroying(); }}\nFO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} Begin(self); self->MarkAsDestroyed(); }}", "Begin begins the destruction of cr"),
    ("method_begins", f"class Moth : public Critter {{ public: void Fade() {{ MarkAsDestroying(); }} }};\nFO_SCRIPT_API void Job(ptr<Moth> self) {{ {ASKED} self->Fade(); }}", "Moth::Fade begins the destruction of this"),
    ("lambda_begins", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} auto begin {{[](ptr<Critter> cr) {{ cr->MarkAsDestroying(); }}}}; begin(self); }}", "begins the destruction of self"),
    ("lambda_begins_ended", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} auto begin {{[](ptr<Critter> cr) {{ cr->MarkAsDestroying(); }}}}; begin(self); self->MarkAsDestroyed(); }}", ""),
    ("deferred_begins", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ Post([self]() FO_DEFERRED {{ {ASKED} self->MarkAsDestroying(); }}); }}", "begins the destruction of self"),
    ("deferred_ends", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ Post([self]() FO_DEFERRED {{ {ASKED} self->MarkAsDestroying(); self->MarkAsDestroyed(); }}); }}", ""),
    # From then on every value that may be the same entity is in the middle of its destruction
    ("known_before", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} ptr<Critter> again {{self}}; self->MarkAsDestroying(); again->Mount(); self->MarkAsDestroyed(); }}", "again may be in the middle of its destruction (its own destruction"),
    ("maybe_the_same", "FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) { if (self->IsDestroying() || other->IsDestroying()) { return; } other->MarkAsDestroying(); self->Mount(); other->MarkAsDestroyed(); }", "self may be in the middle of its destruction (the destruction of other"),
    ("of_another_class", "FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Item> other) { if (self->IsDestroying() || other->IsDestroying()) { return; } other->MarkAsDestroying(); self->Mount(); other->MarkAsDestroyed(); }", ""),
    ("found_after", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} self->MarkAsDestroying(); nptr<Critter> again {{self->_friends[0]}}; again->Mount(); self->MarkAsDestroyed(); }}", "again may be"),
    ("found_after_and_asked", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} self->MarkAsDestroying(); nptr<Critter> again {{self->_friends[0]}}; if (!again->IsDestroying()) {{ again->Mount(); }} self->MarkAsDestroyed(); }}", ""),
    ("returned_after", f"static ptr<Critter> Same(ptr<Critter> cr) {{ return cr; }}\nFO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} self->MarkAsDestroying(); ptr<Critter> again {{Same(self)}}; again->Mount(); self->MarkAsDestroyed(); }}", "again may be"),
    ("listed_before", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} vector<ptr<Critter>> list {{}}; list.emplace_back(self); self->MarkAsDestroying(); for (ptr<Critter> cr : list) {{ cr->Mount(); }} self->MarkAsDestroyed(); }}", "cr may be"),
    ("listed_after", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} vector<ptr<Critter>> list {{}}; self->MarkAsDestroying(); list.emplace_back(self); for (ptr<Critter> cr : list) {{ cr->Mount(); }} self->MarkAsDestroyed(); }}", "cr may be"),
    ("new_and_destroyed", "void Job() { ptr<Critter> cr {make_refcounted<Critter>()}; cr->MarkAsDestroying(); cr->Mount(); cr->MarkAsDestroyed(); }", "its own destruction"),
    # The entities of a list are begun and ended in one loop, or in several that go through the same list
    ("list_in_turn", f"FO_SCRIPT_API void Job({LISTED}) {{ for (ptr<Critter> cr : all) {{ if (cr->IsDestroying()) {{ continue; }} cr->MarkAsDestroying(); cr->MarkAsDestroyed(); }} }}", ""),
    ("list_unasked", f"FO_SCRIPT_API void Job({LISTED}) {{ for (ptr<Critter> cr : all) {{ cr->MarkAsDestroying(); cr->MarkAsDestroyed(); }} }}", "cr may be in the middle of its destruction (the caller) and is used by Entity::MarkAsDestroying"),
    ("list_in_two_loops", f"FO_SCRIPT_API void Job({LISTED}) {{ {BEGIN_ALL} Scripts(); {END_ALL} }}", ""),
    ("list_begun_sometimes", f"FO_SCRIPT_API void Job({LISTED}) {{ for (ptr<Critter> cr : all) {{ if (cr->IsDestroying()) {{ continue; }} cr->MarkAsDestroying(); }} {END_ALL} }}", "ends cr, although it has begun that only on some ways"),
    ("list_emptied", f"FO_SCRIPT_API void Job({LISTED}) {{ {BEGIN_ALL} all.clear(); {END_ALL} }}", ("begins the destruction of an element of all", "cr may be")),
    ("list_emptied_by_helper", f"static void Drop(vector<ptr<Critter>>& list) {{ list.clear(); }}\nFO_SCRIPT_API void Job({LISTED}) {{ {BEGIN_ALL} Drop(all); {END_ALL} }}", ("begins the destruction of an element of all", "cr may be")),
    ("list_read", f"static bool Any(const vector<ptr<Critter>>& list) {{ return !list.empty(); }}\nFO_SCRIPT_API bool Job({LISTED}) {{ {BEGIN_ALL} bool any {{Any(all)}}; {END_ALL} return any; }}", ""),
    ("list_never_ended", f"FO_SCRIPT_API void Job({LISTED}) {{ {BEGIN_ALL} }}", "begins the destruction of an element of all"),
    ("list_return", f"FO_SCRIPT_API void Job({LISTED}, bool flag) {{ for (ptr<Critter> cr : all) {{ if (flag || cr->IsDestroying()) {{ return; }} cr->MarkAsDestroying(); }} {END_ALL} }}", "begins the destruction of cr"),
    ("list_break", f"FO_SCRIPT_API void Job({LISTED}, bool flag) {{ {BEGIN_ALL} for (ptr<Critter> cr : all) {{ if (flag) {{ break; }} cr->MarkAsDestroyed(); }} }}", "an element of all"),
    ("list_continue", f"FO_SCRIPT_API void Job({LISTED}, bool flag) {{ {BEGIN_ALL} for (ptr<Critter> cr : all) {{ if (flag) {{ continue; }} cr->MarkAsDestroyed(); }} }}", "an element of all"),
    ("list_other", f"FO_SCRIPT_API void Job({LISTED}, FO_LTA_REQUIRES_COVER vector<ptr<Critter>> other) {{ {BEGIN_ALL} for (ptr<Critter> cr : other) {{ cr->MarkAsDestroyed(); }} }}", ("begins the destruction of an element of all", "cr may be")),
    ("list_used", f"FO_SCRIPT_API void Job({LISTED}) {{ {BEGIN_ALL} for (ptr<Critter> cr : all) {{ cr->Mount(); cr->MarkAsDestroyed(); }} }}", "cr may be in the middle of its destruction (its own destruction"),
    ("list_copied", f"FO_SCRIPT_API void Job({LISTED}) {{ {BEGIN_ALL} vector<ptr<Critter>> copy {{all}}; for (ptr<Critter> cr : copy) {{ cr->Mount(); }} {END_ALL} }}", "cr may be in the middle of its destruction (its own destruction"),
    # What an entity holds may be asked in one loop, begun in the next and ended in a third
    ("contents", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} {ASK_ITEMS} self->MarkAsDestroying(); {BEGIN_ITEMS} Scripts(); {END_ITEMS} self->MarkAsDestroyed(); }}", ""),
    ("contents_never_ended", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} {ASK_ITEMS} self->MarkAsDestroying(); {BEGIN_ITEMS} self->MarkAsDestroyed(); }}", "begins the destruction of an element of the result of Critter::GetItems"),
    ("contents_of_living", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASK_ITEMS} {BEGIN_ITEMS} {END_ITEMS} }}", ("begins the destruction of an element of the result of Critter::GetItems", "item may be")),
    ("contents_unasked", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {DESTROY_WITH_ITEMS} }}", "item may be in the middle of its destruction (the result of Critter::GetItems"),
    ("contents_asked_sometimes", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ for (ptr<Item> item : self->GetItems()) {{ if (flag) {{ continue; }} if (item->IsDestroying()) {{ throw 1; }} }} {DESTROY_WITH_ITEMS} }}", "item may be"),
    ("contents_asked_until_break", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ for (ptr<Item> item : self->GetItems()) {{ if (item->IsDestroying()) {{ throw 1; }} if (flag) {{ break; }} }} {DESTROY_WITH_ITEMS} }}", "item may be"),
    ("contents_asked_before_scripts", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASK_ITEMS} Scripts(); {DESTROY_WITH_ITEMS} }}", "item may be"),
    ("contents_asked_before_loud_getter", f"class Cricket : public Critter {{ public: FO_LTA_PROVIDES_COVER vector<ptr<Item>> GetLoud() const {{ Scripts(); return _items; }} }};\nFO_SCRIPT_API void Job(ptr<Cricket> self) {{ {ASK_ITEMS} self->GetLoud(); {DESTROY_WITH_ITEMS} }}", "item may be"),
    ("contents_asked_between_scripts", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ for (ptr<Item> item : self->GetItems()) {{ Scripts(); if (item->IsDestroying()) {{ throw 1; }} }} {DESTROY_WITH_ITEMS} }}", "item may be"),
    ("contents_asked_between_waits", f"FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) {{ for (ptr<Item> item : self->GetItems()) {{ {{ ScopedSyncContext locks {{}}; locks.Sync(other.get()); }} if (item->IsDestroying()) {{ throw 1; }} }} {DESTROY_WITH_ITEMS} }}", "item may be"),
    ("contents_asked_and_added", f"FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Item> other) {{ if (other->IsDestroying()) {{ return; }} {ASKED} {ASK_ITEMS} self->AddItem(other); {DESTROY_WITH_ITEMS} }}", "item may be"),
    ("contents_asked_and_added_with_cover", f"class Ant : public Critter {{ public: FO_LTA_PROVIDES_COVER ptr<Item> Take(FO_LTA_PROVIDES_COVER ptr<Item> item) {{ AddItem(item); return item; }} }};\nFO_SCRIPT_API void Job(ptr<Ant> self, FO_LTA_REQUIRES_COVER ptr<Item> other) {{ if (other->IsDestroying()) {{ return; }} {ASKED} {ASK_ITEMS} self->Take(other); {DESTROY_WITH_ITEMS} }}", "item may be"),
    ("contents_copied", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} {ASK_ITEMS} self->MarkAsDestroying(); vector<ptr<Item>> items {{copy_hold_ref(self->GetItems())}}; for (ptr<Item> item : items) {{ item->MarkAsDestroying(); }} Scripts(); for (ptr<Item> item : items) {{ item->MarkAsDestroyed(); }} self->MarkAsDestroyed(); }}", ""),
    ("contents_of_another_asked", f"FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) {{ for (ptr<Item> item : other->GetItems()) {{ if (item->IsDestroying()) {{ throw 1; }} }} {DESTROY_WITH_ITEMS} }}", "item may be"),
    ("contents_of_two_elements", f"FO_SCRIPT_API void Job({LISTED}) {{ {BEGIN_ALL} for (ptr<Item> item : all[0]->GetItems()) {{ if (item->IsDestroying()) {{ report_and_exit(\"\"); }} item->MarkAsDestroying(); }} for (ptr<Item> item : all[1]->GetItems()) {{ item->MarkAsDestroyed(); }} {END_ALL} }}", ("begins the destruction of an element of the result of Critter::GetItems", "item may be")),
    ("contents_of_new_holder", f"FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) {{ {ASK_ITEMS} self = other; {DESTROY_WITH_ITEMS} }}", "item may be"),
    ("contents_used_when_begun", f"FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Twin> other) {{ if (other->IsDestroying()) {{ return; }} {ASKED} {ASK_ITEMS} self->MarkAsDestroying(); {BEGIN_ITEMS} for (ptr<Item> item : self->GetItems()) {{ other->SetParent(item.get()); }} {END_ITEMS} self->MarkAsDestroyed(); }}", "item may be"),
    # The mark of a method counts for all that override it, with or without a body, and for no call that hides the entity
    ("override", "class Worm : public Critter { public: FO_LTA_BEFORE_DESTRUCTION virtual void Feed() { } };\nclass Leech : public Worm { public: void Feed() override { _steps += 2; } };\nFO_SCRIPT_API void Job(ptr<Leech> self) { self->Feed(); }", "is used by Leech::Feed"),
    ("override_checked", f"class Slug : public Critter {{ public: FO_LTA_BEFORE_DESTRUCTION virtual void Feed() {{ }} }};\nclass Snail : public Slug {{ public: void Feed() override {{ _steps += 2; }} }};\nFO_SCRIPT_API void Job(ptr<Snail> self) {{ {ASKED} self->Feed(); }}", ""),
    ("override_trusts_mark", "class Crab : public Critter { public: FO_LTA_BEFORE_DESTRUCTION virtual void Feed() { } };\nclass Shrimp : public Crab { public: void Feed() override { Mount(); } };\nFO_SCRIPT_API void Job(ptr<Crab> self) { if (self->IsDestroying()) { return; } self->Feed(); }", ""),
    ("override_marked", "class Wasp : public Critter { public: virtual void Feed() { } };\nclass Hornet : public Wasp { public: FO_LTA_BEFORE_DESTRUCTION void Feed() override { _steps += 2; } };\nFO_SCRIPT_API void Job(ptr<Wasp> self) { self->Feed(); }", "is used by Wasp::Feed"),
    ("no_body", "class Toad : public Critter { public: FO_LTA_BEFORE_DESTRUCTION virtual void Feed() = 0; };\nFO_SCRIPT_API void Job(ptr<Toad> self) { self->Feed(); }", "is used by Toad::Feed"),
    ("method_value", "using Method = void (Critter::*)();\nMethod Job() { return &Critter::Mount; }", "uses Critter::Mount as a value"),
    ("other_method_value", "using Method = void (Critter::*)();\nMethod Job() { return &Critter::Move; }", ""),
    ("method_value_no_body", "class Newt : public Critter { public: FO_LTA_BEFORE_DESTRUCTION virtual void Feed() = 0; };\nusing Method = void (Newt::*)();\nMethod Job() { return &Newt::Feed; }", "uses Newt::Feed as a value"),
    # A parameter with the mark asks the same of its argument
    ("argument", KEEPER.format("Crow") + "FO_SCRIPT_API void Job(ptr<Crow> self, FO_LTA_REQUIRES_COVER ptr<Item> other) { self->Keep(other); }", "other may be in the middle of its destruction (the caller) and is used by Crow::Keep"),
    ("argument_checked", KEEPER.format("Rook") + "FO_SCRIPT_API void Job(ptr<Rook> self, FO_LTA_REQUIRES_COVER ptr<Item> other) { if (other->IsDestroying()) { return; } self->Keep(other); }", ""),
    ("argument_after_scripts", KEEPER.format("Magpie") + "FO_SCRIPT_API void Job(ptr<Magpie> self, FO_LTA_REQUIRES_COVER ptr<Item> other) { if (other->IsDestroying()) { return; } Scripts(); if (other->IsDestroyed()) { return; } self->Keep(other); }", "Scripts at line"),
    ("argument_new", KEEPER.format("Jay") + "FO_SCRIPT_API void Job(ptr<Jay> self) { self->Keep(make_refcounted<Item>()); }", ""),
    ("argument_of_override", "class Finch : public Critter { public: virtual void Keep(FO_LTA_BEFORE_DESTRUCTION ptr<Item> item) = 0; };\nclass Siskin : public Finch { public: void Keep(ptr<Item> item) override { _steps += item->GetId(); } };\nFO_SCRIPT_API void Job(ptr<Siskin> self, FO_LTA_REQUIRES_COVER ptr<Item> other) { self->Keep(other); }", "is used by Siskin::Keep"),
    ("argument_of_template", "template<typename T> void Weigh(FO_LTA_BEFORE_DESTRUCTION ptr<T> item) { item->GetId(); }\nFO_SCRIPT_API void Job(ptr<Item> self) { Weigh<Item>(self); }", "is used by Weigh"),
    ("argument_value", KEEPER.format("Raven") + "using Method = void (Raven::*)(ptr<Item>);\nMethod Job() { return &Raven::Keep; }", "uses Raven::Keep as a value"),
    # A function that finishes a destruction gets only what its caller has begun to destroy
    ("finished", f"{FINISH}FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} self->MarkAsDestroying(); Finish(self); }}", ""),
    ("finished_unbegun", f"{FINISH}FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} Finish(self); }}", "gives self to Finish, which goes on with a destruction"),
    ("finished_maybe_begun", f"{FINISH}FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ASKED} if (flag) {{ self->MarkAsDestroying(); }} Finish(self); }}", "gives self to Finish"),
    ("finished_other", f"{FINISH}FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) {{ {ASKED} self->MarkAsDestroying(); Finish(other); self->MarkAsDestroyed(); }}", "gives other to Finish"),
    ("finished_list", f"{FINISH}FO_SCRIPT_API void Job({LISTED}) {{ {BEGIN_ALL} for (ptr<Critter> cr : all) {{ Finish(cr); }} }}", ""),
    ("finished_longer_list", f"{FINISH}FO_SCRIPT_API void Job({LISTED}, FO_LTA_REQUIRES_COVER ptr<Critter> other) {{ {BEGIN_ALL} all.emplace_back(other); for (ptr<Critter> cr : all) {{ Finish(cr); }} }}", "gives cr to Finish"),
    ("finished_sometimes", f"static void Finish(FO_LTA_OWNS_DESTRUCTION ptr<Critter> cr, bool flag) {{ if (flag) {{ cr->MarkAsDestroyed(); }} }}\nFO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ASKED} self->MarkAsDestroying(); Finish(self, flag); }}", "Finish ends cr only on some ways out"),
    ("finished_one_of_two", f"static void Finish(FO_LTA_OWNS_DESTRUCTION ptr<Critter> cr, FO_LTA_OWNS_DESTRUCTION ptr<Item> item, bool flag) {{ if (flag) {{ cr->MarkAsDestroyed(); }} item->Use(); }}\nFO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ASKED} ptr<Item> item {{make_refcounted<Item>()}}; self->MarkAsDestroying(); item->MarkAsDestroying(); Finish(self, item, flag); item->MarkAsDestroyed(); }}", "Finish ends cr only on some ways out"),
    ("prepared", f"static void Empty(FO_LTA_OWNS_DESTRUCTION ptr<Critter> cr) {{ Scripts(); cr->Move(); }}\nFO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} self->MarkAsDestroying(); Empty(self); self->MarkAsDestroyed(); }}", ""),
    ("prepared_only", f"static void Empty(FO_LTA_OWNS_DESTRUCTION ptr<Critter> cr) {{ Scripts(); cr->Move(); }}\nFO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} self->MarkAsDestroying(); Empty(self); }}", "begins the destruction of self"),
    ("prepared_with_something", f"static void Empty(FO_LTA_OWNS_DESTRUCTION ptr<Critter> cr) {{ cr->Mount(); }}\nFO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} self->MarkAsDestroying(); Empty(self); self->MarkAsDestroyed(); }}", "Empty: cr may be"),
    ("finished_without_mark", f"static void Finish(ptr<Critter> cr) {{ cr->MarkAsDestroyed(); }}\nFO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} self->MarkAsDestroying(); Finish(self); }}", "lets Finish end self, whose destruction this function has begun"),
    ("finished_without_mark_sometimes_begun", "static void Finish(ptr<Critter> cr) { cr->MarkAsDestroyed(); }\nFO_SCRIPT_API void Job(ptr<Critter> self) { if (!self->IsDestroying()) { self->MarkAsDestroying(); } Finish(self); }", "lets Finish end self, whose destruction this function has begun"),
    ("finished_by_script", "FO_SCRIPT_API void Job(FO_LTA_OWNS_DESTRUCTION ptr<Critter> self) { self->MarkAsDestroyed(); }", "has a parameter with FO_LTA_OWNS_DESTRUCTION"),
    ("finisher_value", f"{FINISH}using Finisher = void (*)(ptr<Critter>);\nFinisher Job() {{ return &Finish; }}", "Finish has a parameter with FO_LTA_OWNS_DESTRUCTION"),
    ("finisher_virtual", "class Reaper { public: virtual void Finish(FO_LTA_OWNS_DESTRUCTION ptr<Critter> cr) { cr->MarkAsDestroyed(); } };\nclass Idler : public Reaper { public: void Finish(ptr<Critter> cr) override; };", "Reaper::Finish has a parameter with FO_LTA_OWNS_DESTRUCTION"),
    # A class whose objects never end
    ("stone_ended", "void Job(ptr<Stone> stone) { stone->MarkAsDestroyed(); }", "destroys stone with Entity::MarkAsDestroyed, although its class says with FO_LTA_NEVER_DESTROYED"),
    ("stone_begun", "FO_SCRIPT_API void Job(ptr<Critter> self, ptr<Stone> stone) { stone->MarkAsDestroying(); }", "destroys stone with Entity::MarkAsDestroying"),
    ("stone_ended_by_helper", "static void End(ptr<ServerEntity> entity) { if (entity->IsDestroying()) { return; } entity->MarkAsDestroying(); entity->MarkAsDestroyed(); }\nvoid Job(ptr<Stone> stone) { End(stone.get()); }", "destroys stone with End"),
    ("stone_ends_itself", "class Pebble : public Stone { public: void Melt() { MarkAsDestroyed(); } };", "Pebble::Melt destroys this"),
    ("engine_ended", "void Job(ptr<Server> server) { server->MarkAsDestroyed(); }", "destroys server"),
]


@pytest.fixture(scope="module")
def ending_findings(tooling, tmp_path_factory) -> dict[str, list[dict[str, str]]]:  # noqa: F811
    return find_by_case(tmp_path_factory.mktemp("entity-destruction"), CASES, {"EntityDuringDestruction"}, HEADER, RUNNERS + FACTORY)


@pytest.mark.parametrize("name, expected", [(name, expected) for name, _body, expected in CASES], ids=[case[0] for case in CASES])
def test_ending_rule(ending_findings, name: str, expected: str | tuple[str, ...]) -> None:
    messages = [row["message"] for row in ending_findings[name]]
    texts = expected if isinstance(expected, tuple) else (expected,) if expected else ()

    assert len(messages) == len(texts) and all(any(text in message for message in messages) for text in texts), messages


# A program with a class that finds entities by their ids: whoever ends an entity takes it out of there, on every way out
REGISTRY_HEADER = HEADER + r'''
class EntityManager
{
public:
    void UnregisterCritter(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr) { _count -= cr->GetId(); }
    void NoticeCritter(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr) { _count += cr->GetId(); }
    void DestroyCritter(ptr<Critter> cr);
    void DestroySomeEntities(FO_LTA_REQUIRES_COVER vector<ptr<Critter>> all);
    void DestroyAllEntities(FO_LTA_REQUIRES_COVER vector<ptr<Critter>> all);
    int _count {};
};
inline thread_local EntityManager Registry {};
'''
ENDED = f"{ASKED} self->MarkAsDestroying(); self->MarkAsDestroyed();"
LEAVE = "Registry.UnregisterCritter(self);"
STILL_THERE = "but may return while the registry still names it"
END_LIVING = "for (ptr<Critter> cr : all) { if (cr->IsDestroying()) { continue; } cr->MarkAsDestroyed(); }"

# Name of the case, functions of its file, text that the only expected finding must contain (empty for a clean file)
REGISTRY_CASES = [
    ("taken_out", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ENDED} {LEAVE} }}", ""),
    ("forgotten", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ENDED} }}", f"ends self, {STILL_THERE}"),
    ("taken_out_on_one_way", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ENDED} if (flag) {{ return; }} {LEAVE} }}", f"ends self, {STILL_THERE}"),
    ("taken_out_on_both_ways", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ENDED} if (flag) {{ {LEAVE} return; }} {LEAVE} }}", ""),
    ("other_taken_out", f"FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) {{ {ENDED} Registry.UnregisterCritter(other); }}", f"ends self, {STILL_THERE}"),
    ("other_name_taken_out", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} ptr<Critter> cr {{self}}; cr->MarkAsDestroying(); cr->MarkAsDestroyed(); {LEAVE} }}", ""),
    ("later_name_taken_out", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} nptr<Critter> cr {{}}; cr = self; self->MarkAsDestroyed(); Registry.UnregisterCritter(cr.take_not_null()); }}", ""),
    ("reused_name_taken_out", f"FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) {{ {ASKED} ptr<Critter> cr {{self}}; cr->MarkAsDestroyed(); cr = other; Registry.UnregisterCritter(cr); }}", f"ends cr, {STILL_THERE}"),
    ("element_taken_out", f"FO_SCRIPT_API void Job({LISTED}) {{ for (ptr<Critter> cr : all) {{ if (cr->IsDestroying()) {{ continue; }} cr->MarkAsDestroyed(); Registry.UnregisterCritter(cr); }} }}", ""),
    ("element_forgotten", f"FO_SCRIPT_API void Job({LISTED}) {{ {END_LIVING} }}", f"ends an element of all, {STILL_THERE}"),
    ("element_forgotten_by_break", f"FO_SCRIPT_API void Job({LISTED}, bool flag) {{ for (ptr<Critter> cr : all) {{ if (cr->IsDestroying()) {{ continue; }} cr->MarkAsDestroyed(); if (flag) {{ break; }} Registry.UnregisterCritter(cr); }} }}", f"ends an element of all, {STILL_THERE}"),
    # Whoever ends it does that, not the caller, and only the registry itself can forget anybody
    ("helper_forgets", f"static void End(ptr<Critter> cr) {{ cr->MarkAsDestroyed(); }}\nFO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} End(self); }}", f"End ends cr, {STILL_THERE}"),
    ("helper_takes_out", f"static void End(ptr<Critter> cr) {{ cr->MarkAsDestroyed(); Registry.UnregisterCritter(cr); }}\nFO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} End(self); }}", ""),
    ("method_forgets", "class Firefly : public Critter { public: void Fade() { if (IsDestroying()) { return; } MarkAsDestroyed(); } };", f"Firefly::Fade ends this, {STILL_THERE}"),
    ("method_takes_out", "class Beetle : public Critter { public: void Fade() { if (IsDestroying()) { return; } MarkAsDestroyed(); Registry.UnregisterCritter(this); } };", ""),
    ("deferred_forgets", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ Post([self]() FO_DEFERRED {{ {ENDED} }}); }}", f"ends self, {STILL_THERE}"),
    ("other_class_takes_out", f"class Phonebook {{ public: void UnregisterCritter(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr) {{ _count -= cr->GetId(); }} int _count {{}}; }};\nFO_SCRIPT_API void Job(ptr<Critter> self, Phonebook& book) {{ {ENDED} book.UnregisterCritter(self); }}", f"ends self, {STILL_THERE}"),
    ("registry_only_notices", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ENDED} Registry.NoticeCritter(self); }}", f"ends self, {STILL_THERE}"),
    ("registry_takes_out", "void EntityManager::DestroyCritter(ptr<Critter> cr) { if (cr->IsDestroying()) { return; } cr->MarkAsDestroyed(); UnregisterCritter(cr); }", ""),
    ("registry_forgets", f"void EntityManager::DestroySomeEntities(vector<ptr<Critter>> all) {{ {END_LIVING} }}", f"EntityManager::DestroySomeEntities ends an element of all, {STILL_THERE}"),
    ("end_of_world", f"void EntityManager::DestroyAllEntities(vector<ptr<Critter>> all) {{ {END_LIVING} }}", ""),
    ("stone_is_not_there", "void Job(ptr<Stone> stone) { stone->MarkAsDestroyed(); }", "destroys stone with Entity::MarkAsDestroyed"),
    # Nobody registers an entity without an id
    ("asked_for_id", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ENDED} if (self->GetId()) {{ {LEAVE} }} }}", ""),
    ("asked_for_kind", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ENDED} if (self->GetKind()) {{ {LEAVE} }} }}", f"ends self, {STILL_THERE}"),
    ("asked_other_for_id", f"FO_SCRIPT_API void Job(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Critter> other) {{ {ENDED} if (other->GetId()) {{ {LEAVE} }} }}", f"ends self, {STILL_THERE}"),
    ("asked_for_id_and_more", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ENDED} if (self->GetId() && flag) {{ {LEAVE} }} }}", f"ends self, {STILL_THERE}"),
    ("return_without_id", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ENDED} if (!self->GetId()) {{ return; }} {LEAVE} }}", ""),
    ("return_with_id", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ENDED} if (self->GetId()) {{ return; }} {LEAVE} }}", f"ends self, {STILL_THERE}"),
    # A callback that runs exactly once, whatever may stop it halfway, does it as well as the function itself
    ("callback_takes_out", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ENDED} safe_call([&]() {{ {LEAVE} }}); }}", ""),
    ("callback_takes_out_sometimes", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ENDED} safe_call([&]() {{ if (flag) {{ {LEAVE} }} }}); }}", f"ends self, {STILL_THERE}"),
    ("callback_runs_sometimes", f"static void Maybe(FO_LTA_NO_SCRIPTS const function<void()>& body, bool flag) {{ if (flag) {{ body(); }} }}\nFO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ENDED} Maybe([&]() {{ {LEAVE} }}, flag); }}", f"ends self, {STILL_THERE}"),
    ("one_of_two_callbacks_takes_out", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ENDED} visit(flag, [&]() {{ {LEAVE} }}, []() {{ }}); }}", f"ends self, {STILL_THERE}"),
    ("other_of_two_callbacks_takes_out", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ENDED} visit(flag, []() {{ }}, [&]() {{ {LEAVE} }}); }}", f"ends self, {STILL_THERE}"),
    ("callback_fails_before", f"static void Check2(bool flag) {{ if (flag) {{ throw 1; }} }}\nFO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ENDED} safe_call([&]() {{ Check2(flag); {LEAVE} }}); }}", f"ends self, {STILL_THERE}"),
    ("callback_does_all", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} invoke([&]() {{ self->MarkAsDestroyed(); {LEAVE} }}); }}", ""),
    ("two_callbacks_do_all", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} safe_call([&]() {{ self->MarkAsDestroyed(); }}); safe_call([&]() {{ {LEAVE} }}); }}", ""),
    ("callback_runs_first_time_only", f"FO_SCRIPT_API void Job(ptr<Critter> self, once_flag& once) {{ {ENDED} call_once(once, [&]() {{ {LEAVE} }}); }}", f"ends self, {STILL_THERE}"),
    ("callback_may_be_empty", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ENDED} function<void()> leave {{}}; if (flag) {{ leave = [&]() {{ {LEAVE} }}; }} safe_call(leave); }}", f"ends self, {STILL_THERE}"),
    ("callback_of_own_function", "class Valve { public: void invoke(FO_LTA_NO_SCRIPTS const function<void()>& body) { if (_open) { body(); } } bool _open {}; };\n"
     f"FO_SCRIPT_API void Job(ptr<Critter> self, Valve& valve) {{ {ENDED} valve.invoke([&]() {{ {LEAVE} }}); }}", f"ends self, {STILL_THERE}"),
    # Nobody but the caller of a helper knows whether the entity has left, and an exception leaves it there as well
    ("helper_takes_out_sometimes", f"static void Leave1(FO_LTA_ACCEPTS_DESTROYED ptr<Critter> cr, bool flag) {{ if (flag) {{ return; }} Registry.UnregisterCritter(cr); }}\nFO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ENDED} Leave1(self, flag); }}", f"ends self, {STILL_THERE}"),
    ("helper_takes_out_if_there_is_one", f"static void Leave2(FO_LTA_ACCEPTS_DESTROYED nptr<Critter> cr) {{ if (!cr) {{ return; }} Registry.UnregisterCritter(cr.take_not_null()); }}\nFO_SCRIPT_API void Job(ptr<Critter> self) {{ {ENDED} Leave2(self.get()); }}", ""),
    ("thrown_before_taken_out", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ENDED} if (flag) {{ throw 1; }} {LEAVE} }}", "throws after it has ended self, while the registry still names it"),
    ("thrown_when_taken_out", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ENDED} {LEAVE} if (flag) {{ throw 1; }} }}", ""),
    ("program_ends_before", f"FO_SCRIPT_API void Job(ptr<Critter> self, bool flag) {{ {ENDED} if (flag) {{ report_and_exit(\"\"); }} {LEAVE} }}", ""),
    ("deferred_takes_out", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ENDED} Post([self]() FO_DEFERRED {{ {LEAVE} }}); }}", f"ends self, {STILL_THERE}"),
    ("lambda_takes_out", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ENDED} auto leave {{[&]() {{ {LEAVE} }}}}; leave(); }}", ""),
    ("lambda_not_called", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ENDED} auto leave {{[&]() {{ {LEAVE} }}}}; }}", f"ends self, {STILL_THERE}"),
    ("guard_takes_out", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} scope_exit leave {{[self]() noexcept {{ {LEAVE} }}}}; self->MarkAsDestroyed(); }}", ""),
    ("failure_guard_takes_out", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ASKED} scope_fail leave {{[self]() noexcept {{ {LEAVE} }}}}; self->MarkAsDestroyed(); }}", f"ends self, {STILL_THERE}"),
]


@pytest.fixture(scope="module")
def registry_findings(tooling, tmp_path_factory) -> dict[str, list[dict[str, str]]]:  # noqa: F811
    return find_by_case(tmp_path_factory.mktemp("entity-registry"), REGISTRY_CASES, {"EntityDuringDestruction"}, REGISTRY_HEADER, RUNNERS)


@pytest.mark.parametrize("name, expected", [(name, expected) for name, _body, expected in REGISTRY_CASES], ids=[case[0] for case in REGISTRY_CASES])
def test_registry_rule(registry_findings, name: str, expected: str) -> None:
    messages = [row["message"] for row in registry_findings[name]]

    if expected:
        assert len(messages) == 1 and expected in messages[0], messages
    else:
        assert messages == []


# An entity may get another holder until its end only if everybody who destroys one takes it off the holder that it has by then
FOLLOWED = "{ ScopedSyncContext locks {}; locks.SyncHolder(self.get()); self->SetParent(nptr<ServerEntity> {}); }"
TAKE_OFF = "self->SetParent(nptr<ServerEntity> {});"
FOLLOWS = f"{ASKED} self->MarkAsDestroying(); Scripts(); {FOLLOWED} self->MarkAsDestroyed();"
LEAVES = f"{ASKED} self->MarkAsDestroying(); Scripts(); {TAKE_OFF} self->MarkAsDestroyed();"
ALSO_DROP = "}\nFO_SCRIPT_API void Drop(ptr<Twin> self) {"  # Ends the function of the case and begins a second one
ALSO_LEAVE = "}\nFO_SCRIPT_API void Leave(ptr<Critter> self) {"
MOVE = "FO_SCRIPT_API void Move(ptr<Critter> self, FO_LTA_REQUIRES_COVER ptr<Twin> twin) { if (self->IsDestroying()) { return; } twin->SetParent(self.get()); }"
MOVE_CASES = [
    ("followed", f"{ASKED} self->MarkAsDestroying(); Scripts(); {FOLLOWED} self->MarkAsDestroyed();", ""),
    ("not_followed", f"{ASKED} self->MarkAsDestroying(); Scripts(); {TAKE_OFF} self->MarkAsDestroyed();", "twin may be in the middle of its destruction (the caller) and is used by ServerEntity::SetParent"),

    ("followed_sometimes", f"{ASKED} self->MarkAsDestroying(); Scripts(); if (self->GetId() == 1) {FOLLOWED} self->MarkAsDestroyed();", "twin may be in the middle of its destruction (the caller) and is used by ServerEntity::SetParent"),
    ("nobody_in_between", f"{ASKED} self->MarkAsDestroying(); {TAKE_OFF} self->MarkAsDestroyed();", ""),
    # The message names who destroys twins without following them, unless nobody follows them at all; destroying critters does not count
    ("followed_by_neither", f"{LEAVES} {ALSO_DROP} {LEAVES}", "is used by ServerEntity::SetParent; ask IsDestroying() first"),
    ("followed_by_both", f"{FOLLOWS} {ALSO_DROP} {FOLLOWS}", ""),
    ("followed_by_one_of_two", f"{FOLLOWS} {ALSO_DROP} {LEAVES}", "is used by ServerEntity::SetParent (Drop does not follow it to another holder)"),
    ("critters_followed_by_nobody", f"{FOLLOWS} {ALSO_DROP} {LEAVES} {ALSO_LEAVE} {LEAVES}", "is used by ServerEntity::SetParent (Drop does not follow it to another holder)"),
]


@pytest.mark.parametrize("name, body, expected", MOVE_CASES, ids=[case[0] for case in MOVE_CASES])
def test_who_may_move_until_its_end(tooling, tmp_path, name: str, body: str, expected: str) -> None:  # noqa: F811
    source = f'#include "ServerEntity.h"\nFO_SCRIPT_API void Destroy(ptr<Twin> self) {{ {body} }}\n{MOVE}\n'
    write_tree(tmp_path, {"Essentials/Containers.h": CONTAINERS, "Server/ServerEntity.h": with_counted_registry(HEADER), "Server/Moves.cpp": source})
    messages = [row["message"] for row in run_audit(tmp_path)[1] if row["rule"] == "EntityDuringDestruction"]

    assert len(messages) == bool(expected) and all(expected in message for message in messages), messages


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, "-q"]))
