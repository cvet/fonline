"""Tests for the entity-lifetime audit: the lists that entities keep of each other say the truth about their holders."""

from __future__ import annotations

import re
import sys

import pytest

from test_native_source_audit_entity_lifetime import tooling  # noqa: F401
from test_native_source_audit_entity_locks import LOCKS_HEADER, find_by_case


# A mark counts only together with a body that keeps its promise
LINK = "    FO_LTA_HOLDER_COVER atomic<nptr<ServerEntity>> _parent {};\n"
COUNTED_LINK = "    FO_LTA_HOLDER_COVER refcount_nptr<ServerEntity> HoldParent() const { return _parent.try_hold_ref(); }\n    FO_LTA_HOLDER_COVER atomic_refcount_nptr<ServerEntity> _parent {};\n"
HEADER = LOCKS_HEADER.replace(LINK, COUNTED_LINK) + "inline nptr<Map> Critter::GetMap() const { return GetParent().dyn_cast<Map>(); }\n"
LIBRARY = ("template<typename List, typename Value> bool vec_safe_remove_unique_value(List& list, Value value) { return !list.empty(); }\n"
           "template<typename T> struct map_iterator { T* operator->() const; };\n"
           "template<typename Key, typename Value> struct map { map_iterator<pair<Key, Value>> begin() const; pair<map_iterator<pair<Key, Value>>, bool> try_emplace(Key key); "
           "map_iterator<pair<Key, Value>> emplace_hint(map_iterator<pair<Key, Value>> place, Key key, Value value); };\n"
           "template<typename T> struct small_vector { small_vector(); small_vector(const small_vector& other); void resize(int size); T& operator[](int index) const; };\n"
           "struct _Find_if_fn { template<typename Range, typename Test> auto operator()(Range&& range, Test test) const { return range.begin(); } };\n"
           "inline constexpr _Find_if_fn find_if {};\n")
# Lists are compared by the class that has them, so classes and functions of a case get its name
LISTS = "FO_LTA_PROVIDES_COVER vector<ptr<Item>> _items {}; FO_LTA_PROVIDES_COVER unordered_map<int, ptr<Item>> _itemsMap {};"
SLOTS = "FO_LTA_PROVIDES_COVER map<int, ptr<Item>> _slots {};"
FREE_SLOTS = "FO_LTA_PROVIDES_COVER vector<nptr<Item>> _free {};"
PUT = "void Put(ptr<Item> item) { item->SetParent(this); _items.emplace_back(item); _itemsMap.emplace(item->GetId(), item); }"
TAKE = "void Take(ptr<Item> item) { vec_remove_unique_value(_items, item); _itemsMap.erase(item->GetId()); item->SetParent(nptr<ServerEntity> {}); }"
NOBODY = "nptr<ServerEntity> {}"
DECK = ("class Bag : public Map { public: FO_LTA_PROVIDES_COVER vector<ptr<Critter>> _critters {}; void Hold(ptr<Critter> cr) { cr->SetParent(this); _critters.emplace_back(cr); } "
        "void Drop(ptr<Critter> cr) { vec_remove_unique_value(_critters, cr); cr->SetParent(nptr<ServerEntity> {}); } };\n")
LINKED = ("class Ship;\nclass Pilot : public ServerEntity { public: FO_LTA_PROVIDES_COVER atomic<Ship*> _ship {}; };\n"
          "class Ship : public ServerEntity { public: FO_LTA_PROVIDES_COVER atomic<Pilot*> _pilot {}; FO_LTA_PROVIDES_COVER atomic<Pilot*> _guest {}; };\n")
CREW = "ptr<Pilot> pilot, ptr<Ship> ship"
FREE = "if (pilot->_ship.load() || ship->_pilot.load()) { return; }"  # Whoever joins two asks whether both are free
JOIN = "pilot->_ship.store(ship.get()); ship->_pilot.store(pilot.get());"
MEET = "void Meet(ptr<Critter> other) { _friends.emplace_back(other); other->_friends.emplace_back(this); }"
MET_JOB = "void Job(ptr<Bag> bag, ptr<Critter> other) { if (bag->GetParent() && bag->GetParent() == other->GetParent()) { bag->Meet(other); } }"
MET = "{1}\nclass Bag : public Critter {{ public: void Meet(ptr<Critter> other) {{ _friends.emplace_back(other); {0} other->_friends.emplace_back(this); }} }};\n" + MET_JOB.replace("{", "{{").replace("}", "}}")
PART = "while (!cr->_friends.empty()) { ptr<Critter> friend_ {cr->_friends[0]}; vec_remove_unique_value(cr->_friends, friend_); vec_remove_unique_value(friend_->_friends, cr); }"
YARD = "class FO_LTA_FIXED_HOLDER Bag : public ServerEntity { public: FO_LTA_PROVIDES_COVER vector<ptr<Map>> _maps {}; void Hold(ptr<Map> map) { map->SetParent(this); _maps.emplace_back(map); } };\n"
SEER = ("class Bag : public ServerEntity { public: FO_LTA_HOLDER_COVER vector<ptr<Bag>> _seen {}; FO_LTA_HOLDER_COVER vector<ptr<Bag>> _seenBy {}; "
        "void Meet(ptr<Bag> other) { if (GetParent() && GetParent() == other->GetParent()) { _seen.emplace_back(other); other->_seenBy.emplace_back(this); } } };\n")
SAME = "if (item->GetParent() != bag.get()) { return; }"
LEAVE_HEXES = "for (int i = 0; i < 3; i++) { auto hex {bag->GetHex(i)}; vec_remove_unique_value(hex->Items, item); }"
ENTER_HEXES = "for (int i = 0; i < 3; i++) { auto hex {bag->GetHex(i)}; vec_add_unique_value(hex->Items, item); }"
LOSE = f"item->SetParent({NOBODY});"
LOSE_ALL = f"vec_remove_unique_value(bag->_items, item); {LOSE}"
STILL = "item loses its holder, but is still in Hex::Items of it"
BANNED = "{ WorldChangeBan ban {}; Scripts(); }"
ALONE = "if (!bag->_seen.empty() || !bag->_seenBy.empty()) { return; }"
SEEN_AGAIN = "bag loses its holder, but Bag::_seen, Bag::_seenBy may still name others who had the same one"
LEFT_ANOTHER = "of {}, but nothing shows that this is its holder; ask for the holder first"
SHELVES = ("class Bag : public ServerEntity { public: FO_LTA_PROVIDES_COVER vector<vector<ptr<Item>>> _shelves {}; "
           "void Put(ptr<Item> item) { item->SetParent(this); _shelves[0].emplace_back(item); } };\n")
HEXES = ("struct FO_LTA_ENTITY_STORAGE Hex { FO_LTA_PROVIDES_COVER vector<ptr<Item>> Items {}; };\n"
         "class Bag : public ServerEntity { public: FO_LTA_PROVIDES_COVER vector<ptr<Item>> _items {}; ptr<Hex> GetHex(int index) const; "
         "void Put(ptr<Item> item) { item->SetParent(this); _items.emplace_back(item); for (int i = 0; i < 3; i++) { auto hex {GetHex(i)}; vec_add_unique_value(hex->Items, item); } } };\n")
# Items stand around the point that their property tells, and a map takes them out of the places that the property tells by then
YARDS = ("class Room : public Item { public: int GetSpot() const { return _spot; } void SetSpot(int spot) { _spot = spot; } int GetSize() const { return _size; } void SetSize(int size) { _size = size; } int _spot {}; int _size {}; };\n"
         "struct FO_LTA_ENTITY_STORAGE Hex { FO_LTA_PROVIDES_COVER vector<ptr<Room>> Items {}; };\n"
         "class Bag : public ServerEntity { public: ptr<Hex> GetHex(int center, int index) const; "
         "void Enter(ptr<Room> item, int center) { int count {item->GetSize()}; for (int i = 0; i < count; i++) { auto hex {GetHex(center, i)}; vec_add_unique_value(hex->Items, item); } } "
         "void Leave(ptr<Room> item, int center) { int count {item->GetSize()}; for (int i = 0; i < count; i++) { auto hex {GetHex(center, i)}; vec_remove_unique_value(hex->Items, item); } } "
         "void Put(ptr<Room> item, int spot) { item->SetParent(this); Enter(item, spot); item->SetSpot(spot); } };\n")
HEX = "struct FO_LTA_ENTITY_STORAGE Hex { FO_LTA_PROVIDES_COVER vector<ptr<Item>> Items {}; int Count {}; };\n"
CELLS = HEX + "class Bag : public ServerEntity { public: Hex _hex {}; vector<Hex> _hexes {}; };\n"


def bag(*members: str, base: str = "ServerEntity") -> str:
    return f"class Bag : public {base} {{ public: {' '.join(members)} {LISTS} }};\n"


# Name of the case, functions of its file, text that the only expected finding must contain, or one text for each (empty for a clean file)
CASES = [
    # Who gets into a list
    ("both", bag(PUT, TAKE) + "void Job(ptr<Bag> bag, ptr<Item> item) { bag->Put(item); bag->Take(item); }", ""),
    ("no_holder", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { bag->_items.emplace_back(item); }", "item gets into Bag::_items of bag, which is not known to be its holder"),
    ("no_holder_method", bag("void Put(ptr<Item> item) { _items.emplace_back(item); }") + "void Job(ptr<Bag> bag, ptr<Item> item) { bag->Put(item); }", "item gets into Bag::_items of bag"),
    ("no_holder_in_callee_of_callee", bag("void Put(ptr<Item> item) { _items.emplace_back(item); }") + "static void Fill(ptr<Bag> bag, ptr<Item> item) { bag->Put(item); }\nvoid Job(ptr<Bag> bag, ptr<Item> item) { Fill(bag, item); }", "; that happens in Bag::Put at "),
    ("no_holder_with_way_to_callee", bag("void Put(ptr<Item> item) { _items.emplace_back(item); }") + "static void Fill(ptr<Bag> bag, ptr<Item> item) { bag->Put(item); }\nvoid Job(ptr<Bag> bag, ptr<Item> item) { Fill(bag, item); }", ", reached through Fill"),
    ("no_holder_brackets", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { bag->_itemsMap[1] = item; }", "item gets into Bag::_itemsMap of bag"),
    ("holder_from_caller", bag("void Put(ptr<Item> item) { _items.emplace_back(item); }") + "void Job(ptr<Bag> bag, ptr<Item> item) { item->SetParent(bag.get()); bag->Put(item); }", ""),
    ("holder_from_caller_of_export", bag() + "FO_SCRIPT_API void Fill(ptr<Bag> bag, ptr<Item> item) { bag->_items.emplace_back(item); }\nvoid Job(ptr<Bag> bag, ptr<Item> item) { item->SetParent(bag.get()); Fill(bag, item); }", "Fill: item gets into Bag::_items of bag"),
    ("holder_from_caller_by_address", bag() + "static void Fill(ptr<Bag> bag, ptr<Item> item) { bag->_items.emplace_back(item); }\nvoid Job(ptr<Bag> bag, ptr<Item> item) { auto later {&Fill}; item->SetParent(bag.get()); Fill(bag, item); }", "Fill: item gets into Bag::_items of bag"),
    ("list_from_caller", bag("void Hold(ptr<Item> item) { item->SetParent(this); }") + "void Job(ptr<Bag> bag, ptr<Item> item) { bag->Hold(item); bag->_items.emplace_back(item); }", ""),
    ("other_holder", bag() + "void Job(ptr<Bag> bag, ptr<Bag> other, ptr<Item> item) { item->SetParent(other.get()); bag->_items.emplace_back(item); }", "of bag, which is not known"),
    ("asked_holder", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { if (item->GetParent() == bag.get()) { bag->_items.emplace_back(item); } }", ""),
    ("asked_holder_id", "class Bag : public Map { public: FO_LTA_PROVIDES_COVER vector<ptr<Critter>> _critters {}; };\n"
     "void Job(ptr<Bag> bag, ptr<Critter> cr) { if (cr->GetMapId() == bag->GetId()) { bag->_critters.emplace_back(cr); } }", "cr gets into Bag::_critters of bag, which is not known to be its holder"),
    ("asked_list", bag(PUT, "FO_LTA_PROVIDES_COVER nptr<Item> Get(int index) const { return _items[index]; } FO_LTA_PROVIDES_COVER vector<ptr<Item>> _best {};")
     + "void Job(ptr<Bag> bag, ptr<Item> item) { if (bag->Get(1) == item) { bag->_best.emplace_back(item); } }", ""),
    ("through_reference", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { auto& items {bag->_items}; items.emplace_back(item); }", "item gets into Bag::_items of bag"),
    ("through_assignment", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { vector<ptr<Item>>* list {}; (list = &bag->_items)->emplace_back(item); }", "item gets into Bag::_items of bag"),
    ("through_parameter", bag() + "static void Fill(vector<ptr<Item>>* list, ptr<Bag> bag, ptr<Item> item) { list = &bag->_items; list->emplace_back(item); }\nvoid Job(ptr<Bag> bag, ptr<Item> item) { Fill(nullptr, bag, item); }", "item gets into Bag::_items of bag"),
    ("in_lambda", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { auto put {[&]() { bag->_items.emplace_back(item); }}; put(); }", "item gets into Bag::_items of bag"),
    ("in_lambda_with_holder", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { auto put {[&]() { bag->_items.emplace_back(item); }}; item->SetParent(bag.get()); put(); }", ""),
    ("in_lambda_that_calls_itself", bag() + "void Job(ptr<Bag> bag, ptr<Item> item, ptr<Item> next) { function<void(ptr<Item>, bool)> put {}; put = [&put, bag, next](ptr<Item> any, bool more) { bag->_items.emplace_back(any); if (more) { put(next, false); } }; item->SetParent(bag.get()); put(item, true); }", "any gets into Bag::_items of bag"),
    ("in_lambda_after_its_own_call", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { function<void(bool)> put {}; put = [&put, bag, item](bool more) { if (!more) { item->SetParent(" + NOBODY + "); return; } item->SetParent(bag.get()); put(false); bag->_items.emplace_back(item); }; put(true); }",
     ("item loses its holder, but has left no list of it", "item gets into Bag::_items of bag")),
    ("without_name", bag() + "ptr<Item> Choose();\nvoid Job(ptr<Bag> bag) { bag->_items.emplace_back(Choose()); }", "has no name here"),
    ("without_name_but_with_key", bag() + "ptr<Item> Choose();\nvoid Job(ptr<Bag> bag, ptr<Item> item) { item->SetParent(bag.get()); bag->_itemsMap.emplace(item->GetId(), Choose()); }", "has no name here"),
    ("asked_list_of_another", "class Room : public ServerEntity { public: FO_LTA_PROVIDES_COVER vector<ptr<Item>> _things {}; FO_LTA_PROVIDES_COVER nptr<Item> Find(int index) const { return _things[index]; } };\n"
     + bag("FO_LTA_PROVIDES_COVER vector<ptr<Room>> _rooms {}; FO_LTA_PROVIDES_COVER nptr<Item> Get(int index) const { return _rooms[0]->Find(index); } FO_LTA_PROVIDES_COVER vector<ptr<Item>> _best {};")
     + "void Job(ptr<Bag> bag, ptr<Item> item) { if (bag->Get(1) == item) { bag->_best.emplace_back(item); } }", "item gets into Bag::_best of bag"),
    ("asked_list_by_id", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { if (!bag->_itemsMap.count(item->GetId())) { return; } bag->_items.emplace_back(item); }", ""),
    ("asked_list_by_another_id", bag() + "void Job(ptr<Bag> bag, ptr<Item> item, ptr<Item> next) { if (!bag->_itemsMap.count(next->GetId())) { return; } bag->_items.emplace_back(item); }", "item gets into Bag::_items of bag"),
    ("in_initializer", "class Bag : public ServerEntity { public: explicit Bag(ptr<Item> item) : _best {item} { } FO_LTA_PROVIDES_COVER nptr<Item> _best {}; };", "item gets into Bag::_best of the receiver"),
    ("in_initializer_nobody", "class Bag : public ServerEntity { public: Bag() : _best {nullptr} { } FO_LTA_PROVIDES_COVER nptr<Item> _best {}; };", ""),
    # The holder comes first
    ("put_too_early", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { bag->_items.emplace_back(item); item->SetParent(bag.get()); }", "item gets into Bag::_items of bag"),
    ("put_on_all_paths", bag() + "void Job(ptr<Bag> bag, ptr<Item> item, bool there) { if (!there) { item->SetParent(bag.get()); } bag->_items.emplace_back(item); }", "item gets into Bag::_items of bag"),
    ("put_after_scripts", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { item->SetParent(bag.get()); Scripts(); bag->_items.emplace_back(item); }", "item gets into Bag::_items of bag"),
    ("put_after_wait", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { ScopedSyncContext locks {}; item->SetParent(bag.get()); locks.Sync(bag.get()); bag->_items.emplace_back(item); }", "item gets into Bag::_items of bag"),
    ("put_after_scripts_for_life", "class FO_LTA_FIXED_HOLDER Bag : public ServerEntity { public: FO_LTA_PROVIDES_COVER vector<ptr<Map>> _maps {}; };\nvoid Job(ptr<Bag> bag, ptr<Map> map) { map->SetParent(bag.get()); Scripts(); bag->_maps.emplace_back(map); }", "map gets into Bag::_maps of bag"),
    ("put_after_scripts_in_callee", bag("void Put(ptr<Item> item) { Scripts(); _items.emplace_back(item); }") + "void Job(ptr<Bag> bag, ptr<Item> item) { item->SetParent(bag.get()); bag->Put(item); }", "item gets into Bag::_items of the receiver"),
    ("put_after_refusal", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { if (item->GetParent() != bag.get()) { return; } bag->_items.emplace_back(item); }", ""),
    ("put_after_remembered_answer", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { bool is_mine {item->GetParent() == bag.get()}; if (is_mine) { bag->_items.emplace_back(item); } }", ""),
    ("put_after_forgotten_answer", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { bool is_mine {item->GetParent() == bag.get()}; Scripts(); if (is_mine) { bag->_items.emplace_back(item); } }", "item gets into Bag::_items of bag"),
    ("put_after_answer_forgotten_on_one_path", bag() + "void Job(ptr<Bag> bag, ptr<Item> item, bool quiet) { bool is_mine {item->GetParent() == bag.get()}; if (!quiet) { Scripts(); } if (is_mine) { bag->_items.emplace_back(item); } }", "item gets into Bag::_items of bag"),
    ("put_after_answer_about_the_former", bag() + "void Job(ptr<Bag> bag, ptr<Item> item, ptr<Item> next) { bool is_mine {item->GetParent() == bag.get()}; item = next; if (is_mine) { bag->_items.emplace_back(item); } }", "item gets into Bag::_items of bag"),
    ("put_after_another_holder", bag() + "void Job(ptr<Bag> bag, ptr<Bag> other, ptr<Item> item) { item->SetParent(bag.get()); item->SetParent(other.get()); bag->_items.emplace_back(item); }", "item gets into Bag::_items of bag"),
    ("put_after_loss", bag(PUT, TAKE) + "void Job(ptr<Bag> bag, ptr<Item> item, ptr<Item> same) { item->SetParent(bag.get()); bag->Take(same); bag->_items.emplace_back(item); }", "item gets into Bag::_items of bag"),
    ("put_after_loss_in_callee_of_callee", bag(PUT, TAKE) + "static void Leave(ptr<Bag> bag, ptr<Item> same) { bag->Take(same); }\nvoid Job(ptr<Bag> bag, ptr<Item> item, ptr<Item> same) { item->SetParent(bag.get()); Leave(bag, same); bag->_items.emplace_back(item); }", "item gets into Bag::_items of bag"),
    ("put_after_loss_by_null_argument", bag() + "static void Hang(ptr<Item> item, nptr<Bag> bag) { item->SetParent(bag); }\nvoid Job(ptr<Bag> bag, ptr<Item> item, ptr<Item> same) { item->SetParent(bag.get()); Hang(same, nptr<Bag> {}); bag->_items.emplace_back(item); }",
     ("same loses its holder", "item gets into Bag::_items of bag")),
    ("put_another", bag() + "void Job(ptr<Bag> bag, ptr<Item> item, ptr<Item> next) { item->SetParent(bag.get()); item = next; bag->_items.emplace_back(item); }", "item gets into Bag::_items of bag"),
    ("put_another_in_callee", bag() + "static void Fill(ptr<Bag> bag, ptr<Item> item, ptr<Item> next) { item = next; bag->_items.emplace_back(item); }\nvoid Job(ptr<Bag> bag, ptr<Item> item, ptr<Item> next) { item->SetParent(bag.get()); Fill(bag, item, next); }", "Fill: item gets into Bag::_items of bag"),
    ("put_by_same_lock", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { item->SetEntityLock(bag->GetEntityLock()); bag->_items.emplace_back(item); }", "item gets into Bag::_items of bag"),
    ("put_by_lock_of_engine", "class FO_LTA_NEVER_DESTROYED FO_LTA_LOCKS_ITSELF Bag : public Entity { public: ptr<EntityLock> GetEntityLock(); FO_LTA_PROVIDES_COVER vector<ptr<Item>> _items {}; };\nvoid Job(ptr<Bag> bag, ptr<Item> item) { item->SetEntityLock(bag->GetEntityLock()); bag->_items.emplace_back(item); }", ""),
    ("put_after_scripts_asked_again", YARD + "void Job(ptr<Bag> bag, ptr<Map> map) { map->SetParent(bag.get()); Scripts(); if (map->GetParent() != bag.get()) { return; } bag->_maps.emplace_back(map); }", ""),
    ("put_after_locks_given_away", bag() + "static void Leave(ScopedSyncContext& locks) { locks.GetContext().YieldLocks(); }\nvoid Job(ptr<Bag> bag, ptr<Item> item, ScopedSyncContext& locks) { item->SetParent(bag.get()); Leave(locks); bag->_items.emplace_back(item); }", "item gets into Bag::_items of bag"),
    ("put_after_locks_kept", bag() + "static void Leave(ScopedSyncContext& locks) { }\nvoid Job(ptr<Bag> bag, ptr<Item> item, ScopedSyncContext& locks) { item->SetParent(bag.get()); Leave(locks); bag->_items.emplace_back(item); }", ""),
    ("put_after_end_of_ban", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { item->SetParent(bag.get()); { WorldChangeBan ban {}; } Scripts(); bag->_items.emplace_back(item); }", "item gets into Bag::_items of bag"),
    ("put_after_lone_ban", bag() + "void Job(ptr<Bag> bag, ptr<Item> item, bool quiet) { item->SetParent(bag.get()); if (quiet) WorldChangeBan ban {}; Scripts(); bag->_items.emplace_back(item); }", "item gets into Bag::_items of bag"),
    ("put_after_ban_of_loop", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { item->SetParent(bag.get()); for (int i = 0; i < 2; i++) WorldChangeBan ban {}; Scripts(); bag->_items.emplace_back(item); }", "item gets into Bag::_items of bag"),
    ("put_under_ban", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { item->SetParent(bag.get()); WorldChangeBan ban {}; Scripts(); bag->_items.emplace_back(item); }", ""),
    ("put_after_callee_chose", bag() + "static void Choose(ptr<Item>& item, ptr<Item> next) { item = next; }\nvoid Job(ptr<Bag> bag, ptr<Item> item, ptr<Item> next) { item->SetParent(bag.get()); Choose(item, next); bag->_items.emplace_back(item); }", "item gets into Bag::_items of bag"),
    ("put_after_callee_looked", bag() + "static int Count(ptr<Item>& item) { return item->GetId(); }\nvoid Job(ptr<Bag> bag, ptr<Item> item) { item->SetParent(bag.get()); Count(item); bag->_items.emplace_back(item); }", ""),
    # A list that parts of the owner have names an entity in several places
    ("put_again_elsewhere", HEXES + f"void Job(ptr<Bag> bag, ptr<Item> item) {{ {SAME} {ENTER_HEXES} }}", "nothing shows that it has left all other places there"),
    ("put_again_after_all", HEXES + f"void Job(ptr<Bag> bag, ptr<Item> item) {{ {SAME} {LEAVE_HEXES} {ENTER_HEXES} }}", ""),
    ("put_again_too_early", HEXES + f"void Job(ptr<Bag> bag, ptr<Item> item) {{ {SAME} {ENTER_HEXES} {LEAVE_HEXES} }}", "nothing shows that it has left all other places there"),
    ("put_again_after_others", HEXES + f"void Job(ptr<Bag> bag, ptr<Item> item) {{ {SAME} {LEAVE_HEXES} {ENTER_HEXES.replace('i = 0; i < 3', 'i = 3; i < 6')} }}", "nothing shows that it has left all other places there"),
    ("put_again_by_turns", HEXES + f"void Job(ptr<Bag> bag, ptr<Item> item) {{ {SAME} for (int i = 0; i < 3; i++) {{ auto hex {{bag->GetHex(i)}}; vec_remove_unique_value(hex->Items, item); vec_add_unique_value(hex->Items, item); }} }}", "nothing shows that it has left all other places there"),
    ("put_again_by_callees", HEXES + f"static void Leave(ptr<Bag> bag, ptr<Item> item) {{ {LEAVE_HEXES} }}\nstatic void Enter(ptr<Bag> bag, ptr<Item> item) {{ {ENTER_HEXES} }}\nvoid Job(ptr<Bag> bag, ptr<Item> item) {{ {SAME} Leave(bag, item); Enter(bag, item); }}", ""),
    ("put_again_by_callees_early", HEXES + f"static void Leave(ptr<Bag> bag, ptr<Item> item) {{ {LEAVE_HEXES} }}\nstatic void Enter(ptr<Bag> bag, ptr<Item> item) {{ {ENTER_HEXES} }}\nvoid Job(ptr<Bag> bag, ptr<Item> item) {{ {SAME} Enter(bag, item); Leave(bag, item); }}", "nothing shows that it has left all other places there"),
    ("put_twice_in_callee", HEXES + f"void Job(ptr<Bag> bag, ptr<Item> item) {{ bag->Put(item); {ENTER_HEXES} }}", "nothing shows that it has left all other places there"),
    ("put_in_two_single_places", HEXES + "void Job(ptr<Bag> bag, ptr<Item> item) { item->SetParent(bag.get()); auto hex {bag->GetHex(5)}; vec_add_unique_value(hex->Items, item); auto next {bag->GetHex(6)}; vec_add_unique_value(next->Items, item); }", "nothing shows that it has left all other places there"),
    # Around a point: a property of the entity tells it to the loop that takes the entity out
    ("moved", YARDS + "void Job(ptr<Bag> bag, ptr<Room> item, int spot) { if (item->GetParent() != bag.get()) { return; } bag->Leave(item, item->GetSpot()); bag->Enter(item, spot); item->SetSpot(spot); }", ""),
    ("moved_without_leaving", YARDS + "void Job(ptr<Bag> bag, ptr<Room> item, int spot) { if (item->GetParent() != bag.get()) { return; } bag->Enter(item, spot); item->SetSpot(spot); }",
     ("nothing shows that it has left all other places there", "Spot of item changes, but nothing shows that it has left the places in Hex::Items that the old one tells")),
    ("moved_and_told_too_early", YARDS + "void Job(ptr<Bag> bag, ptr<Room> item, int spot) { if (item->GetParent() != bag.get()) { return; } item->SetSpot(spot); bag->Leave(item, item->GetSpot()); bag->Enter(item, item->GetSpot()); }", "Spot of item changes, but nothing shows that it has left the places in Hex::Items that the old one tells"),
    ("moved_and_told_wrong", YARDS + "void Job(ptr<Bag> bag, ptr<Room> item, int spot) { if (item->GetParent() != bag.get()) { return; } bag->Leave(item, item->GetSpot()); bag->Enter(item, spot); item->SetSpot(spot + 1); }", "around a point that nothing tells to the loop which takes it out"),
    ("moved_and_not_told", YARDS + "void Job(ptr<Bag> bag, ptr<Room> item, int spot) { if (item->GetParent() != bag.get()) { return; } bag->Leave(item, item->GetSpot()); bag->Enter(item, spot); }", "around a point that nothing tells to the loop which takes it out"),
    ("resized", YARDS + "void Job(ptr<Bag> bag, ptr<Room> item, int size) { if (item->GetParent() != bag.get()) { return; } bag->Leave(item, item->GetSpot()); item->SetSize(size); bag->Enter(item, item->GetSpot()); }", ""),
    ("resized_in_place", YARDS + "void Job(ptr<Bag> bag, ptr<Room> item, int size) { if (item->GetParent() != bag.get()) { return; } item->SetSize(size); }", "Size of item changes, but nothing shows that it has left the places in Hex::Items that the old one tells"),
    # Who leaves a list
    ("left_unasked", bag(PUT, TAKE) + "void Job(ptr<Bag> bag, ptr<Item> item) { bag->_itemsMap.erase(item->GetId()); " + LOSE + " }", "item has left Bag::_itemsMap " + LEFT_ANOTHER.format("bag")),
    ("one_list_left", bag(PUT) + "void Job(ptr<Bag> bag, ptr<Item> item) { vec_remove_unique_value(bag->_items, item); item->SetParent(" + NOBODY + "); }", "item loses its holder, but is still in Bag::_itemsMap of it"),
    ("no_list_left", bag(PUT) + "void Job(ptr<Item> item) { item->SetParent(" + NOBODY + "); }", "item loses its holder, but has left no list of it"),
    ("left_by_iterator", bag(PUT) + "void Job(ptr<Bag> bag, int id) { auto it {bag->_itemsMap.find(id)}; ptr<Item> item {it->second}; bag->_itemsMap.erase(it); vec_remove_unique_value(bag->_items, item); item->SetParent(" + NOBODY + "); }", ""),
    ("left_by_another_iterator", bag(PUT) + "void Job(ptr<Bag> bag, int id, int next) { auto it {bag->_itemsMap.find(id)}; auto it2 {bag->_itemsMap.find(next)}; ptr<Item> item {it2->second}; bag->_itemsMap.erase(it); vec_remove_unique_value(bag->_items, item); item->SetParent(" + NOBODY + "); }", "item loses its holder, but is still in Bag::_itemsMap of it"),
    ("left_maybe_another_list", bag(PUT) + "vector<ptr<Item>>& Choose();\nvoid Job(ptr<Bag> bag, ptr<Item> item, bool mine) { vec_remove_unique_value(mine ? bag->_items : Choose(), item); bag->_itemsMap.erase(item->GetId()); item->SetParent(" + NOBODY + "); }",
     ("may change Bag::_items or something else", "item has left Bag::_itemsMap " + LEFT_ANOTHER.format("bag"))),
    ("left_in_callee", bag(PUT, "void Forget(ptr<Item> item) { vec_remove_unique_value(_items, item); _itemsMap.erase(item->GetId()); }")
     + "void Job(ptr<Bag> bag, ptr<Item> item) { bag->Forget(item); item->SetParent(" + NOBODY + "); }", ""),
    ("left_in_caller", bag(PUT, "void Free(ptr<Item> item) { item->SetParent(" + NOBODY + "); }")
     + "void Job(ptr<Bag> bag, ptr<Item> item) { bag->Free(item); vec_remove_unique_value(bag->_items, item); _itemsOf(bag).erase(item->GetId()); }".replace("_itemsOf(bag)", "bag->_itemsMap"), "item loses its holder, but has left no list of it"),
    ("left_too_late", bag(PUT) + "void Job(ptr<Bag> bag, ptr<Item> item) { vec_remove_unique_value(bag->_items, item); item->SetParent(" + NOBODY + "); bag->_itemsMap.erase(item->GetId()); }", "item loses its holder, but is still in Bag::_itemsMap of it"),
    ("left_by_own_function_of_entity", "class Room : public Item { public: void clear() { _uses = 0; } };\nclass Bag : public ServerEntity { public: FO_LTA_PROVIDES_COVER nptr<Room> _room {}; void Put(ptr<Room> item) { item->SetParent(this); _room = item; } };\nvoid Job(ptr<Bag> bag, ptr<Room> item) { bag->_room->clear(); item->SetParent(" + NOBODY + "); }", "item loses its holder, but has left no list of it"),
    ("left_on_one_path", bag(PUT) + "void Job(ptr<Bag> bag, ptr<Item> item, bool there) { vec_remove_unique_value(bag->_items, item); if (there) { bag->_itemsMap.erase(item->GetId()); } item->SetParent(" + NOBODY + "); }", "item loses its holder, but is still in Bag::_itemsMap of it"),
    ("left_before_scripts", bag(PUT) + "void Job(ptr<Bag> bag, ptr<Item> item) { vec_remove_unique_value(bag->_items, item); bag->_itemsMap.erase(item->GetId()); Scripts(); item->SetParent(" + NOBODY + "); }", "item loses its holder, but has left no list of it"),
    ("left_and_put_again", bag(PUT) + "void Job(ptr<Bag> bag, ptr<Item> item) { vec_remove_unique_value(bag->_items, item); bag->_itemsMap.erase(item->GetId()); bag->Put(item); item->SetParent(" + NOBODY + "); }", "item loses its holder, but is still in Bag::_items, Bag::_itemsMap of it"),
    ("left_and_put_again_by_callees", bag(PUT) + "static void Fill(ptr<Bag> bag, ptr<Item> same) { bag->Put(same); }\nvoid Job(ptr<Bag> bag, ptr<Item> item, ptr<Item> same) { vec_remove_unique_value(bag->_items, item); bag->_itemsMap.erase(item->GetId()); Fill(bag, same); item->SetParent(" + NOBODY + "); }", "item loses its holder, but is still in Bag::_items, Bag::_itemsMap of it"),
    ("left_list_of_caller", bag("void Hold(ptr<Item> item) { item->SetParent(this); }") + "void Job(ptr<Bag> bag, ptr<Item> item) { bag->Hold(item); bag->_items.emplace_back(item); bag->_itemsMap.emplace(item->GetId(), item); }\n"
     "void Drop(ptr<Bag> bag, ptr<Item> item) { vec_remove_unique_value(bag->_items, item); item->SetParent(" + NOBODY + "); }", "item loses its holder, but is still in Bag::_itemsMap of it"),
    ("left_by_two_ways", bag(PUT, TAKE) + "class Room : public ServerEntity { public: FO_LTA_PROVIDES_COVER vector<ptr<Item>> _things {}; void Drop(ptr<Item> item) { vec_remove_unique_value(_things, item); item->SetParent(" + NOBODY + "); } void Hang(ptr<Item> item) { item->SetParent(this); _things.emplace_back(item); } };\n"
     "void Job(ptr<Bag> bag, ptr<Room> room, ptr<Item> item, bool there) { if (there) { bag->Take(item); } else { room->Drop(item); } }", ""),
    ("left_in_interrupted_block", bag(PUT) + "void Check();\nvoid Job(ptr<Bag> bag, ptr<Item> item) { vec_remove_unique_value(bag->_items, item); try { Check(); bag->_itemsMap.erase(item->GetId()); } catch (...) { } item->SetParent(" + NOBODY + "); }", "item loses its holder, but is still in Bag::_itemsMap of it"),
    ("left_in_interrupted_condition", bag(PUT) + "void Check();\nvoid Job(ptr<Bag> bag, ptr<Item> item, ptr<Item> same) { vec_remove_unique_value(bag->_items, item); bag->_itemsMap.erase(item->GetId()); try { if (bag->_items.emplace_back(same).get() == item.get()) { throw 1; } } catch (...) { } item->SetParent(" + NOBODY + "); }",
     ("same gets into Bag::_items of bag", "item loses its holder, but is still in Bag::_items of it")),
    ("left_before_interrupted_block", bag(PUT) + "void Check();\nvoid Job(ptr<Bag> bag, ptr<Item> item) { vec_remove_unique_value(bag->_items, item); bag->_itemsMap.erase(item->GetId()); try { Check(); } catch (...) { } item->SetParent(" + NOBODY + "); }", ""),
    ("left_list_of_another", bag(PUT, "void Take(ptr<Item> item) { _items.erase(item->GetId()); _itemsMap.erase(item->GetId()); item->SetParent(" + NOBODY + "); }").replace("vector<ptr<Item>> _items", "unordered_map<int, ptr<Item>> _items").replace("_items.emplace_back(item)", "_items.emplace(item->GetId(), item)")
     + f"void Job(ptr<Bag> bag, ptr<Bag> other, ptr<Item> item) {{ {SAME} other->Take(item); }}", "item has left Bag::_items, Bag::_itemsMap " + LEFT_ANOTHER.format("other")),
    ("left_list_of_asked_holder", bag(PUT, "void Take(ptr<Item> item) { _items.erase(item->GetId()); _itemsMap.erase(item->GetId()); item->SetParent(" + NOBODY + "); }").replace("vector<ptr<Item>> _items", "unordered_map<int, ptr<Item>> _items").replace("_items.emplace_back(item)", "_items.emplace(item->GetId(), item)")
     + f"void Job(ptr<Bag> bag, ptr<Item> item) {{ {SAME} bag->Take(item); }}", ""),
    ("left_unless_there", bag(PUT) + f"void Job(ptr<Bag> bag, ptr<Item> item) {{ vec_safe_remove_unique_value(bag->_items, item); bag->_itemsMap.erase(item->GetId()); {LOSE} }}", "item has left Bag::_items, Bag::_itemsMap " + LEFT_ANOTHER.format("bag")),
    ("left_unless_there_asked", bag(PUT) + f"void Job(ptr<Bag> bag, ptr<Item> item) {{ {SAME} vec_safe_remove_unique_value(bag->_items, item); bag->_itemsMap.erase(item->GetId()); {LOSE} }}", ""),
    ("left_list_filled_elsewhere", bag(PUT, TAKE, "FO_LTA_PROVIDES_COVER nptr<Item> _hand {}; void Hang(ptr<Item> item) { item->SetParent(this); _hand = item; }") + "void Job(ptr<Bag> bag, ptr<Item> item) { bag->Take(item); }", "item loses its holder, but is still in Bag::_hand of it"),
    ("left_list_of_derived", bag(PUT, TAKE) + "class Room : public Bag { public: FO_LTA_PROVIDES_COVER nptr<Item> _hand {}; void Hang(ptr<Item> item) { if (item->GetParent() == this) { _hand = item; } } };\nvoid Job(ptr<Room> room, ptr<Item> item) { room->Take(item); }", "item loses its holder, but is still in Room::_hand of it"),
    ("left_list_of_part", HEX + bag(PUT, TAKE, "Hex _hex {}; void Hang(ptr<Item> item) { item->SetParent(this); _hex.Items.emplace_back(item); }") + "void Job(ptr<Bag> bag, ptr<Item> item) { bag->Take(item); }", "item loses its holder, but is still in Hex::Items of it"),
    ("left_all_places", HEXES + f"void Job(ptr<Bag> bag, ptr<Item> item) {{ {LEAVE_HEXES} vec_remove_unique_value(bag->_items, item); item->SetParent({NOBODY}); }}", ""),
    ("left_all_places_in_callee", HEXES + f"static void Leave(ptr<Bag> bag, ptr<Item> item) {{ {LEAVE_HEXES} }}\nvoid Job(ptr<Bag> bag, ptr<Item> item) {{ Leave(bag, item); vec_remove_unique_value(bag->_items, item); item->SetParent({NOBODY}); }}", ""),
    ("left_all_places_of_many", HEXES + f"void Job(ptr<Bag> bag, vector<ptr<Item>> items) {{ for (ptr<Item> item : items) {{ {LEAVE_HEXES} vec_remove_unique_value(bag->_items, item); item->SetParent({NOBODY}); }} }}", ""),
    ("left_all_places_in_two_loops", HEXES + f"void Job(ptr<Bag> bag, ptr<Item> item) {{ for (int j = 0; j < 2; j++) {{ {LEAVE_HEXES} }} {LOSE_ALL} }}", STILL),
    ("left_all_places_on_one_path", HEXES + f"void Job(ptr<Bag> bag, ptr<Item> item, bool there) {{ if (there) {{ {LEAVE_HEXES} }} {LOSE_ALL} }}", STILL),
    ("left_all_places_in_some_callee", HEXES + f"static void Leave(ptr<Bag> bag, ptr<Item> item) {{ if (bag->_items.empty()) {{ return; }} {LEAVE_HEXES} }}\nvoid Job(ptr<Bag> bag, ptr<Item> item) {{ Leave(bag, item); {LOSE_ALL} }}", STILL),
    ("left_all_places_unless_there", HEXES + f"void Job(ptr<Bag> bag, ptr<Item> item) {{ {LEAVE_HEXES.replace('vec_remove', 'vec_safe_remove')} {LOSE_ALL} }}", STILL),
    ("left_other_places", HEXES + f"void Job(ptr<Bag> bag, ptr<Item> item) {{ {LEAVE_HEXES.replace('i < 3', 'i < 2')} {LOSE_ALL} }}", STILL),
    ("left_every_other_place", HEXES + f"void Job(ptr<Bag> bag, ptr<Item> item) {{ {LEAVE_HEXES.replace('i++', 'i += 2')} {LOSE_ALL} }}", STILL),
    ("left_places_until_break", HEXES + f"void Job(ptr<Bag> bag, ptr<Item> item, int last) {{ {LEAVE_HEXES.replace('item); }', 'item); if (i == last) { break; } }')} {LOSE_ALL} }}", STILL),
    ("left_places_but_one", HEXES + f"void Job(ptr<Bag> bag, ptr<Item> item, int last) {{ {LEAVE_HEXES.replace('auto hex', 'if (i == last) { continue; } auto hex')} {LOSE_ALL} }}", STILL),
    ("left_around_its_point", YARDS + f"void Job(ptr<Bag> bag, ptr<Room> item) {{ if (item->GetParent() != bag.get()) {{ return; }} bag->Leave(item, item->GetSpot()); {LOSE} }}", ""),
    ("left_around_another_point", YARDS + f"void Job(ptr<Bag> bag, ptr<Room> item, int spot) {{ if (item->GetParent() != bag.get()) {{ return; }} bag->Leave(item, spot); {LOSE} }}", STILL.replace("is still in Hex::Items of it", "")),
    ("left_and_put_somewhere", HEXES + f"void Job(ptr<Bag> bag, ptr<Item> item) {{ {SAME} {LEAVE_HEXES} {ENTER_HEXES.replace('i = 0; i < 3', 'i = 3; i < 6')} {LOSE_ALL} }}", (STILL, "nothing shows that it has left all other places there")),
    ("left_one_place", HEXES + "void Job(ptr<Bag> bag, ptr<Item> item) { auto hex {bag->GetHex(0)}; vec_remove_unique_value(hex->Items, item); vec_remove_unique_value(bag->_items, item); item->SetParent(" + NOBODY + "); }", "item loses its holder, but is still in Hex::Items of it"),
    ("left_one_place_of_each", HEXES + "ptr<Item> Choose(int index);\nvoid Job(ptr<Bag> bag) { auto hex {bag->GetHex(0)}; for (int i = 0; i < 3; i++) { ptr<Item> item {Choose(i)}; vec_remove_unique_value(hex->Items, item); vec_remove_unique_value(bag->_items, item); item->SetParent(" + NOBODY + "); } }", "item loses its holder, but is still in Hex::Items of it"),
    ("left_one_place_of_each_in_list", HEXES + "void Job(ptr<Bag> bag, vector<ptr<Item>> items) { auto hex {bag->GetHex(0)}; for (ptr<Item> item : items) { vec_remove_unique_value(hex->Items, item); vec_remove_unique_value(bag->_items, item); item->SetParent(" + NOBODY + "); } }", "item loses its holder, but is still in Hex::Items of it"),
    ("left_one_place_of_each_in_lambda", HEXES + "ptr<Item> Choose(int index);\nvoid Job(ptr<Bag> bag) { auto hex {bag->GetHex(0)}; auto drop {[&](ptr<Item> item) { vec_remove_unique_value(hex->Items, item); vec_remove_unique_value(bag->_items, item); item->SetParent(" + NOBODY + "); }}; for (int i = 0; i < 3; i++) { drop(Choose(i)); } }", "item loses its holder, but is still in Hex::Items of it"),
    ("maybe_no_holder", bag(PUT) + "static void Hang(ptr<Item> item, nptr<Bag> bag) { item->SetParent(bag); }\nnptr<Bag> Choose();\nvoid Job(ptr<Item> item) { nptr<Bag> bag {Choose()}; Hang(item, bag); }", "item loses its holder, but has left no list of it"),
    ("certain_holder", bag(PUT) + "static void Hang(ptr<Item> item, nptr<Bag> bag) { item->SetParent(bag); }\nnptr<Bag> Choose();\nvoid Job(ptr<Item> item) { nptr<Bag> bag {Choose()}; if (bag) { Hang(item, bag); } }", ""),
    ("holder_without_name", bag(PUT) + "static void Hang(ptr<Item> item, nptr<Bag> bag) { item->SetParent(bag); }\nvoid Job(ptr<Item> item) { Hang(item, nptr<Bag> {}); }",
     "item loses its holder, but has left no list of it"),
    ("left_by_clearing", bag(PUT) + f"void Job(ptr<Bag> bag, ptr<Item> item) {{ {SAME} bag->_items.clear(); bag->_itemsMap.erase(item->GetId()); {LOSE} }}", ""),
    ("left_by_clearing_unasked", bag(PUT) + f"void Job(ptr<Bag> bag, ptr<Item> item) {{ bag->_items.clear(); bag->_itemsMap.erase(item->GetId()); {LOSE} }}", "item has left Bag::_items, Bag::_itemsMap " + LEFT_ANOTHER.format("bag")),
    ("left_by_clearing_a_part", SHELVES + "void Job(ptr<Bag> bag, ptr<Item> item) { bag->_shelves[0].clear(); item->SetParent(" + NOBODY + "); }", "item loses its holder, but has left no list of it"),
    ("left_by_clearing_all_parts", SHELVES + f"void Job(ptr<Bag> bag, ptr<Item> item) {{ {SAME} bag->_shelves.clear(); {LOSE} }}", ""),
    ("left_by_clearing_all_parts_unasked", SHELVES + f"void Job(ptr<Bag> bag, ptr<Item> item) {{ bag->_shelves.clear(); {LOSE} }}", "item has left Bag::_shelves " + LEFT_ANOTHER.format("bag")),
    ("left_by_clearing_a_named_part", SHELVES + "void Job(ptr<Bag> bag, ptr<Item> item) { auto& shelf {bag->_shelves[0]}; shelf.clear(); item->SetParent(" + NOBODY + "); }", "item loses its holder, but has left no list of it"),
    ("left_by_clearing_one_place", HEXES + "void Job(ptr<Bag> bag, ptr<Item> item) { auto hex {bag->GetHex(0)}; hex->Items.clear(); vec_remove_unique_value(bag->_items, item); item->SetParent(" + NOBODY + "); }", "item loses its holder, but is still in Hex::Items of it"),
    ("left_only_friends", "class Bag : public Map { public: FO_LTA_PROVIDES_COVER vector<ptr<Critter>> _critters {}; void Hold(ptr<Critter> cr) { cr->SetParent(this); _critters.emplace_back(cr); } };\n"
     "void Job(ptr<Critter> cr, ptr<Critter> other) { if (!cr->_friends.empty()) { return; } cr->SetParent(" + NOBODY + "); }", "cr loses its holder, but has left no list of it"),
    ("left_all_but_a_late_list", bag(PUT, "FO_LTA_PROVIDES_COVER vector<ptr<Item>> _best {}; void Praise(ptr<Item> item) { if (item->GetParent() == this) { _best.emplace_back(item); } }")
     + "void Job(ptr<Bag> bag, ptr<Item> item) { vec_remove_unique_value(bag->_items, item); bag->_itemsMap.erase(item->GetId()); item->SetParent(" + NOBODY + "); }", "item loses its holder, but is still in Bag::_best of it"),
    ("left_a_late_list_too", bag(PUT, "FO_LTA_PROVIDES_COVER vector<ptr<Item>> _best {}; void Praise(ptr<Item> item) { if (item->GetParent() == this) { _best.emplace_back(item); } }")
     + "void Job(ptr<Bag> bag, ptr<Item> item) { vec_remove_unique_value(bag->_items, item); bag->_itemsMap.erase(item->GetId()); vec_remove_unique_value(bag->_best, item); item->SetParent(" + NOBODY + "); }", ""),
    ("left_one_of_many_maps", "class Bag : public ServerEntity { public: FO_LTA_PROVIDES_COVER vector<unordered_map<int, ptr<Item>>> _drawers {}; void Put(ptr<Item> item, int index) { item->SetParent(this); _drawers[index].emplace(item->GetId(), item); } };\n"
     "void Job(ptr<Bag> bag, ptr<Item> item) { bag->_drawers[0].erase(item->GetId()); item->SetParent(" + NOBODY + "); }", "item loses its holder, but has left no list of it"),
    ("left_the_shelf_that_has_it", SHELVES + "void Job(ptr<Bag> bag, ptr<Item> item) { vec_remove_unique_value(bag->_shelves[0], item); item->SetParent(" + NOBODY + "); }", ""),
    ("left_in_locked_world", bag(PUT) + "FO_LTA_WORLD_LOCKED void Job(ptr<Bag> bag, ptr<Item> item) { bag->Put(item); item->SetParent(" + NOBODY + "); }", "item loses its holder, but is still in Bag::_items, Bag::_itemsMap of it"),
    ("left_as_nobody", "class Bag : public ServerEntity { public: void Put(ptr<Item> item) { item->SetParent(this); _best = item; } void Take() { nptr<Item> item {_best}; if (!item) { return; } _best = nullptr; item->SetParent(" + NOBODY + "); } FO_LTA_PROVIDES_COVER nptr<Item> _best {}; };", ""),
    ("left_as_nobody_unasked", "class Bag : public ServerEntity { public: void Put(ptr<Item> item) { item->SetParent(this); _best = item; } void Take(ptr<Item> item) { _best = nullptr; item->SetParent(" + NOBODY + "); } FO_LTA_PROVIDES_COVER nptr<Item> _best {}; };", "item has left Bag::_best " + LEFT_ANOTHER.format("the receiver")),
    ("left_at_end_of_world", bag(PUT) + "class EntityManager { public: FO_LTA_WORLD_LOCKED void DestroyAllEntities(ptr<Item> item) { item->SetParent(" + NOBODY + "); } };", ""),
    # Who is destroyed
    ("destroyed_in_list", bag(PUT, TAKE) + "void Job(ptr<Bag> bag, ptr<Item> item) { item->MarkAsDestroyed(); }", "item is destroyed, but may still have a holder"),
    ("destroyed_after_list", bag(PUT, TAKE) + "void Job(ptr<Bag> bag, ptr<Item> item) { bag->Take(item); item->MarkAsDestroyed(); }", ""),
    ("destroyed_before_list", bag(PUT, TAKE) + "void Job(ptr<Bag> bag, ptr<Item> item) { item->MarkAsDestroyed(); bag->Take(item); }", "item is destroyed, but may still have a holder"),
    ("destroyed_after_scripts", bag(PUT, TAKE) + "void Job(ptr<Bag> bag, ptr<Item> item) { bag->Take(item); Scripts(); item->MarkAsDestroyed(); }", "item is destroyed, but may still have a holder"),
    ("destroyed_after_holder_in_callees", bag(PUT, TAKE) + "static void Fill(ptr<Bag> bag, ptr<Item> same) { bag->Put(same); }\nvoid Job(ptr<Bag> bag, ptr<Item> item, ptr<Item> same) { if (item->GetParent()) { return; } Fill(bag, same); item->MarkAsDestroyed(); }", "item is destroyed, but may still have a holder"),
    ("destroyed_in_destructor", bag(PUT, TAKE) + "class Room : public Item { public: ~Room() { MarkAsDestroyed(); } };", "the receiver is destroyed, but may still have a holder"),
    ("destroyed_after_question", bag(PUT, TAKE) + "void report_and_exit();\nvoid Job(ptr<Item> item) { if (item->GetParent()) { report_and_exit(); } item->MarkAsDestroyed(); }", ""),
    ("destroyed_in_callee", bag(PUT, TAKE) + "static void Finish(ptr<Item> item) { item->MarkAsDestroyed(); }\nvoid Job(ptr<Bag> bag, ptr<Item> item, bool there) { if (there) { bag->Take(item); Finish(item); } }", ""),
    ("destroyed_never_held", bag(PUT, TAKE) + "class Room : public ServerEntity { };\nvoid Job(ptr<Room> room) { room->MarkAsDestroyed(); }", ""),
    ("destroyed_another_without_name", bag(PUT, TAKE) + "ptr<Item> Choose(int index);\nvoid Job() { if (Choose(1)->GetParent()) { return; } Choose(2)->MarkAsDestroyed(); }", "is destroyed, but may still have a holder"),
    ("destroyed_with_name", bag(PUT, TAKE) + "ptr<Item> Choose(int index);\nvoid Job() { ptr<Item> item {Choose(1)}; if (item->GetParent()) { return; } item->MarkAsDestroyed(); }", ""),
    ("destroyed_without_typed_holder", "class Bag : public Critter { public: FO_LTA_HOLDER_COVER nptr<Map> GetYard() const { return GetParent().dyn_cast<Map>(); } };\nvoid Job(ptr<Bag> cr) { if (cr->GetYard()) { return; } cr->MarkAsDestroyed(); }", "cr is destroyed, but may still have a holder"),
    ("destroyed_with_empty_field", "class Bag : public Critter { public: FO_LTA_HOLDER_COVER nptr<Map> GetYard() const { return _yard; } FO_LTA_HOLDER_COVER nptr<Map> _yard {}; };\nvoid Job(ptr<Bag> cr) { if (cr->GetYard()) { return; } cr->MarkAsDestroyed(); }", "cr is destroyed, but may still have a holder"),
    ("destroyed_after_own_question", "class Bag : public Critter { public: FO_LTA_HOLDER_COVER nptr<ServerEntity> GetOwner() const { return GetParent(); } };\nvoid Job(ptr<Bag> cr) { if (cr->GetOwner()) { return; } cr->MarkAsDestroyed(); }", ""),
    ("destroyed_after_question_by_counted_link", bag(PUT, TAKE) + "void Job(ptr<Item> item) { if (item->HoldParent()) { return; } item->MarkAsDestroyed(); }", ""),
    ("destroyed_after_question_about_another_link", bag(PUT, TAKE, "FO_LTA_HOLDER_COVER refcount_nptr<ServerEntity> HoldOther(ptr<Item> item) const { return item->_parent.try_hold_ref(); }")
     + "void Job(ptr<Bag> bag, ptr<Item> item) { if (bag->HoldOther(item)) { return; } bag->MarkAsDestroyed(); }", "Bag::HoldOther is FO_LTA_HOLDER_COVER, or overrides such a function, but returns something that is not known to be the holder"),
    ("destroyed_after_question_with_lambda", "class Bag : public Critter { public: FO_LTA_HOLDER_COVER nptr<ServerEntity> GetOwner() const { auto is_alone {[&]() { return _friends.empty(); }}; is_alone(); return GetParent(); } };\nvoid Job(ptr<Bag> cr) { if (cr->GetOwner()) { return; } cr->MarkAsDestroyed(); }", ""),
    ("destroyed_after_question_to_manager", bag(PUT, TAKE) + "class Room { public: FO_LTA_HOLDER_COVER nptr<ServerEntity> GetOwner(ptr<Item> item) const { return item->GetParent(); } };\nvoid Job(Room& room, ptr<Item> item) { if (room.GetOwner(item)) { return; } item->MarkAsDestroyed(); }", ""),
    # Changes that nobody follows
    ("swapped", bag() + "void Job(ptr<Bag> bag, vector<ptr<Item>>& items) { bag->_items.swap(items); }", "swap may change Bag::_items"),
    ("given_away", bag() + "static void Fill(vector<ptr<Item>>& items) { items.clear(); }\nvoid Job(ptr<Bag> bag) { Fill(bag->_items); }", "Fill may change Bag::_items"),
    ("replaced_in_result", bag("vector<ptr<Item>>& GetItems() { return _items; }") + "void Job(ptr<Bag> bag, ptr<Item> item) { auto& first {bag->GetItems()[0]}; first = item; }", "item gets into Bag::_items of bag"),
    ("replaced_by_reference", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { auto& first {bag->_items[0]}; first = item; }", "item gets into Bag::_items of bag"),
    ("replaced_in_loop", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { for (auto& each : bag->_items) { each = item; } }", "item gets into Bag::_items of bag"),
    ("replaced_in_own_list", "void Job(vector<ptr<Item>> items, ptr<Item> item) { vector<ptr<Item>> own {copy_hold_ref(items)}; for (auto& each : own) { each = item; } }", ""),
    ("replaced_somewhere", "vector<ptr<Item>>& Find();\nvoid Job(ptr<Item> item) { for (auto& each : Find()) { each = item; } }", "nothing tells which list"),
    ("replaced_at_new_place", bag(SLOTS) + "void Job(ptr<Bag> bag, ptr<Item> item) { auto [place, is_new] {bag->_slots.try_emplace(1)}; place->second = item; }", "item gets into Bag::_slots of bag"),
    ("replaced_at_new_place_with_holder", bag(SLOTS) + "void Job(ptr<Bag> bag, ptr<Item> item) { item->SetParent(bag.get()); auto [place, is_new] {bag->_slots.try_emplace(1)}; place->second = item; }", ""),
    ("replaced_at_new_place_without_name", bag(SLOTS) + "void Job(ptr<Bag> bag, ptr<Item> item) { bag->_slots.try_emplace(1).first->second = item; }", "item gets into Bag::_slots of bag"),
    ("replaced_at_new_place_without_name_with_holder", bag(SLOTS) + "void Job(ptr<Bag> bag, ptr<Item> item) { item->SetParent(bag.get()); bag->_slots.try_emplace(1).first->second = item; }", ""),
    ("replaced_at_place_of_result", bag(SLOTS) + "void Job(ptr<Bag> bag, ptr<Item> item) { const auto made {bag->_slots.try_emplace(1)}; made.first->second = item; }", "item gets into Bag::_slots of bag"),
    ("put_with_hint", bag(SLOTS) + "void Job(ptr<Bag> bag, ptr<Item> item) { bag->_slots.emplace_hint(bag->_slots.begin(), 1, item); }", "item gets into Bag::_slots of bag"),
    ("put_with_hint_and_holder", bag(SLOTS) + "void Job(ptr<Bag> bag, ptr<Item> item) { item->SetParent(bag.get()); bag->_slots.emplace_hint(bag->_slots.begin(), 1, item); }", ""),
    ("replaced_at_found_place", bag(FREE_SLOTS) + "void Job(ptr<Bag> bag, ptr<Item> item) { *find_if(bag->_free, [](nptr<Item> other) { return !other; }) = item; }", "item gets into Bag::_free of bag"),
    ("replaced_at_found_place_with_holder", bag(FREE_SLOTS) + "void Job(ptr<Bag> bag, ptr<Item> item) { item->SetParent(bag.get()); *find_if(bag->_free, [](nptr<Item> other) { return !other; }) = item; }", ""),
    ("element_used", bag(PUT) + "void Job(ptr<Bag> bag) { bag->_items[0]->Use(); }", ""),
    ("read", bag() + "static int Count(const vector<ptr<Item>>& items) { return items.empty() ? 0 : 1; }\nint Job(ptr<Bag> bag) { return Count(bag->_items); }", ""),
    ("read_by_bindings", bag(PUT) + "void Job(ptr<Bag> bag) { for (auto& [id, item] : bag->_itemsMap) { item->Use(); } }", ""),
    ("exchanged", "template<typename T, typename U> T exchange(T& where, U value);\n" + bag() + "void Job(ptr<Bag> bag, ptr<Bag> other) { exchange(bag->_items, other->_items); }", "may change Bag::_items, and nothing tells how"),
    ("changed_one_of_two", bag("FO_LTA_PROVIDES_COVER vector<ptr<Item>> _best {};") + "void Job(ptr<Bag> bag, ptr<Item> item, bool best) { (best ? bag->_best : bag->_items).emplace_back(item); }", "may change Bag::_best or Bag::_items, and nothing tells which of them"),
    ("changed_in_constant_result", bag("const vector<ptr<Item>>& GetItems() const { return _items; }") + "void Job(ptr<Bag> bag, ptr<Item> item) { const_cast<vector<ptr<Item>>&>(bag->GetItems()).emplace_back(item); }", "nothing tells which list"),
    ("captured", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { auto put {[&goods = bag->_items, item]() { goods.emplace_back(item); }}; put(); }", "item gets into Bag::_items of bag"),
    ("address_kept", bag() + "class Room { public: void Keep(ptr<Bag> bag) { _list = &bag->_items; } vector<ptr<Item>>* _list {}; };", "no proof can follow what becomes of Bag::_items here"),
    ("returned_by_lambda", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { auto list {[&]() -> vector<ptr<Item>>& { return bag->_items; }}; list().emplace_back(item); }", "an element of a list is replaced through a reference"),
    ("address_in_first_value", "class Bag : public ServerEntity { public: void Put(ptr<Item> item) { _list->emplace_back(item); } FO_LTA_PROVIDES_COVER vector<ptr<Item>> _items {}; vector<ptr<Item>>* _list {&_items}; };", "no proof can follow what becomes of Bag::_items here"),
    ("holder_by_address", "void Job(ptr<Item> item) { auto drop {&ServerEntity::SetParent}; (item.get()->*drop)(" + NOBODY + "); }", "the address of ServerEntity::SetParent is taken"),
    ("holder_by_link", bag() + "void Job(ptr<Bag> bag, ptr<Item> item) { item->_parent.store(bag.get()); }", "_parent defines the holder, so only ServerEntity::SetParent may give it another value"),
    # Parts of an entity that have lists of their own
    ("part", CELLS + "void Job(ptr<Bag> bag, ptr<Item> item) { item->SetParent(bag.get()); bag->_hex.Items.emplace_back(item); }", ""),
    ("part_without_lock", CELLS.replace("FO_LTA_ENTITY_STORAGE ", "") + "void Job(ptr<Bag> bag, ptr<Item> item) { item->SetParent(bag.get()); bag->_hex.Items.emplace_back(item); }", "the mark of Items says nothing here"),
    ("part_copied", CELLS + "void Job(ptr<Bag> bag, ptr<Bag> other) { bag->_hex = other->_hex; }", "operator= may change all lists in a part of bag at once"),
    ("parts_copied", CELLS + "void Job(ptr<Bag> bag, ptr<Bag> other) { bag->_hexes = other->_hexes; }", "operator= may change all lists in a part of bag at once"),
    ("parts_exchanged", "template<typename T> void Fill(T& one, T& other);\n" + CELLS + "void Job(ptr<Bag> bag, ptr<Bag> other) { Fill(bag->_hex, other->_hex); }", "Fill may change all lists in a part of bag at once"),
    ("part_added", CELLS + "void Job(ptr<Bag> bag, ptr<Item> item) { auto& hex {bag->_hexes.emplace_back()}; item->SetParent(bag.get()); hex.Items.emplace_back(item); }", ""),
    ("part_added_with_lists", CELLS + "void Job(ptr<Bag> bag, const Hex& hex) { bag->_hexes.emplace_back(hex); }", "may change all lists in a part of bag at once"),
    ("part_in_bindings", CELLS + "void Job(ptr<Bag> bag, ptr<Item> item) { auto& [items, count] {bag->_hex}; items.emplace_back(item); }", "nothing tells which list"),
    ("parts_in_bindings", CELLS + "void Job(ptr<Bag> bag, ptr<Item> item) { for (auto& [items, count] : bag->_hexes) { items.emplace_back(item); } }", "nothing tells which list"),
    ("part_made_empty", HEX + "class Bag : public ServerEntity { public: explicit Bag(int count) : _hex {{}, count} { } Hex _hex; };", ""),
    ("part_made_with_list", HEX + "vector<ptr<Item>> Choose();\nclass Bag : public ServerEntity { public: Bag() : _hex {Choose(), 1} { } Hex _hex; };", "_hex may start with somebody in it"),
    ("part_made_elsewhere", HEX + "Hex Choose();\nclass Bag : public ServerEntity { public: Hex _hex {Choose()}; };", "_hex may start with somebody in it"),
    ("part_as_base", HEX + "vector<ptr<Item>> Choose();\nclass Bag : public ServerEntity, public Hex { public: Bag() : Hex {Choose(), 1} { } };", "Hex may start with somebody in it"),
    ("part_made_as_copy", HEX + "class Bag : public ServerEntity { public: explicit Bag(const Hex& hex) : _hex {hex} { } Hex _hex; };", "Hex may change all lists in a part of the receiver at once"),
    ("parts_made_empty", HEX + "class Bag : public ServerEntity { public: explicit Bag(int count) { _hexes.resize(count); } small_vector<Hex> _hexes {}; };", ""),
    ("parts_made_later", HEX + "class Bag : public ServerEntity { public: void Open(int count) { _hexes.resize(count); } small_vector<Hex> _hexes {}; };", "resize may change all lists in a part of the receiver at once"),
    ("parts_made_as_copy", HEX + "class Bag : public ServerEntity { public: explicit Bag(const small_vector<Hex>& hexes) : _hexes {hexes} { } small_vector<Hex> _hexes; };", "small_vector may change all lists in a part of the receiver at once"),
    ("parts_filled_when_made", HEX + "class Bag : public ServerEntity { public: explicit Bag(const small_vector<Hex>& hexes) { _hexes = hexes; } small_vector<Hex> _hexes {}; };", "operator= may change all lists in a part of the receiver at once"),
    ("part_names_its_entity", "class FO_LTA_ENTITY_STORAGE Hex { public: explicit Hex(ptr<ServerEntity> entity) : _entity {entity} { } FO_LTA_PROVIDES_COVER ptr<ServerEntity> _entity; };\nclass Bag : public ServerEntity { public: Bag() : _hex {this} { } Hex _hex; };", ""),
    ("part_names_another", "class FO_LTA_ENTITY_STORAGE Hex { public: explicit Hex(ptr<ServerEntity> entity) : _entity {entity} { } FO_LTA_PROVIDES_COVER ptr<ServerEntity> _entity; };\nclass Bag : public ServerEntity { public: explicit Bag(ptr<ServerEntity> other) : _hex {other} { } Hex _hex; };", "a part names the entity that it belongs to"),
    # Neighbours
    ("strangers", f"class Bag : public Critter {{ public: {MEET} }};\nvoid Job(ptr<Bag> bag, ptr<Critter> other) {{ bag->Meet(other); }}", "nothing shows that both have the same holder"),
    ("compared", f"class Bag : public Critter {{ public: {MEET} }};\n{MET_JOB}", ""),
    ("compared_without_holder", f"class Bag : public Critter {{ public: {MEET} }};\nvoid Job(ptr<Bag> bag, ptr<Critter> other) {{ if (bag->GetParent() == other->GetParent()) {{ bag->Meet(other); }} }}", "nothing shows that both have the same holder"),
    ("compared_by_id", f"class Bag : public Critter {{ public: {MEET} }};\nvoid Job(ptr<Bag> bag, ptr<Critter> other) {{ if (bag->GetMapId() == other->GetMapId()) {{ bag->Meet(other); }} }}", "nothing shows that both have the same holder"),
    ("met_on_one_side", "class Bag : public Critter { public: void Meet(ptr<Critter> other) { _friends.emplace_back(other); } };\n" + MET_JOB, "do not name each other in as many fields when"),
    ("met_with_risk", MET.format("Risk();", "void Risk();"), "Risk may throw while only one of other and the receiver names the other"),
    ("met_with_risk_in_library", MET.format("vector<int> notes; erase_at(notes, 1);", ""), "erase_at may throw while only one of other and the receiver"),
    ("met_with_risk_in_assignment", MET.format("Note one; Note two; one = two;", "struct Note { Note& operator=(const Note& other); };"), "operator= may throw while only one of other and the receiver"),
    ("met_with_risk_before", "void Risk();\nclass Bag : public Critter { public: void Meet(ptr<Critter> other) { Risk(); _friends.emplace_back(other); other->_friends.emplace_back(this); Risk(); } };\n" + MET_JOB, ""),
    ("met_with_promise", MET.format("Calm();", "void Calm() noexcept;"), ""),
    ("met_with_calm_callee", MET.format("Calm();", "static int Calm() { return 1; }"), ""),
    ("met_with_risk_in_callee", MET.format("Fill();", "void Risk();\nstatic void Count() { Risk(); }\nstatic void Fill() { Count(); }"), "Fill may throw while only one of other and the receiver"),
    ("met_with_guarded_callee", MET.format("Fill();", "void Risk();\nstatic void Fill() noexcept { Risk(); }"), ""),
    ("met_with_exception", MET.format("if (other->GetId() == 1) { throw 1; }", "").replace("GetId() == 1", "_friends.empty()"), "an exception leaves while only one of other and the receiver"),
    ("met_with_assert", MET.format("if (other->_friends.empty()) { try { throw 1; } catch (...) { report_and_exit(\"\"); } }", ""), ""),
    ("met_with_callback", MET.format("callback();", "").replace("Meet(ptr<Critter> other)", "Meet(ptr<Critter> other, FO_LTA_NO_SCRIPTS const function<void()>& callback)").replace("bag->Meet(other)", "bag->Meet(other, [] { })"), "a callback may throw while only one of"),
    ("met_with_lambda", MET.format("auto note {[&]() { Risk(); }}; note();", "void Risk();"), "Risk may throw while only one of"),
    ("met_with_calm_lambda", MET.format("auto note {[&]() { other->_friends.empty(); }}; note();", ""), ""),
    ("parted_with_risk", "void Risk();\nvoid Job(ptr<Critter> cr, ptr<Critter> other) { vec_remove_unique_value(cr->_friends, other); Risk(); vec_remove_unique_value(other->_friends, cr); }", "Risk may throw while only one of cr and other names the other since line 3"),
    ("met_on_one_path", "class Bag : public Critter { public: void Meet(ptr<Critter> other, bool both) { _friends.emplace_back(other); if (both) { other->_friends.emplace_back(this); } } };\n" + MET_JOB.replace("Meet(other)", "Meet(other, true)"), "do not name each other in as many fields when"),
    ("parted_on_one_side", "void Job(ptr<Critter> cr, ptr<Critter> other) { vec_remove_unique_value(cr->_friends, other); }", "do not name each other in as many fields when"),
    ("friends_left", DECK + "void Job(ptr<Bag> bag, ptr<Critter> cr) { bag->Drop(cr); }", "cr loses its holder, but Critter::_friends may still name others"),
    ("friends_asked", DECK + "void Job(ptr<Bag> bag, ptr<Critter> cr) { if (!cr->_friends.empty()) { return; } bag->Drop(cr); }", ""),
    ("friends_asserted", DECK + "void report_and_exit();\nvoid Job(ptr<Bag> bag, ptr<Critter> cr) { if (!cr->_friends.empty()) { report_and_exit(); } bag->Drop(cr); }", ""),
    ("friends_forgotten", DECK + f"void Job(ptr<Bag> bag, ptr<Critter> cr) {{ {PART} bag->Drop(cr); }}", ""),
    ("friends_forgotten_at_once", DECK + "void Job(ptr<Bag> bag, ptr<Critter> cr) { cr->_friends.clear(); bag->Drop(cr); }", "cr forgets everybody in Critter::_friends, but they still name it"),
    ("friends_of_nobody", "class Bag : public ServerEntity { public: Bag() : _near {} { } FO_LTA_HOLDER_COVER vector<ptr<Critter>> _near; };", ""),
    ("friends_forgotten_too_late", DECK + f"void Job(ptr<Bag> bag, ptr<Critter> cr) {{ bag->Drop(cr); {PART} }}", "cr loses its holder, but Critter::_friends may still name others"),
    ("friends_met_again", DECK + f"void Job(ptr<Bag> bag, ptr<Critter> cr, ptr<Critter> other) {{ {PART} if (cr->GetParent() && cr->GetParent() == other->GetParent()) {{ cr->_friends.emplace_back(other); other->_friends.emplace_back(cr); }} bag->Drop(cr); }}", "cr loses its holder, but Critter::_friends may still name others"),
    ("compared_too_late", f"class Bag : public Critter {{ public: {MEET} }};\nvoid Job(ptr<Bag> bag, ptr<Critter> other) {{ bag->Meet(other); if (bag->GetParent() == other->GetParent()) {{ bag->Move(); }} }}", "nothing shows that both have the same holder"),
    ("compared_by_class", f"class Bag : public Critter {{ public: {MEET} }};\nvoid Job(ptr<Bag> bag, ptr<Critter> other) {{ if (bag->GetMap() == other->GetMap()) {{ bag->Meet(other); }} }}", "nothing shows that both have the same holder"),
    ("compared_by_known_class", f"class Bag : public Critter {{ public: {MEET} }};\nvoid Job(ptr<Bag> bag, ptr<Critter> other) {{ if (bag->GetMap() && bag->GetMap() == other->GetMap()) {{ bag->Meet(other); }} }}", ""),
    ("parted_with_scripts", "class Room { public: FO_LTA_RUNS_SCRIPTS void Fire() noexcept; };\nvoid Job(ptr<Critter> cr, ptr<Critter> other, Room& room) { vec_remove_unique_value(cr->_friends, other); room.Fire(); vec_remove_unique_value(other->_friends, cr); }", "Fire may run scripts while only one of cr and other names the other"),
    ("parted_after_scripts", "class Room { public: FO_LTA_RUNS_SCRIPTS void Fire() noexcept; };\nvoid Job(ptr<Critter> cr, ptr<Critter> other, Room& room) { room.Fire(); vec_remove_unique_value(cr->_friends, other); vec_remove_unique_value(other->_friends, cr); }", ""),
    ("parted_with_wait", "static void Leave(ScopedSyncContext& locks) noexcept { locks.GetContext().YieldLocks(); }\nvoid Job(ptr<Critter> cr, ptr<Critter> other, ScopedSyncContext& locks) { vec_remove_unique_value(cr->_friends, other); Leave(locks); vec_remove_unique_value(other->_friends, cr); }", "Leave waits for locks while only one of cr and other names the other"),
    ("parted_in_mirrored_lists", SEER + "void Job(ptr<Bag> cr, ptr<Bag> other) { vec_remove_unique_value(cr->_seen, other); vec_remove_unique_value(other->_seenBy, cr); }", ""),
    ("parted_in_other_lists", SEER + "void Job(ptr<Bag> cr, ptr<Bag> other) { vec_remove_unique_value(cr->_seen, other); vec_remove_unique_value(other->_seen, cr); }", "cr and other change Bag::_seen and Bag::_seen, but no function fills just these together"),
    ("parted_from_another", "void Job(ptr<Critter> cr, ptr<Critter> other, ptr<Critter> third) { vec_remove_unique_value(cr->_friends, other); other = third; vec_remove_unique_value(other->_friends, cr); }", "do not name each other in as many fields when"),
    # Fields that name the holder
    ("holder_field", "class Room : public ServerEntity { public: void Hang(ptr<Critter> place) { SetParent(place.get()); _place = place; } FO_LTA_HOLDER_COVER nptr<Critter> _place {}; };", ""),
    ("holder_field_alone", "class Room : public ServerEntity { public: void Hang(ptr<Critter> place) { _place = place; } FO_LTA_HOLDER_COVER nptr<Critter> _place {}; };", "Room::_place names the holder"),
    ("holder_field_forgotten", "class Room : public ServerEntity { public: void Hang(ptr<Critter> place) { SetParent(place.get()); _place = place; } FO_LTA_HOLDER_COVER nptr<Critter> _place {}; };\nvoid Job(ptr<Room> room, ptr<Critter> place) { room->SetParent(place.get()); }", "room gets a holder, but Room::_place does not name it"),
    ("holder_field_of_another", "class Room : public ServerEntity { public: void Hang(ptr<Critter> place) { SetParent(place.get()); _place = place; } FO_LTA_HOLDER_COVER nptr<Critter> _place {}; };\nvoid Job(ptr<Room> room, ptr<Room> other, ptr<Critter> place) { room->Hang(place); other->SetParent(place.get()); }", "other gets a holder, but Room::_place does not name it"),
    ("holder_field_without_name", "ptr<Critter> Find(int index);\nclass Room : public ServerEntity { public: void Hang() { SetParent(Find(1).get()); _place = Find(2); } FO_LTA_HOLDER_COVER nptr<Critter> _place {}; };",
     "Room::_place names the holder, but gets something that has no name here"),
    ("holder_field_other", "class Room : public ServerEntity { public: void Hang(ptr<Critter> place, ptr<Critter> other) { SetParent(other.get()); _place = place; } FO_LTA_HOLDER_COVER nptr<Critter> _place {}; };", "Room::_place names the holder"),
    ("holder_field_new", "class Room : public ServerEntity { public: explicit Room(ptr<Critter> place) { _place = place; } FO_LTA_HOLDER_COVER nptr<Critter> _place {}; };", "Room::_place names the holder"),
    ("holder_field_too_early", "class Room : public ServerEntity { public: void Hang(ptr<Critter> place) { _place = place; SetParent(place.get()); } FO_LTA_HOLDER_COVER nptr<Critter> _place {}; };", "Room::_place names the holder"),
    ("holder_field_empty", "class Room : public ServerEntity { public: void Leave() { _place = nullptr; } FO_LTA_HOLDER_COVER nptr<Critter> _place {}; };", "Room::_place names the holder"),
    ("holder_field_in_initializer", "class Room : public ServerEntity { public: explicit Room(ptr<Critter> place) : _place {place} { } FO_LTA_HOLDER_COVER nptr<Critter> _place {}; };", "Room::_place names the holder"),
    ("holder_field_in_initializer_nobody", "class Room : public ServerEntity { public: Room() : _place {nullptr} { } FO_LTA_HOLDER_COVER nptr<Critter> _place {}; };", ""),
    # One holder for life
    ("fixed_in_movable", "class Bag : public ServerEntity { public: FO_LTA_PROVIDES_COVER vector<ptr<Map>> _maps {}; };\nvoid Job(ptr<Bag> bag, ptr<Map> map) { map->SetParent(bag.get()); bag->_maps.emplace_back(map); }", "may go elsewhere itself"),
    ("fixed_left", YARD + "void Job(ptr<Bag> bag, ptr<Map> map) { vec_remove_unique_value(bag->_maps, map); map->SetParent(" + NOBODY + "); }", "with one holder for life"),
    ("fixed_ended", YARD + "void Job(ptr<Bag> bag, ptr<Map> map) { vec_remove_unique_value(bag->_maps, map); map->SetParent(" + NOBODY + "); map->MarkAsDestroyed(); }", ""),
    ("fixed_ended_on_one_path", YARD + "void Job(ptr<Bag> bag, ptr<Map> map, bool ends) { vec_remove_unique_value(bag->_maps, map); map->SetParent(" + NOBODY + "); if (ends) { map->MarkAsDestroyed(); } }", "map may be of a class with one holder for life, but loses it and need not end"),
    ("fixed_ended_in_callee", YARD + "static void Finish(ptr<Map> map) { map->MarkAsDestroyed(); }\nvoid Job(ptr<Bag> bag, ptr<Map> map) { vec_remove_unique_value(bag->_maps, map); map->SetParent(" + NOBODY + "); Finish(map); }", ""),
    ("fixed_ended_another", YARD + "void Job(ptr<Bag> bag, ptr<Map> map, ptr<Map> next) { vec_remove_unique_value(bag->_maps, map); map->SetParent(" + NOBODY + "); map = next; if (map->GetParent()) { return; } map->MarkAsDestroyed(); }", "map may be of a class with one holder for life, but loses it and need not end"),
    ("fixed_by_base", "class FO_LTA_FIXED_HOLDER Room : public ServerEntity { };\nclass Bag : public Room { };\nvoid Job(ptr<Bag> bag, ptr<Critter> cr) { bag->SetParent(cr.get()); }", "may go elsewhere itself"),
    ("fixed_as_base", "class Room : public ServerEntity { };\nclass FO_LTA_FIXED_HOLDER Bag : public Room { };\nstatic void Hang(ptr<Room> any, ptr<Critter> cr) { any->SetParent(cr.get()); }\nvoid Job(ptr<Bag> bag, ptr<Critter> cr) { Hang(bag.get(), cr); }", "may go elsewhere itself"),
    ("fixed_in_derived", YARD + "class Room : public Bag { };\nvoid Job(ptr<Room> room, ptr<Map> map) { map->SetParent(room.get()); room->_maps.emplace_back(map); }", ""),
    # Scripts below a ban leave everybody with the same holder, but a method that asks nobody may put somebody into a list
    ("met_below_ban", SEER + "FO_SCRIPT_API void Fill(ptr<Bag> self, ptr<Bag> other) { self->Meet(other); }\n" + f"void Job(ptr<Bag> bag) {{ {ALONE} {BANNED} {LOSE.replace('item', 'bag')} }}", SEEN_AGAIN),
    ("met_below_ban_in_callee", SEER + "FO_SCRIPT_API void Fill(ptr<Bag> self, ptr<Bag> other) { self->Meet(other); }\n" + f"static void Calm() {BANNED}\nvoid Job(ptr<Bag> bag) {{ {ALONE} Calm(); {LOSE.replace('item', 'bag')} }}", SEEN_AGAIN),
    ("met_below_ban_by_callback", SEER + "void Fill(ptr<Bag> bag, ptr<Bag> other) { Post([bag, other]() FO_DEFERRED { bag->Meet(other); }); }\n" + f"void Job(ptr<Bag> bag) {{ {ALONE} {BANNED} {LOSE.replace('item', 'bag')} }}", SEEN_AGAIN),
    ("met_below_ban_by_nobody", SEER + f"void Job(ptr<Bag> bag) {{ {ALONE} {BANNED} {LOSE.replace('item', 'bag')} }}", ""),
    ("met_after_question_about_ban", SEER + "FO_SCRIPT_API void Fill(ptr<Bag> self, ptr<Bag> other) { WorldChangeBan::VerifyInactive(); self->Meet(other); }\n" + f"void Job(ptr<Bag> bag) {{ {ALONE} {BANNED} {LOSE.replace('item', 'bag')} }}", ""),
    ("met_below_ban_but_asked_again", SEER + "FO_SCRIPT_API void Fill(ptr<Bag> self, ptr<Bag> other) { self->Meet(other); }\n" + f"void Job(ptr<Bag> bag) {{ {BANNED} {ALONE} {LOSE.replace('item', 'bag')} }}", ""),
    ("met_with_scripts_below_ban", MET.format("Calm();", f"static void Calm() noexcept {BANNED}"), "Calm may run scripts while only one of other and the receiver names the other"),
    ("put_below_ban", bag(PUT, "FO_LTA_PROVIDES_COVER vector<ptr<Item>> _best {}; void Praise(ptr<Item> item) { if (item->GetParent() == this) { _best.emplace_back(item); } }")
     + "FO_SCRIPT_API void Fill(ptr<Bag> self, ptr<Item> item) { self->Praise(item); }\n"
     + f"void Job(ptr<Bag> bag, ptr<Item> item) {{ {SAME} vec_remove_unique_value(bag->_best, item); {BANNED} bag->_itemsMap.erase(item->GetId()); {LOSE_ALL} }}", "item loses its holder, but is still in Bag::_best of it"),
    ("put_below_ban_into_places", HEXES + f"FO_SCRIPT_API void Fill(ptr<Bag> bag, ptr<Item> item) {{ {SAME} {ENTER_HEXES} }}\nvoid Job(ptr<Bag> bag, ptr<Item> item) {{ {SAME} {LEAVE_HEXES} {BANNED} {LOSE_ALL} }}",
     ("nothing shows that it has left all other places there", STILL)),
    ("put_in_the_middle_and_around", YARDS + "void Job(ptr<Bag> bag, ptr<Room> item, int spot) { item->SetParent(bag.get()); auto hex {bag->GetHex(spot, 0)}; vec_add_unique_value(hex->Items, item); bag->Enter(item, spot); item->SetSpot(spot); }", ""),
    # A name that leads to another entity by then, or to nobody
    ("left_by_iterator_that_goes_on", bag(PUT) + f"void Job(ptr<Bag> bag, ptr<Item> item, int id) {{ {SAME} auto it {{bag->_itemsMap.find(item->GetId())}}; it = bag->_itemsMap.find(id); bag->_itemsMap.erase(it); {LOSE_ALL} }}", "item loses its holder, but is still in Bag::_itemsMap of it"),
    ("held_by_cast", bag(PUT) + f"static void Hang(ptr<Item> item, ptr<ServerEntity> any) {{ item->SetParent(any.dyn_cast<Map>()); }}\nvoid Job(ptr<Bag> bag, ptr<Item> item) {{ {SAME} Hang(item, bag.get()); }}", "item loses its holder, but is still in Bag::_items, Bag::_itemsMap of it"),
    ("held_by_cast_with_name", bag(PUT) + f"void Job(ptr<Bag> bag, ptr<Item> item, ptr<ServerEntity> any) {{ {SAME} nptr<Map> map {{any.dyn_cast<Map>()}}; item->SetParent(map); }}", "item loses its holder, but is still in Bag::_items, Bag::_itemsMap of it"),
    ("held_by_cast_that_worked", bag(PUT) + f"void Job(ptr<Item> item, ptr<ServerEntity> any) {{ if (item->GetParent()) {{ return; }} nptr<Map> map {{any.dyn_cast<Map>()}}; if (!map) {{ return; }} item->SetParent(map); }}", ""),
    # Entities that point at each other
    ("linked", LINKED + f"void Job({CREW}) {{ {FREE} {JOIN} }}", ""),
    ("linked_unasked", LINKED + f"void Job({CREW}) {{ if (pilot->_ship.load()) {{ return; }} {JOIN} }}", "_pilot of ship gets another entity, but may still name one that names it back"),
    ("linked_after_scripts", LINKED + f"void Job({CREW}) {{ if (ship->_pilot.load()) {{ return; }} Scripts(); if (pilot->_ship.load()) {{ return; }} {JOIN} }}", "_pilot of ship gets another entity"),
    ("linked_asked_by_caller", LINKED + f"static void Board({CREW}) {{ {JOIN} }}\nvoid Job({CREW}) {{ {FREE} Board(pilot, ship); }}", ""),
    ("linked_asked_by_getter", LINKED.replace("_ship {};", "_ship {}; nptr<Ship> GetShip() const { return _ship.load(); }") + f"void Job({CREW}) {{ if (pilot->GetShip() || ship->_pilot.load()) {{ return; }} {JOIN} }}", ""),
    ("linked_one_way", LINKED + f"void Job({CREW}) {{ {FREE} pilot->_ship.store(ship.get()); }}", "pilot and ship do not name each other in as many fields when"),
    ("linked_by_caller", LINKED + f"static void Board({CREW}) {{ pilot->_ship.store(ship.get()); }}\nvoid Job({CREW}) {{ {FREE} Board(pilot, ship); ship->_pilot.store(pilot.get()); }}", ""),
    ("linked_by_caller_only", LINKED + f"static void Board({CREW}) {{ pilot->_ship.store(ship.get()); }}\nvoid Job({CREW}) {{ {FREE} Board(pilot, ship); }}", "pilot and ship do not name each other in as many fields when Job"),
    ("linked_on_one_path", LINKED + f"void Job({CREW}, bool both) {{ {FREE} pilot->_ship.store(ship.get()); if (both) {{ ship->_pilot.store(pilot.get()); }} }}", "pilot and ship do not name each other in as many fields when"),
    ("linked_on_one_path_of_callee", LINKED + f"static void Board({CREW}, bool really) {{ if (really) {{ pilot->_ship.store(ship.get()); }} }}\nvoid Job({CREW}) {{ {FREE} Board(pilot, ship, true); ship->_pilot.store(pilot.get()); }}", "pilot and ship do not name each other in as many fields when"),
    ("linked_in_some_overrides", LINKED + f"class Room {{ public: virtual void Join({CREW}) {{ pilot->_ship.store(ship.get()); }} }};\nclass Bag : public Room {{ public: void Join({CREW}) override {{ }} }};\nvoid Job(Room& room, {CREW}) {{ {FREE} room.Join(pilot, ship); ship->_pilot.store(pilot.get()); }}", "pilot and ship do not name each other in as many fields when"),
    ("linked_in_callback", LINKED + f"void Job({CREW}) {{ Post([pilot, ship]() FO_DEFERRED {{ if (pilot->_ship.load()) {{ return; }} pilot->_ship.store(ship.get()); }}); {FREE} ship->_pilot.store(pilot.get()); }}", "pilot and ship do not name each other in as many fields when"),
    ("linked_with_risk", LINKED + f"void Risk();\nvoid Job({CREW}) {{ {FREE} pilot->_ship.store(ship.get()); Risk(); ship->_pilot.store(pilot.get()); }}", "Risk may throw while only one of pilot and ship names the other"),
    ("linked_with_risk_after", LINKED + f"void Risk();\nvoid Job({CREW}) {{ Risk(); {FREE} {JOIN} Risk(); }}", ""),
    ("linked_by_risky_callee", LINKED + f"void Risk();\nstatic void Board({CREW}) {{ Risk(); pilot->_ship.store(ship.get()); }}\nvoid Job({CREW}) {{ {FREE} ship->_pilot.store(pilot.get()); Board(pilot, ship); }}", "Board may throw while only one of pilot and ship names the other"),
    ("linked_by_risky_callee_first", LINKED + f"void Risk();\nstatic void Board({CREW}) {{ Risk(); pilot->_ship.store(ship.get()); }}\nvoid Job({CREW}) {{ {FREE} Board(pilot, ship); ship->_pilot.store(pilot.get()); }}", ""),
    ("linked_with_risk_left_open", LINKED + f"void Risk();\nstatic void Board({CREW}) {{ pilot->_ship.store(ship.get()); Risk(); }}\nvoid Job({CREW}) {{ {FREE} Board(pilot, ship); ship->_pilot.store(pilot.get()); }}", "Risk may throw while only one of pilot and ship"),
    ("linked_with_another", LINKED + f"void Job({CREW}, ptr<Ship> other) {{ {FREE} if (other->_pilot.load()) {{ return; }} pilot->_ship.store(ship.get()); other->_pilot.store(pilot.get()); }}",
     ("pilot and ship do not name each other", "other and pilot do not name each other")),
    ("linked_with_the_next", LINKED + f"void Job({CREW}, ptr<Ship> next) {{ {FREE} pilot->_ship.store(ship.get()); ship = next; if (ship->_pilot.load()) {{ return; }} ship->_pilot.store(pilot.get()); }}", "pilot and ship do not name each other in as many fields when"),
    ("linked_twice", LINKED + f"static void Board({CREW}) {{ {JOIN} }}\nvoid Job({CREW}, ptr<Ship> other) {{ {FREE} if (other->_pilot.load()) {{ return; }} Board(pilot, ship); Board(pilot, other); }}",
     ("_ship of pilot gets another entity", "_pilot of other gets another entity")),
    ("linked_in_another_field", LINKED + f"static void Board({CREW}) {{ {FREE} {JOIN} }}\nvoid Job({CREW}) {{ if (pilot->_ship.load() || ship->_guest.load()) {{ return; }} pilot->_ship.store(ship.get()); ship->_guest.store(pilot.get()); }}",
     ("pilot and ship change _pilot and _ship, but no function fills just these together", "pilot and ship change _guest and _ship, but no function fills just these together")),
    ("linked_by_reference", LINKED + "void Job(ptr<Pilot> pilot) { atomic<Ship*>& link {pilot->_ship}; link.store(nullptr); }", "ask whom the link names, and change both"),
    ("unlinked", LINKED + f"void Job({CREW}) {{ {FREE} {JOIN} pilot->_ship.store(nullptr); ship->_pilot.store(nullptr); }}", ""),
    ("unlinked_after_question", LINKED + f"static void Board({CREW}) {{ {FREE} {JOIN} }}\nvoid Job(ptr<Pilot> pilot) {{ if (nptr<Ship> ship {{pilot->_ship.load()}}) {{ ship->_pilot.store(nullptr); pilot->_ship.store(nullptr); }} }}", ""),
    ("unlinked_after_comparison", LINKED.replace("_ship {};", "_ship {}; nptr<Ship> GetShip() const { return _ship.load(); }")
     + f"static void Board({CREW}) {{ {FREE} {JOIN} }}\nvoid Job({CREW}) {{ if (pilot->GetShip() == ship) {{ pilot->_ship.store(nullptr); ship->_pilot.store(nullptr); }} }}", ""),
    ("unlinked_in_callee", LINKED + f"static void Board({CREW}) {{ {FREE} {JOIN} }}\nstatic void Leave(ptr<Pilot> pilot, nptr<Ship> ship) {{ pilot->_ship.store(nullptr); ship->_pilot.store(nullptr); }}\nvoid Job(ptr<Pilot> pilot) {{ if (nptr<Ship> ship {{pilot->_ship.load()}}) {{ Leave(pilot, ship); }} }}", ""),
    ("unlinked_strangers", LINKED + f"static void Board({CREW}) {{ {FREE} {JOIN} }}\nvoid Job({CREW}) {{ pilot->_ship.store(nullptr); ship->_pilot.store(nullptr); }}",
     ("pilot and the former _ship do not name each other", "ship and the former _pilot do not name each other")),
    ("unlinked_after_scripts", LINKED + f"static void Board({CREW}) {{ {FREE} {JOIN} }}\nvoid Job(ptr<Pilot> pilot) {{ if (nptr<Ship> ship {{pilot->_ship.load()}}) {{ Scripts(); pilot->_ship.store(nullptr); ship->_pilot.store(nullptr); }} }}",
     ("pilot and the former _ship do not name each other", "ship and the former _pilot do not name each other")),
    ("unlinked_in_another_field", LINKED + f"static void Board({CREW}) {{ {FREE} {JOIN} }}\nvoid Job(ptr<Pilot> pilot) {{ if (nptr<Ship> ship {{pilot->_ship.load()}}) {{ pilot->_ship.store(nullptr); ship->_guest.store(nullptr); }} }}", "pilot and ship change _guest and _ship, but no function fills just these together"),
    # Functions that promise the holder
    ("promise", "class Bag : public ServerEntity { public: FO_LTA_HOLDER_COVER nptr<ServerEntity> GetOwner() const { return GetParent(); } };", ""),
    ("promise_argument", "FO_LTA_HOLDER_COVER nptr<ServerEntity> FindOwner(ptr<Item> item) { return item->GetParent(); }", ""),
    ("promise_broken", "class Bag : public ServerEntity { public: FO_LTA_HOLDER_COVER nptr<ServerEntity> GetOwner() const { return _other; } nptr<ServerEntity> _other {}; };", "is not known to be the holder"),
    ("promise_of_neighbour", "class Bag : public Critter { public: FO_LTA_HOLDER_COVER nptr<Critter> GetOwner() const { return _friends[0]; } };", "is not known to be the holder"),
    ("promise_about_argument_of_entity", "class Bag : public Critter { public: FO_LTA_HOLDER_COVER nptr<ServerEntity> GetOwner(ptr<Item> item) const { return item->GetParent(); } };", "is not known to be the holder"),
    ("promise_in_override", "class Bag : public Critter { public: FO_LTA_HOLDER_COVER virtual nptr<ServerEntity> GetOwner() const { return GetParent(); } };\nclass Room : public Bag { public: nptr<ServerEntity> GetOwner() const override { return _friends[0].get(); } };", "is not known to be the holder"),
    ("promise_of_interface", "class Bag : public Critter { public: FO_LTA_HOLDER_COVER virtual nptr<ServerEntity> GetOwner() const = 0; };\nclass Room : public Bag { public: nptr<ServerEntity> GetOwner() const override { return GetParent(); } };", ""),
    ("promise_about_argument_of_manager", "class Room { public: FO_LTA_HOLDER_COVER nptr<ServerEntity> GetOwner(ptr<Item> item) const { return item->GetParent(); } };", ""),
]


# Whatever has a variable of a base class may have an entity of any class that derives from it
GUESTS_HEADER = HEADER + DECK + ("class Guest : public Critter { public: FO_LTA_HOLDER_COVER vector<vector<ptr<Critter>>> _circles {}; "
                                       "FO_LTA_HOLDER_COVER unordered_map<int, ptr<Critter>> _near {}; FO_LTA_HOLDER_COVER unordered_map<ptr<Critter>, ptr<Critter>> _close {}; "
                                       "void Meet(ptr<Guest> other) { if (GetParent() && GetParent() == other->GetParent()) { _near.emplace(other->GetId(), other.get()); other->_near.emplace(GetId(), this); } } "
                                       "void Join(ptr<Guest> other) { if (GetParent() && GetParent() == other->GetParent()) { _close.emplace(other.get(), other.get()); other->_close.emplace(this, this); } } };\n")
ASKED = "!cr->_friends.empty() || !cr->_near.empty() || !cr->_close.empty()"
GUEST_CASES = [
    ("asked", f"void Job(ptr<Bag> bag, ptr<Guest> cr) {{ if ({ASKED} || !cr->_circles.empty()) {{ return; }} bag->Drop(cr.get()); }}", ""),
    ("asked_in_part", f"void Job(ptr<Bag> bag, ptr<Guest> cr) {{ if ({ASKED} || !cr->_circles[0].empty()) {{ return; }} bag->Drop(cr.get()); }}", "cr loses its holder, but Guest::_circles may still name others"),
    ("asked_as_base", "void Job(ptr<Bag> bag, ptr<Critter> cr) { if (!cr->_friends.empty()) { return; } bag->Drop(cr); }", "cr loses its holder, but Guest::_circles, Guest::_close, Guest::_near may still name others"),
    ("cleared_in_part", f"void Job(ptr<Bag> bag, ptr<Guest> cr) {{ if ({ASKED}) {{ return; }} cr->_circles[0].clear(); bag->Drop(cr.get()); }}", "cr loses its holder, but Guest::_circles may still name others"),
    ("parted_by_search", "void Job(ptr<Guest> cr, ptr<Guest> other) { auto it {cr->_near.find(other->GetId())}; cr->_near.erase(it); auto it2 {other->_near.find(cr->GetId())}; other->_near.erase(it2); }", ""),
    ("parted_by_algorithm", "void Job(ptr<Guest> cr, ptr<Guest> other) { auto it {find(cr->_close, other)}; cr->_close.erase(it); auto it2 {find(other->_close, cr)}; other->_close.erase(it2); }", ""),
]


def named(body: str, name: str) -> str:
    return re.sub(r"\b(Bag|Room|Hex|Pilot|Ship|_ship|_pilot|_guest|Fill|Count|Board|Choose|Hang|Find|FindOwner|Finish|Leave|Enter|Risk|Calm)\b", rf"\1_{name}", body)


@pytest.fixture(scope="module")
def holder_rows(tooling, tmp_path_factory) -> dict[str, list[dict[str, str]]]:  # noqa: F811
    cases = [(name, named(body, name), expected) for name, body, expected in CASES]
    return find_by_case(tmp_path_factory.mktemp("entity-holders"), cases, {"HolderListMismatch"}, HEADER, LIBRARY)


@pytest.mark.parametrize("name, expected", [(name, expected) for name, _body, expected in CASES], ids=[case[0] for case in CASES])
def test_holder_rule(holder_rows, name: str, expected: str | tuple[str, ...]) -> None:
    messages = [row["message"].replace(f"_{name}", "") for row in holder_rows[name]]
    texts = expected if isinstance(expected, tuple) else (expected,) if expected else ()

    assert len(messages) == len(texts) and all(any(text in message for message in messages) for text in texts), messages


@pytest.fixture(scope="module")
def guest_rows(tooling, tmp_path_factory) -> dict[str, list[dict[str, str]]]:  # noqa: F811
    return find_by_case(tmp_path_factory.mktemp("entity-guests"), GUEST_CASES, {"HolderListMismatch"}, GUESTS_HEADER)


@pytest.mark.parametrize("name, expected", [(name, expected) for name, _body, expected in GUEST_CASES], ids=[case[0] for case in GUEST_CASES])
def test_lists_of_derived_classes(guest_rows, name: str, expected: str) -> None:
    messages = [row["message"] for row in guest_rows[name]]

    if expected:
        assert any(expected in message for message in messages), messages
    else:
        assert messages == []


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, "-q"]))
