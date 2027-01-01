"""Proof that the lists of an entity say the truth about who belongs to it.

The lock proof takes what an entity keeps in a field marked ``FO_LTA_PROVIDES_COVER`` for covered by that entity, and what
is in a field marked ``FO_LTA_HOLDER_COVER`` for covered by the common holder.  At run time a lock covers an entity through
its holders, which ``SetParent`` alone defines, so both have to agree at every moment:

- the owner of a list is the holder of an entity before the entity gets into the list;
- an entity leaves every list that its holder has put it into before it loses the holder;
- neighbours are compared by their holders, and have one, before they learn of each other, and forget each other before one leaves;
- neighbours name each other in lists that mirror each other, as the functions that fill them show, so nobody else names an
  entity whose own lists are empty;
- nothing throws, runs scripts or waits for a lock between the two halves of a change that both sides make;
- an entity has no holder any more when it is destroyed, so the lists name only living ones;
- an entity of a class marked ``FO_LTA_FIXED_HOLDER``, or of one that derives from it, belongs to one of such a class and loses it
  only at the end of its life;
- entities that are locked together name each other;
- a part of an entity that names its entity names the right one.

Each body is followed path by path: what is certain at some point holds on every path that leads there, and scripts or a wait for
locks take all of it away.  Scripts below a ban leave every entity with its holder, but some of the functions that they may call
put entities into lists without asking the ban, such as the one that refreshes what a critter sees; the rule finds these lists by
itself, and what is known about them is gone as well.  What a function leaves open about ``this`` and its parameters goes on to
its callers.

A marked field is known by every name that it gets: a reference, a view, an iterator, or the result of a function that leads to it.
In any other place, such as a record, an argument that a function may write to, or a whole part that gets another value, nothing
tells what becomes of it.  So the rule allows the forms that it understands and reports all others.

A list that an owner has several of, such as the one in each cell of a map, may name an entity in several places.  A loop puts it
there and another one takes it away, which counts only if the source of both says the same: the same steps through the same places
around a point.  A property of the entity tells this point to the other loop, so it gets another value only while the entity is
in none of these places.  In each single place ``vec_remove_unique_value`` makes sure: it stops when the entity is not there.
"""

from __future__ import annotations

import re
from collections import defaultdict, deque
from dataclasses import dataclass, field, replace
from typing import Callable, Collection, Iterable, Iterator, Mapping

from native_source_audit.common import Finding
from native_source_audit.entity_lifetime_ast import CONTAINERS, FUNCTION_OBJECTS, HANDLES, MUTABLE, READ_ONLY, UNWATCHED, WRITTEN
from native_source_audit.entity_lifetime_bans import BanProof
from native_source_audit.entity_lifetime_flow import (
    ALGORITHM, CHECKED_CAST, ELEMENT_ACCESS, ENDS_PROCESS, OBJECTS, PASS_THROUGH, TAKING, THIS, Flow, Launch, Program, Protected, State, is_own_member, join, unwrap, walk,
)
from native_source_audit.entity_lifetime_locks import ENGINE, HOLDER, LIST_VIEWS, SYNC_CLASSES, TAKE_HOLDER, TAKE_MORE, TAKE_ONLY, TAKE_WORLD, AnalysisLimit
from native_source_audit.entity_lifetime_stirring import Stirring


LIST_MISMATCH = "HolderListMismatch"
# Sources of the fields that say who covers what is in them: whom an entity holds, its neighbours, who is locked together with it, and its holder
OWNERS, NEIGHBOURS, LINKS, NAMES = MARKS = "owner", "near", "link", "holder"
PARTS = "parts"  # The same for the first value of a field with parts that have such fields themselves
RESULT = -2  # Among the parts of an entity that a function deals with: the one that it returns
ITSELF = "itself"  # The same for a part of an entity that names this entity
ADDS = {"emplace", "emplace_back", "emplace_hint", "push_back", "insert", "insert_or_assign", "try_emplace", "vec_add_unique_value", "vec_safe_add_unique_value"}
TAKES = {"erase", "vec_remove_unique_value", "vec_safe_remove_unique_value"}
EMPTIES = {"clear", "reset"}
SETS = {"operator=", "store", "exchange"}
CHANGES = ADDS | TAKES | EMPTIES | SETS
ASKS = {"count", "contains"}
COMPARISONS = {"operator==", "operator!="}
GETTERS = PASS_THROUGH - TAKING | {"load"}  # To the whole of what a handle leads to
LEADS = GETTERS | ELEMENT_ACCESS | ADDS | TAKES | {  # To a part of the same list, also to the place where something has got in or out
    "find", "find_if", "begin", "end", "cbegin", "cend", "rbegin", "rend", "data", "lower_bound", "upper_bound", "equal_range", "operator++", "operator--", "operator+", "operator-", "operator|",
}
READS = LEADS | ASKS | {
    "empty", "size", "has_value", "reserve", "capacity", "shrink_to_fit", "to_vector", "copy_hold_ref", "vec_transform", "vec_filter", "vec_exists", "vec_sorted",
    "any_of", "all_of", "none_of", "count_if", "for_each", "sort",
}
# Functions of the library and of the smart pointers that never throw: a container without memory ends the process
CALM = READS | CHANGES | COMPARISONS | TAKING | HANDLES | CONTAINERS | LIST_VIEWS | {"operator()", "load", "fetch_add", "scoped_lock", "lock", "unlock"}
READING_ALGORITHM = re.compile(r"^_+(?:find|find_if|any_of|all_of|none_of|count|count_if|contains|for_each|sort|stable_sort)_fn$", re.IGNORECASE)  # Of std::ranges
COUNTING_ALGORITHM = re.compile(r"^_+(?:any_of|all_of|none_of|count|count_if|contains)_fn$", re.IGNORECASE)  # Those of them that return no place in the list
FIND_ALGORITHM = re.compile(r"^_+find_fn$", re.IGNORECASE)
MAY_LOSE = {CHECKED_CAST, "try_hold_ref"}  # Their result may be null although the handle that they get is not
NEVER_NULL = {"ptr", "refcount_ptr", "make_ptr", "take_not_null", "require_ptr", "require_refcount_ptr"}  # These end the process, or throw, instead of giving a null
COPIES = CONTAINERS - LIST_VIEWS - {"optional", "pair", "tuple", "variant", "subrange", "ref_view", "owning_view"}  # With elements of their own
HOLDER_CLASS, HOLDER_LINK = "ServerEntity", "_parent"  # The class that knows the holder of an entity, and its field for that
SET_HOLDER, LAST_HOLDER = f"{HOLDER_CLASS}::SetParent", f"{HOLDER_CLASS}::~{HOLDER_CLASS}"  # Who alone gives an entity another one, and who lets the last one go
PAIR = ("first", "second")
MAX_READINGS = 64  # Of one function; every reading but the last has brought something new from its callees
# An entity has this holder, has the same one as another or none like it, is not in a list of an owner, has nobody in a list; a variable is not null
HELD, MATES, LEFT, EMPTY, THERE = "held", "mates", "left", "empty", "there"
KEPT, FREE = "kept", "free"  # An entity has a holder, whoever it is, or none
SOUGHT = "sought"  # An iterator is the answer of a list, or of these places, to a search
JOINED, GONE = "joined", "gone"  # A link of an entity names another one, an entity is destroyed
ABOUT_HOLDERS = (HELD, MATES, KEPT)
PLACES = {HELD: (1, 2), MATES: (1, 2), JOINED: (1, 3), LEFT: (1, 3), SOUGHT: (1, 3)}  # Where a fact has entities; all others have one behind their kind
HOLDER_CHANGES = {"SetParent", "SetEntityLock", "MarkAsDestroyed"}  # Functions that the rules know by their names
END_OF_WORLD = "EntityManager::DestroyAllEntities"  # Forgets every registry and ends whatever was there, so no list is left to say anything wrong
# After the name of a list that an owner has several of: an entity is in one of them, or in all those that a loop goes through, which the number of its source,
# the properties of the entity in it and the point in the middle tell, such as ``Field::Critters[]0(Multihex)(Hex)``
PLACE = "[]"
POINT = re.compile(r"\(#(\d+)\)")  # In such a name: a parameter that is the point in the middle
TOLD = re.compile(r"\([^()#@]+\)")  # A property of the entity
OPEN = re.compile(r"\((?:#\d+|[^()]*@[^()]*)\)|\($")  # A point that only this function knows, or one that is missing in the name
OTHER_PLACES = "+"  # What an entity must be ready for: it gets into other places; or it loses its holder (nothing), or a property changes that tells its places
CHANGE_IN_LOOP = re.compile(r"\bvec_(?:safe_)?(?:add|remove)_unique_value\(")
LEAVES_LOOP = re.compile(r"\b(?:break|return|goto|throw)\b")
REMEMBERS_PLACE = re.compile(r"\)*\s*\{?[^{}]*?\b(\w+)\.(?:push_back|emplace_back)\(((?:[^()]|\([^()]*\))*)\);")  # Behind a change, in the same block
ASKS_PROPERTY = re.compile(r"@->(?:Get|Has|Is)(\w+)\(\)")
ACCESSOR = re.compile(r"(Get|Has|Set)(\w+)")
SETTER = re.compile(r"@F@Set(\w+)#")  # In the Clang name of a function
ANYONE = "*"
FARTHEST = 4  # A loop may change one side of a pair any number of times, and so many are already wrong
BEFORE = " before"  # After the name of an entity whose variable has got another one since then
FORMER = "the former "  # Before the name of a link: whom it has named until now, as long as nothing tells who that is
Slot = str | int  # ``this``, the index of a parameter, or the name of a variable that only the function itself knows
Sure = frozenset[tuple]
Changes = frozenset[tuple[bool, str, int]]  # Lists and links of the first of two entities, or of the other one, with how many times more often they name its partner
Given = tuple[Slot, str, str, bool]  # A list to which the result of a function leads: whose it is, its name, whom it has and whether it is all of it


@dataclass(frozen=True)
class Place:
    """A marked field of an entity that a value is, or leads into."""

    owner: str | None
    name: str
    source: str
    is_whole: bool = False  # All that the entity has there, not a part of it or one of many lists of the same name
    is_one: bool = True  # Not one of several fields, where nothing tells which
    line: int = field(default=0, compare=False)


UNCHANGED: frozenset[Changes] = frozenset({frozenset()})


@dataclass(frozen=True)
class HolderState(State):
    """What is certain on one path, by the names that the function has for the entities."""

    sure: Sure = frozenset()
    clear: Mapping[tuple[str, str], frozenset[str]] = field(default_factory=dict)  # Entities that were in no list of an owner, with the lists that somebody has got into since then
    strewn: frozenset[tuple[str, str, str, int]] = frozenset()  # Entities in places around a point that no property of them tells yet, with the owner
    owed: Mapping[tuple[str, str], frozenset[Changes]] = field(default_factory=dict)  # What two entities have changed about each other, for every way to this point
    loose: frozenset[tuple[str, int]] = frozenset()  # Entities that had to keep their holder for life, have lost it on some way to this point and are still there
    turned: str = ""  # What has run scripts since the function started

    def with_sure(self, facts: Iterable[tuple]) -> HolderState:
        """Add what is certain; an entity without a name here is nobody, because two of them need not be the same one."""

        sure = self.sure.union(item for item in facts if None not in item)
        return replace(self, sure=sure, loose=frozenset(item for item in self.loose if (GONE, item[0], "") not in sure))

    def without(self, *kinds: str, lists: Collection[str] = ()) -> HolderState:
        """Forget all facts of some kinds, or those about lists that have got somebody: one entity may have several names."""

        named = {*lists, *(told for name in lists for told in TOLD.findall(name))}
        return replace(
            self, facts={}, sure=frozenset(item for item in self.sure if item[0] not in kinds and item[2] not in named and list_of(item[2]) not in lists),
            clear={pair: names | named for pair, names in self.clear.items()} if named else self.clear,
        )

    def is_out(self, entity: str, name: str, owner: str) -> bool:
        """Whether an entity is certainly not in a list of an owner, or not in these places."""

        return (
            not self.sure.isdisjoint({(FREE, entity, ""), (EMPTY, owner, list_of(name)), (LEFT, entity, name, owner), (LEFT, entity, name, ANYONE), *((LEFT, entity, told, ANYONE) for told in TOLD.findall(name))})
            or {name, list_of(name)}.isdisjoint(self.clear.get((entity, owner), (name,)))
        )

    def forgotten(self, root: str) -> State:
        state = super().forgotten(root)
        owed: dict[tuple[str, str], frozenset[Changes]] = {}

        # What an entity has left undone stays so, and nobody can make up for it under the same name
        for pair, cases in state.owed.items():
            if root not in pair or cases != UNCHANGED:
                pair = tuple(name + BEFORE if name == root else name for name in pair)
                owed[pair] = owed.get(pair, frozenset()) | cases

        # Places around the old value of a variable keep a name that nothing leads to any more
        return replace(
            state, owed=owed, loose=frozenset((name + BEFORE if name == root else name, line) for name, line in state.loose),
            sure=frozenset(item for item in state.sure if root not in item[1:] and f"({root})" not in item[2]),
            clear={pair: names for pair, names in state.clear.items() if root not in pair},
            strewn=frozenset((*(item + BEFORE if item == root else item.replace(f"({root})", f"({root}{BEFORE})") for item in places), line) for *places, line in state.strewn),
            facts={name: sides for name, sides in state.facts.items() if not any(root in item[1:] for side in sides for item in side)},
        )

    def suspected(self, _roots: Iterable[str], launch: Launch) -> State:
        kept = frozenset(item for item in self.sure if item[0] in (THERE, GONE))
        return replace(self, facts={}, sure=kept, clear={}, turned=self.turned or launch.name)

    def merged(self, other: State) -> State:
        owed = {pair: self.owed.get(pair, UNCHANGED) | other.owed.get(pair, UNCHANGED) for pair in {*self.owed, *other.owed}}
        sure = self.sure & other.sure | {item for side, rest in ((self, other), (other, self)) for item in side.sure - rest.sure if rest.implies(item)}
        return replace(
            super().merged(other), sure=sure, clear={pair: names | other.clear[pair] for pair, names in self.clear.items() if pair in other.clear},
            strewn=self.strewn | other.strewn, turned=self.turned or other.turned, owed=owed, loose=self.loose | other.loose,
        )

    def implies(self, fact: tuple) -> bool:
        """Whether a fact is certain here for another reason: nobody is in an empty list, and it has only entities of whatever holder."""

        return self.is_out(*fact[1:]) if fact[0] == LEFT else fact[0] == HELD and (HELD, fact[1], ANYONE) in self.sure


@dataclass
class Facts:
    """What a function and its callees do with entities, by the slots of the function."""

    # Left open, with the lines: only a caller can have settled it before the call
    joins: dict[tuple, dict[str, int]] = field(default_factory=lambda: defaultdict(dict))  # Entity and owner that may not be its holder, with the lists
    meets: dict[tuple, dict[str, int]] = field(default_factory=lambda: defaultdict(dict))  # The same for lists of neighbours
    stays: dict[tuple[str, Slot], dict[str, int]] = field(default_factory=lambda: defaultdict(dict))  # What happens to entities that may still be in these lists and places
    unsure: dict[tuple[Slot, Slot], dict[str, int]] = field(default_factory=lambda: defaultdict(dict))  # Entity and owner whose lists it has left by then, but who may not be its holder
    loose: dict[Slot, int] = field(default_factory=dict)  # Entities that had to keep their holder for life, have lost it and may still be there
    refilled: dict[Slot, dict[str, int]] = field(default_factory=lambda: defaultdict(dict))  # Entities with links that get somebody and may still name another one
    parted: dict[Slot, dict[str, int]] = field(default_factory=lambda: defaultdict(dict))  # Entities that lose their holder while these lists may name others
    held: dict[Slot, int] = field(default_factory=dict)  # Entities that are destroyed while they may have a holder
    itself: dict[tuple, dict[str, int]] = field(default_factory=lambda: defaultdict(dict))  # Entities that a part names, and the one that has the part, with the fields
    dropped: dict[Slot, dict[str, int]] = field(default_factory=lambda: defaultdict(dict))  # Entities whose lists of neighbours are cleared at once
    uneven: dict[tuple, dict[Changes, int]] = field(default_factory=lambda: defaultdict(dict))  # Two that may not name each other when the function ends, with what each way has changed
    mirrors: dict[tuple, int] = field(default_factory=dict)  # Two with the lists and links that both have changed, and whether they have got each other
    # What may happen on some path
    strewn: dict[tuple[Slot, str, Slot], int] = field(default_factory=dict)  # Entities in places around a point that no property tells yet, with the places and the owner
    named: dict[Slot, set[str]] = field(default_factory=lambda: defaultdict(set))  # Entities with their fields for the holder that get one
    grown: set[str] = field(default_factory=set)  # Lists that get somebody, whoever it is, and links that change
    tells: set[str] = field(default_factory=set)  # Properties of entities that get another value
    given: set[tuple] = field(default_factory=set)  # Entity and the holder it is given, where a null one would leave it without any
    frees: bool = False  # Whether any entity loses its holder
    holds: bool = False  # Whether any entity gets one
    # What is certain afterwards, by the answer of the function
    sure: tuple[Sure, Sure] = (frozenset(), frozenset())
    clear: dict[tuple[Slot, Slot], frozenset[str]] = field(default_factory=dict)  # The same by any answer: entity and owner with the lists that it may have got into
    gives: set[Given | None] = field(default_factory=set)  # What each result that is not null leads to; nothing where it is something else
    holders: set[bool] = field(default_factory=set)  # Whether it is the holder whatever its class, so that a null one tells that there is none


NO_FACTS = Facts()


@dataclass
class Round:
    """A loop whose code is read, or a call that may run a lambda any number of times."""

    node: tuple
    state: HolderState  # What is certain before the first pass
    left: set[tuple[str, str, str]] = field(default_factory=set)  # Entities with the places that the loop takes them out of, and the owner
    freed: set[str] = field(default_factory=set)  # Lists of the function whose elements lose their holder one by one


def holder_findings(program: Program) -> list[Finding]:
    return HolderProof(program).findings()


class HolderProof:
    def __init__(self, program: Program) -> None:
        self.program = program
        self.locks = program.locks
        self.facts: dict[str, Facts] = {}
        self.strange: dict[str, dict[int, str]] = {}  # Lines that change a list in a way nobody follows
        self.holder_fields: dict[str, tuple[str, ...]] = {}  # Fields that name the holder of their own entity, with its class
        self.divided: set[str] = set()  # Lists that an owner has several of, so that an entity may be in several places
        self.members: set[tuple[str, tuple[str, ...], tuple[str, ...]]] = set()  # Lists and places with the classes of those who get into them and of their holders
        self.ways: dict[str, int] = {}  # What the source of loops says that go through places, each with its number
        self.movers: set[str] = set()  # Functions that ask for these: whoever they move has to be out of all of them
        self.properties = {match[1] for match in map(SETTER.search, {*program.declarations, *program.callees}) if match is not None}  # What an entity may have that a call with this name changes
        self._absences: dict[tuple[str, str], bool] = {}
        self.mirrors: dict[str, set[frozenset[frozenset[str]]]] = defaultdict(set)  # Lists of neighbours with all pairs of lists in which they get somebody
        self.lineages: set[tuple[str, ...]] = set()  # Classes whose entities get a holder somewhere, each with all that it derives from
        self.near = {function["lineage"]: frozenset(function["near_this"]) for function in program.functions.values()}  # Classes with their lists of neighbours
        self.near.update({unit.lineages[name]: frozenset(lists) for unit in program.units.values() for name, lists in unit.near.items() if name in unit.lineages})
        self.fixed = {function["lineage"] for function in program.functions.values() if function["fixed_this"]}  # Classes whose entities have one holder for life
        self.fixed.update(unit.lineages[name] for unit in program.units.values() for name in unit.fixed if name in unit.lineages)
        self.stirring = Stirring(program)
        self.bodies = {usr: Body(self, program.functions[usr]) for usr in self.locks.needs}
        # Lists that scripts may fill although a ban stands around them, whatever place in them it is
        self.filled = frozenset(name for usr, node in BanProof(program).reached_below_bans() for name in self.bodies[usr].filled_by(node))
        self.throwing = self._find_throwing()
        self._readings: dict[str, int] = defaultdict(int)
        known = 0, len(self.divided)
        self._settle(self.bodies)

        # Which lists there are to leave is known only when all functions have told what they fill
        while known != (len(self.members), len(self.divided)):
            if known[1] != len(self.divided):
                self.members.clear()

            known = len(self.members), len(self.divided)
            self._settle(self.movers)

        for usr, body in self.bodies.items():
            self.strange[usr] = {**body.review(), **self.strange[usr]}

    def _settle(self, functions: Iterable[str]) -> None:
        """Read functions, and their callers again as long as that brings something new."""

        queue = deque(functions)
        waiting = set(queue)

        while queue:
            usr = queue.popleft()
            waiting.discard(usr)
            self._readings[usr] += 1
            before = self.facts.get(usr)
            self.facts[usr], self.strange[usr] = self.bodies[usr].read()

            if self._readings[usr] > MAX_READINGS:
                raise AnalysisLimit(f"The holders of {self.program.functions[usr]['name']} do not settle after {MAX_READINGS} readings")
            if self.facts[usr] != before:
                for caller in self.locks.callers(usr):
                    if caller not in waiting:
                        waiting.add(caller)
                        queue.append(caller)

    def _find_throwing(self) -> set[str]:
        """Functions that an exception may leave."""

        self.throwing = set()
        queue = deque(self.bodies)

        while queue:
            usr = queue.popleft()

            if usr not in self.throwing and self.bodies[usr].may_be_left():
                self.throwing.add(usr)
                queue.extend(self.locks.callers(usr))

        return self.throwing

    def may_throw(self, node: tuple) -> bool:
        """Whether a call may end with an exception."""

        callee, bodies = self.program.callees.get(node[1], {}), self.locks.bodies(node[1])

        if not callee.get("throws", True) or node[2] == ENDS_PROCESS:
            return False
        if bodies:
            return any(body in self.throwing for body in bodies)

        return node[2] not in CALM or node[3] in FUNCTION_OBJECTS or callee.get("owner") == "audited"

    def known(self, usr: str) -> list[Facts]:
        """The facts of every body that a call may run."""

        return [self.facts[body] for body in self.locks.bodies(usr) if self.facts.get(body, NO_FACTS) != NO_FACTS]

    def returns_holder(self, usr: str) -> bool:
        """Whether a call returns the holder of its entity and nothing in place of it, such as null for one of another class."""

        bodies = self.locks.bodies(usr)
        return bool(bodies) and all(self.facts.get(body, NO_FACTS).holders == {True} for body in bodies)

    def neighbours_of(self, lineage: tuple[str, ...]) -> set[str]:
        """Lists of neighbours that an entity of this class has, or may have because it is of a class that derives from it."""

        return {name for other, lists in self.near.items() if not lineage or lineage[0] in other for name in lists}

    def places_of(self, lineage: tuple[str, ...]) -> set[str]:
        """Lists, and places in those that an owner has several of, which an entity of this class may be in."""

        return {name for name, member, _owner in self.members if may_be_of(lineage, [member])}

    def may_have(self, lineage: tuple[str, ...], name: str) -> bool:
        """Whether an owner of this class may have somebody in a list; about one that nobody is known to be in nothing is told."""

        owners = [owner for item, _member, owner in self.members if item == name]
        return not owners or may_be_of(lineage, owners)

    def tells_absence(self, usr: str, name: str, parent: str) -> bool:
        """Whether a question like ``HasPlaces`` only asks whether the field is empty that ``GetPlaces`` alone returns."""

        if (parent, name) not in self._absences:
            bodies = [self.program.functions[body]["body"] for body in self.locks.bodies(usr)]
            getters = [function["body"] for function in self.program.functions.values() if function["name"] == f"{parent}::Get{name}"]
            fields = [{node[1] for node in walk(body) if node[0] == "member" and node[2] == ("var", THIS)} for body in (*bodies, *getters)]
            self._absences[parent, name] = bool(bodies and getters) and all(map(is_plain_question, bodies)) and all(fields) and len(set().union(*fields)) == 1

        return self._absences[parent, name]

    def is_top(self, usr: str) -> bool:
        """Whether nobody whom the analysis sees could settle what the function leaves open."""

        return self.program.functions[usr]["export"] or usr in self.program.taken or not self.locks.is_called(usr)

    def findings(self) -> list[Finding]:
        for facts in self.facts.values():
            for _pair, lists, is_new in facts.mirrors:
                for name in frozenset().union(*lists) if is_new else ():
                    self.mirrors[name].add(lists)

        result = [*self._mark_findings(), *self._address_findings()]

        for usr, facts in self.facts.items():
            function = self.program.functions[usr]
            found = [*((line, text, "") for line, text in self.strange[usr].items()), *self._open_questions(usr, facts), *self._changed_sides(usr, facts)]

            if not function["world_locked"] or function["name"] != END_OF_WORLD:
                found.extend(self._losses(usr, facts))

            result.extend(Finding(function["path"], line, "error", LIST_MISMATCH, f"{function['name']}: {text}{self._origin(usr, line, table)}") for line, text, table in found)

        return list(dict.fromkeys(result))

    def _origin(self, usr: str, line: int, table: str) -> str:
        """The callee that does what a finding is about, when its line is that of a call that only brings the question here, with the way to it."""

        found, seen, way = "", {usr}, []

        while table:
            called = (body for node in self.bodies[usr].calls_at(line) for body in self.locks.bodies(node[1]))
            usr = next((body for body in called if body not in seen and getattr(self.facts[body], table)), "")

            if not usr:
                break

            line = min(item if isinstance(item, int) else min(item.values()) for item in getattr(self.facts[usr], table).values())
            function = self.program.functions[usr]
            through = f", reached through {' -> '.join(way)}" if way else ""
            found = f"; that happens in {function['name']} at {function['path'].rsplit('/', 1)[-1]}:{line}{through}"
            way.append(function["name"])
            seen.add(usr)

        return found

    def _open_questions(self, usr: str, facts: Facts) -> Iterator[tuple[int, str, str]]:
        """Whoever gets into a list, or ends, although nobody has settled who its holder is; with the table of facts that says so."""

        for (entity, owner), lists in facts.joins.items():
            if self._ends_here(usr, entity, owner):
                for item in sorted(lists.keys() & self.holder_fields.keys()):
                    yield lists[item], f"{item} names the holder of {self._name(usr, entity)}, so SetParent has to get the same value first", "joins"
                if lists.keys() - self.holder_fields.keys():
                    names = show(lists.keys() - self.holder_fields.keys())
                    yield next(iter(lists.values())), f"{self._name(usr, entity)} gets into {names} of {self._name(usr, owner)}, which is not known to be its holder; call SetParent or compare the holders first", "joins"

        for (entity, other), lists in facts.meets.items():
            # Both sides usually learn of each other, and one question settles both
            if self._ends_here(usr, entity, other) and (str(entity) <= str(other) or (other, entity) not in facts.meets):
                yield next(iter(lists.values())), f"{self._name(usr, entity)} gets into {show(lists)} of {self._name(usr, other)}, and nothing shows that both have the same holder; compare them first, and ask that there is one", "meets"

        for (entity, name, owner), line in facts.strewn.items():
            if "@" in name or self._ends_here(usr, entity, owner):
                yield line, f"{self._name(usr, entity)} gets into {show([name])} around a point that nothing tells to the loop which takes it out; give this very point to a property of it afterwards", "strewn"

        for (entity, owner), names in facts.itself.items():
            if self._ends_here(usr, entity, owner):
                for item, line in names.items():
                    yield line, f"{item} gets {self._name(usr, entity)}, but a part names the entity that it belongs to; give it that very one", "itself"

        for entity, links in facts.refilled.items():
            if self._ends_here(usr, entity):
                for item, line in links.items():
                    yield line, f"{item} of {self._name(usr, entity)} gets another entity, but may still name one that names it back; ask whether it is null first", "refilled"

        for entity, line in facts.held.items():
            if self._ends_here(usr, entity):
                yield line, f"{self._name(usr, entity)} is destroyed, but may still have a holder whose lists name it; call SetParent or ask for the holder first", "held"

    def _changed_sides(self, usr: str, facts: Facts) -> Iterator[tuple[int, str, str]]:
        """Neighbours, and entities that are linked, of which only one names the other afterwards."""

        name = self.program.functions[usr]["name"]

        for pair, ways in facts.uneven.items():
            former = [slot for slot in pair if is_former(slot)]

            if self._ends_here(usr, *(slot for slot in pair if slot not in former)):
                both = " and ".join(self._name(usr, slot) for slot in pair)
                yield min(ways.values()), f"{both} do not name each other in as many fields when {name} ends, so one may still name the other; {'ask whom the link names, and ' if former else ''}change both", "uneven"

        for ((entity, other), lists, _is_new), line in facts.mirrors.items():
            # Whoever fills the lists shows which ones mirror each other
            if any(self.mirrors[item] != {lists} for item in frozenset().union(*lists)):
                names = " and ".join(sorted(map(show, lists)) * (3 - len(lists)))
                reason = "no function fills just these together, or another one pairs them in another way"
                yield line, f"{self._name(usr, entity)} and {self._name(usr, other)} change {names}, but {reason}; change the same fields of both everywhere", "mirrors"

    def _losses(self, usr: str, facts: Facts) -> Iterator[tuple[int, str, str]]:
        """Whoever loses its holder, although a list may still name it, or one of its lists somebody else."""

        for entity, lists in facts.dropped.items():
            if self._ends_here(usr, entity):
                yield next(iter(lists.values())), f"{self._name(usr, entity)} forgets everybody in {show(lists)}, but they still name it; take them out one by one on both sides", "dropped"

        for entity, lists in facts.parted.items():
            if lists and self._ends_here(usr, entity):
                yield next(iter(lists.values())), f"{self._name(usr, entity)} loses its holder, but {show(lists)} may still name others who had the same one; ask whether it is empty first", "parted"

        for (event, entity), lists in facts.stays.items():
            if self._ends_here(usr, entity):
                name, line = self._name(usr, entity), next(iter(lists.values()))

                if event == OTHER_PLACES:
                    yield line, f"{name} gets into {show(lists)}, but nothing shows that it has left all other places there; take it out of them first", "stays"
                elif event:
                    yield line, f"{event[1:-1]} of {name} changes, but nothing shows that it has left the places in {show(lists)} that the old one tells; take it out of them first", "stays"
                elif entity not in {other for other, _owner in facts.unsure}:
                    has_left_some = self.places_of(self._class_of(usr, entity)) - lists.keys()
                    yield line, f"{name} loses its holder, but {f'is still in {show(lists)} of it' if has_left_some else 'has left no list of it'}", "stays"

        for (entity, owner), lists in facts.unsure.items():
            if self._ends_here(usr, entity, owner):
                yield next(iter(lists.values())), f"{self._name(usr, entity)} has left {show(lists)} of {self._name(usr, owner)}, but nothing shows that this is its holder; ask for the holder first", "unsure"

        for entity, line in facts.loose.items():
            if self._ends_here(usr, entity):
                yield line, f"{self._name(usr, entity)} may be of a class with one holder for life, but loses it and need not end; end the entity in the same function", "loose"

    def _name(self, usr: str, slot: Slot | None) -> str:
        return shown(self.program.functions[usr]["params"][slot][0] if isinstance(slot, int) else slot)

    def _class_of(self, usr: str, slot: Slot | None) -> tuple[str, ...]:
        """The class of an entity with all that it derives from, or nothing if the function does not know it."""

        return self.bodies[usr].lineage_of(self.program.functions[usr]["params"][slot][0] if isinstance(slot, int) else slot and "@".join(slot.split("@")[:2]))

    def _ends_here(self, usr: str, *slots: Slot) -> bool:
        return self.is_top(usr) or not all(is_passed(slot) for slot in slots)

    def _mark_findings(self) -> Iterator[Finding]:
        """What a call of a function marked ``FO_LTA_HOLDER_COVER`` runs returns the holder of its object, or of its first argument when the object is no entity."""

        marked = {usr for usr, callee in self.program.callees.items() if callee["holder_cover"]} | {usr for usr in self.bodies if self.program.functions[usr]["holder_cover"]}

        for usr in sorted(marked):
            for body in self.locks.bodies(usr):
                function = self.program.functions[body]
                holder = THIS if function["entity_this"] else 0, HOLDER

                if any(item.kind != "none" and (item.kind, item.name) != ("entry", holder) for item in self.locks.results[body].get("", ())):
                    message = f"{function['name']} is FO_LTA_HOLDER_COVER, or overrides such a function, but returns something that is not known to be the holder"
                    yield Finding(function["path"], function["line"], "error", LIST_MISMATCH, message)

    def _address_findings(self) -> Iterator[Finding]:
        """A call through a pointer has no name, so it would change holders without a word."""

        for usr in self.program.taken & self.program.declarations.keys():
            item = min(self.program.declarations[usr].values(), key=lambda value: (value["path"], value["line"]))

            if item["name"].rpartition("::")[2] in HOLDER_CHANGES:
                # The place is the function that takes it, or the declaration if this happens outside of all functions
                place = next((self.program.functions[key] for key, body in self.bodies.items() if body.names(usr)), item)
                message = f"the address of {item['name']} is taken, and no proof can follow a call through it; call it by its name"
                yield Finding(place["path"], place["line"], "error", LIST_MISMATCH, message)


class Body(Flow):
    """Follows one function; a lambda runs where it is called, and a kept one after everything else."""

    def __init__(self, proof: HolderProof, function: dict) -> None:
        super().__init__(proof.program, function, silent=True)
        self.proof = proof
        self.facts, self.strange = Facts(), {}
        self._params: dict[str, Slot] = {THIS: THIS, **{name: index for index, (name, _kind) in enumerate(function["params"])}}
        self._this_kind = next((kind for kind in OBJECTS if function[f"{kind}_this"]), "")
        self._values: dict[str, object] = {}
        self._sources: dict[str, list] = defaultdict(list)  # Everything that a variable may have got, for one that leads to something else
        self._looped: set[str] = set()  # Variables that go through the elements of a value
        self._keys: set[str] = set()  # Those of them that nobody can change, because the element is found by them
        self._made: dict[int, object] = {}  # First values with the variable or the field that gets each of them, which a constructor makes
        self._changed = self.unit.changed
        self._shared: set[str] = set()  # Parameters of lambdas that call themselves, which stand for several values
        self._growing: dict[str, bool] = {}  # Whether nothing ever gets out of a list, for each one that somebody has asked about
        self._moving: set[str | None] | None = None  # Variables that change outside of exceptions, as soon as somebody asks for them
        self._tries: list[State | None] = []  # What is certain at every moment of the blocks around that may be interrupted
        self._depth = 0  # Loops around the code at hand
        self._rounds: list[Round] = []  # Each of these loops
        self._depths: dict[str, int] = {}  # Loops around the declaration of a variable
        trees = [function["body"], *(self.unit.lambdas[key]["body"] for key, owner in self.unit.owners.items() if owner is function)]
        self._nodes = [node for tree in trees for node in walk(tree)]
        self._inside = {id(node) for tree in trees[1:] for node in walk(tree)}  # What lambdas do and return
        self._calls = {node[1] for node in self._nodes if node[0] == "call" and node[1]}
        self._caught = {id(item) for node in self._nodes if node[0] == "try" and is_report(node) for item in walk(node[1])}  # An assert catches its own exception
        self._read_values()

        for node in self._nodes:
            if node[0] == "call" and node[2] == "SetParent" and node[4] is not None and node[5] and not is_null(node[5][0]):
                proof.lineages.add(self.lineage_of(self._entity(node[4])))

        self._declared = dict(self._values)
        self._first_changes: dict[tuple[str, str], int] = {}
        self._start = HolderState()
        self._acts = self._does_anything()

    def _read_values(self) -> None:
        """What each variable may stand for, and which object each constructor makes."""

        is_constructor = self.function["name"] == f"{self.function['parent']}::{self.function['parent']}"

        for node in self._nodes:
            if node[0] == "decl":
                self._values[node[1]] = node[3]
                self._sources[node[1]].append(node[3])
            elif node[0] == "range":
                self._looped.update(node[1])

                for name in node[1]:
                    self._values[name] = node[3]
                    self._sources[name].append(node[3])

                if len(node[1]) > 1 and not self.unit.kinds.get(node[1][0]):
                    self._keys.add(node[1][0])
            elif node[0] == "assign":
                self._made[id(without_brackets(node[2]))] = node[1]

                if is_variable(node[1]) and node[1][1] not in self.unit.references:
                    self._sources[node[1][1]].append(node[2])
            elif node[0] == "expr" and is_constructor:
                self._made[id(without_brackets(node[1]))] = "var", THIS  # A base class
            elif node[0] == "call" and node[2] == "operator=" and is_variable(node[4]) and node[4][1] not in self.unit.borrowed and node[3] not in COPIES:
                self._sources[node[4][1]].extend(node[5][:1])

    def _does_anything(self) -> bool:
        """Whether the function itself says anything about holders, whatever its callees do."""

        for node in self._nodes:
            if node[0] == "call":
                self._learn(node, self._start, self._start)
            elif node[0] == "assign":
                self._assigned(node, self._start)

        return self.facts != NO_FACTS or any(node[0] == "member" and node[7] in MARKS for node in self._nodes)

    def filled_by(self, node: tuple) -> Iterator[str]:
        """The marked lists that a call or an assignment may put somebody into, whoever that is."""

        name, target, values = (node[2], node[4], node[5]) if node[0] == "call" else ("operator=", node[1], [node[2]])
        target, values = (target, values) if target is not None or not values else (values[0], values[1:])

        if name not in ADDS | SETS or self._is_own(target) or (name in SETS and all(is_null(value) or is_empty(value) for value in values)):
            return

        for end, _is_whole in self._ends(target):
            # A function that leads to a list names it in its body
            nodes = [end] if end[0] == "member" else [item for usr in self.proof.locks.bodies(end[1]) for item in self.proof.bodies[usr]._nodes] if end[0] == "call" else []
            yield from (name_of_field(item) for item in nodes if item[0] == "member" and item[7] in (OWNERS, NEIGHBOURS))

    def names(self, usr: str) -> bool:
        """Whether the function takes the address of another one."""

        return any(node[:2] == ("function", usr) for node in self._nodes)

    def may_be_left(self) -> bool:
        """Whether the function throws, or lets through what its callees throw."""

        return any(node[0] == "throw" and id(node) not in self._caught or node[0] == "call" and self.proof.may_throw(node) for node in self._nodes)

    def _is_silent(self) -> bool:
        """Whether neither the function nor what it calls does anything with holders."""

        return not self._acts and not any(self.proof.known(usr) for usr in self._calls)

    def read(self) -> tuple[Facts, dict[int, str]]:
        self.facts, self.strange = Facts(), {}

        if self._is_silent():
            return self.facts, self.strange

        # Every reading starts without what the last one has learned about names
        super().__init__(self.program, self.function, silent=True)
        self._values, self._shared, self._entry, self._first_changes = dict(self._declared), set(), self._start, {}

        if self.function["owns_this"] and "~" not in self.function["name"]:
            # Nobody holds a new entity, and it has no neighbours
            self._entry = self._start.with_sure([(FREE, THIS, ""), *((EMPTY, THIS, name) for name in self.neighbours_of(THIS))])

        self.run()
        end = join(self.on_true, self.on_false)
        self.facts.sure = self._certain(self.on_true), self._certain(self.on_false)
        self._compare_sides(end)

        for (entity, owner), lists in end.clear.items() if end is not None else ():
            if is_passed(self._slot(entity)) and is_passed(self._slot(owner)):
                self.facts.clear[self._slot(entity), self._slot(owner)] = frozenset(name for name in lists if OPEN.search(name) is None)

        for key in self.unit.later(self.function, self.visited_lambdas):
            self.run_deferred(key)

        return self.facts, self.strange

    def run_deferred(self, key: str) -> Flow:
        """Nobody knows what has happened to the entities until a kept callback runs."""

        self._compare_sides(self.statement(self.unit.lambdas[key]["body"], replace(self._start, turned="the function that stored this callback")), is_late=True)
        return self

    def _compare_sides(self, state: State | None, is_late: bool = False) -> None:
        """What a function leaves half done for its callers, and what two entities have changed together; nobody makes up for a kept callback."""

        for pair, cases in state.owed.items() if state is not None else ():
            line = self._first_changes[tuple(name.removesuffix(BEFORE) for name in pair)]
            slots = tuple(f"{name}@{line}" if is_late else self._slot(name) for name in pair)

            if not all(map(is_even, cases)):
                self.facts.uneven[slots].update(dict.fromkeys(cases, line))

            for lists, is_new in {(lists_in(changes, is_new), is_new) for changes in cases if is_even(changes) for is_new in (True, False)}:
                if any(lists):
                    self.facts.mirrors.setdefault((slots, lists, is_new), line)

        for entity, line in state.loose if state is not None else ():
            self.facts.loose.setdefault(f"{entity}@{line}" if is_late else self._slot(entity), line)

        for entity, name, owner, line in state.strewn if state is not None else ():
            self.facts.strewn.setdefault((f"{entity}@{line}" if is_late else self._slot(entity), name, self._slot(owner)), line)

    def _half_done(self, state: State) -> str:
        """The change that one side has made and the other one has not, on some way to this point."""

        pairs = sorted(pair for pair, cases in state.owed.items() if not all(map(is_even, cases)))
        since = self._first_changes[tuple(name.removesuffix(BEFORE) for name in pairs[0])] if pairs else 0
        return f"only one of {' and '.join(map(shown, pairs[0]))} names the other since line {since}" if pairs else ""

    def _certain(self, state: State | None) -> Sure:
        """What a caller may rely on, by the slots of the function."""

        facts = {renamed(item, self._slot) for item in state.sure if item[0] != THERE and not (item[0] == LEFT and "@" in item[2])} if state is not None else ()
        return frozenset(item for item in facts if all(is_passed(item[place]) or item[place] == ANYONE for place in PLACES.get(item[0], (1,))))

    def calls_at(self, line: int) -> list[tuple]:
        return [node for node in self._nodes if node[0] == "call" and node[6] == line and node[1]]

    # Names

    def _slot(self, name: str | None) -> Slot | None:
        """The slot of a parameter, as long as it still has the value that the caller gave."""

        return self._params.get(name, name) if name not in self._changed else name

    def neighbours_of(self, entity: str | None) -> set[str]:
        return self.proof.neighbours_of(self.lineage_of(entity))

    def lineage_of(self, entity: str | None) -> tuple[str, ...]:
        return self.function["lineage"] if entity == THIS else self.unit.lineages.get(entity, ())

    def _entity(self, node) -> str | None:
        """The entity that an expression names, under the first of its names."""

        node = unwrap(node, PASS_THROUGH)
        seen: set[str] = set()

        while is_variable(node):
            name = node[1]
            capture = self.unit.captures.get(name)
            value = unwrap(self._values.get(name) or (capture[0] if capture else None), PASS_THROUGH)

            # Another name of a variable that changes later still stands for the old value
            if name in seen or name in self._changed or name in self._params or not isinstance(value, tuple) or value[0] != "var" or value[1] in self._changed:
                return name

            seen.add(name)
            node = value

        return None

    def _owner(self, node) -> str | None:
        """The entity that an object is, or is a part of, as long as there is only one answer."""

        names: set[str | None] = set()
        pending, seen = [node], set()

        while pending:
            node = unwrap(pending.pop(), GETTERS)

            if not isinstance(node, tuple) or not node or id(node) in seen:
                continue

            seen.add(id(node))
            sources = self._sources_of(node[1]) if node[0] == "var" else []

            if sources and self.unit.kinds.get(node[1]) not in ("entity", ENGINE):
                pending.extend(sources)
            elif node[0] == "var":
                names.add(self._entity(node))
            elif node[0] == "member" and node[4] != "entity":
                pending.append(node[2])
            elif node[0] == "call" and node[7] != "entity" and node[4] is not None and not any(self._kind(item) in OBJECTS and not is_empty(item) for item in node[5]):
                pending.append(node[4])
            elif node[0] in ("other", "cond"):
                pending.extend(node[1] if node[0] == "other" else node[2:4])
            else:
                names.add(None)

        return names.pop() if len(names) == 1 else None

    def _sources_of(self, name: str) -> list:
        """The values that a variable may have, as far as the function gives it one."""

        return self._sources.get(name) or list(self.unit.captures.get(name, ())[:1])

    def _behind(self, node: tuple) -> tuple[list, bool] | None:
        """What a value is a part or another name of, and whether it is all of that; nothing for one of its own, such as a copy or an entity."""

        kind = node[0]

        if kind == "other":
            return node[1], len(node[1]) == 1
        if kind == "cond":
            return [node[2], node[3]], True
        if kind == "assign":
            return [node[1]], True
        if kind == "var":
            is_own = node[1] in self._keys or (self.unit.kinds.get(node[1]) == "entity" and node[1] not in self.unit.borrowed)
            sources = [] if is_own or self._is_nameless_field(node[1]) else self._sources_of(node[1])
            return (sources, node[1] not in self._looped) if sources else None
        if kind == "member":
            is_key = node[1] == "first" and not node[4] and not self._is_entrance(node[2])
            is_field = node[7] in MARKS or self._kind(node[2]) in OBJECTS or is_key
            return None if is_field else ([node[2]], is_own_member(node))

        return self._behind_call(node) if kind == "call" else None

    def _behind_call(self, node: tuple) -> tuple[list, bool] | None:
        """The list, the iterator or the handle that a function of the library has made its result from."""

        _kind, _usr, name, parent, target, arguments, _line, returns = node

        if ALGORITHM.match(parent):
            return (arguments[:1], False) if not COUNTING_ALGORITHM.match(parent) else None

        source = [target] if target is not None else arguments[:1]

        if name in GETTERS:
            return source, name not in MAY_LOSE
        if name in LEADS:
            return source, False

        is_new = name in COPIES or self._is_own_code(node)
        return (arguments, is_view(node) and len(arguments) == 1) if name == parent and returns != "entity" and not is_new else None

    def _is_own_code(self, node: tuple) -> bool:
        """Whether a call runs a function of the project."""

        return self.program.callees.get(node[1], {}).get("owner") == "audited"

    def _ends(self, node, *, of_variables: bool = True) -> Iterator[tuple[tuple, bool]]:
        """Where a value comes from, by every way that it may take, and whether it is all of that; a null comes from nowhere."""

        pending, seen = [(node, True)], set()

        while pending:
            node, is_whole = pending.pop()

            if not isinstance(node, tuple) or not node or id(node) in seen or (not of_variables and is_variable(node) and node[1] not in self.unit.borrowed):
                continue

            seen.add(id(node))
            behind = self._behind(node)

            if behind is not None:
                pending.extend((item, is_whole and behind[1]) for item in behind[0])
            elif not is_null(node):
                yield node, is_whole

    def _places(self, node) -> list[Place | None]:
        """The marked fields that a value may be, or lead into, with nothing for whatever else it may be."""

        found: dict[Place | None, None] = {}

        for end, is_whole in self._ends(node):
            if end[0] == "member" and end[7] in MARKS:
                source = ITSELF if end[7] == OWNERS and end[4] == "entity" and self._kind(end[2]) == "storage" else end[7]
                found[Place(self._owner(end[2]), name_of_field(end), source, is_whole and self._kind(end[2]) == "entity", line=end[6])] = None
            elif end[0] == "call":
                found.update(dict.fromkeys(self._given_by(end, is_whole)))
            else:
                found[None] = None

        return list(found)

    def _given_by(self, node: tuple, is_whole: bool) -> Iterator[Place | None]:
        """The lists that the result of a call leads to, as the bodies of the callee have told."""

        known = self.proof.known(node[1])
        gives = {given for facts in known for given in facts.gives} if node[7] or self._gives_access(node) else set()
        names = self._names_in(node)

        for given in gives or {None}:
            yield None if given is None else Place(names.get(given[0]), given[1], given[2], is_whole and given[3], line=node[6])

    def _gives_access(self, node: tuple) -> bool:
        """Whether the caller may change what the result of a call leads to."""

        return any(self.program.functions[usr]["gives_access"] for usr in self.proof.locks.bodies(node[1]))

    def _place(self, node) -> Place | None:
        """The marked field that a value is, or leads into; one of several has an owner only if it is the same for all."""

        found = self._places(node)
        places = [place for place in found if place is not None]

        if len(found) < 2:
            return next(iter(places), None)

        owners = {place.owner if place is not None else None for place in found}
        names = " or ".join([*sorted({place.name for place in places}), *(["something else"] if None in found else [])])
        return Place(owners.pop() if len(owners) == 1 else None, names, places[0].source, is_one=False, line=places[0].line)

    # Mentions that no rule follows

    def review(self) -> dict[int, str]:
        """Places where a marked list gets out of sight, and changes of handles, lists and whole parts that have no name."""

        lines: dict[int, str] = {}

        for node in self._nodes:
            if node[0] == "member" and node[7] in MARKS and self._kind(node[2]) not in OBJECTS and not self._is_new(node[2]):
                reason = "because no lock of an entity protects the class that has it"
                lines.setdefault(node[6], f"the mark of {name_of_field(node)} says nothing here, {reason}; mark this class FO_LTA_ENTITY_STORAGE")
            if node[0] == "assign" and node[1] is not None and node[1][0] == "member" and node[1][7] == PARTS and self._has_someone(node[2]):
                lines.setdefault(node[1][6], f"{node[1][1]} may start with somebody in it, and no proof can follow that; start with an empty part and fill its fields afterwards")

            for name in self._forgotten_fields(node) if node[0] == "call" and node[2] == "SetParent" and node[5] and not is_null(node[5][0]) else ():
                lines.setdefault(node[6], f"{shown(self._entity(node[4]))} gets a holder, but {name} does not name it; set both together")

            for value in self._out_of_sight(node):
                place = self._place(value)

                if place is not None and node[0] == "call":
                    lines.setdefault(node[6], f"{name_of_call(node)} may change {place.name}, and nothing tells how; add and remove one entity at a time")
                elif place is not None:
                    lines.setdefault(place.line, f"no proof can follow what becomes of {place.name} here; use the field itself, a reference, an iterator or a copy with a name")

            for value in self._changed_whole(node) if node[0] == "call" else ():
                lines.setdefault(node[6], f"{name_of_call(node)} may change all lists in a part of {shown(self._owner(value))} at once, and nothing tells how; change one list at a time")

            for value in self.program.changed_by(self.unit, node):
                if self._kind(value) in ("entity", "list") and not (node[0] == "assign" and is_variable(value)) and self._is_nameless(value):
                    lines.setdefault(node[6] if node[0] == "call" else self.function["line"], "an element of a list is replaced through a reference, and nothing tells which list; add and remove one entity at a time")

        return lines

    def _forgotten_fields(self, node: tuple) -> Iterator[str]:
        """Fields that name the holder of an entity, which gets one here while the function does not tell the field."""

        entity = self._entity(node[4])
        named = self.facts.named.get(self._slot(entity), ())
        yield from (name for name, lineage in self.proof.holder_fields.items() if name not in named and may_be_of(self.lineage_of(entity), [lineage]))

    def _out_of_sight(self, node: tuple) -> Iterator:
        """Values that must not lead into a marked list in this place, because nothing tells what happens to it there."""

        if node[0] == "call":
            _kind, usr, name, parent, target, arguments, _line, _returns = node
            callee = self.program.callees.get(usr, {})
            is_own_code = self._is_own_code(node)

            if name not in READS | CHANGES | COMPARISONS | {"load"} and not (is_own_code and self._kind(target) == "entity") and not self._is_copy(target):
                yield target

            for index, argument in enumerate(arguments):
                is_one = self._kind(argument) == "entity"

                if is_own_code:
                    is_followed = index not in callee.get("assigns", ()) if is_one else index in callee.get("reads", ()) and index not in callee.get("writes", ())
                elif name == "operator=":
                    is_followed = is_one or self._is_tracked(target) or parent in COPIES
                else:
                    is_followed = name in READS | COMPARISONS or name == parent or READING_ALGORITHM.match(parent) or (is_one and index not in callee.get("assigns", ()))
                if not is_followed:
                    yield argument
        elif node[0] == "ret":
            if self._kind(node[1]) != "entity" and not self._may_return(node):
                yield node[1]
        elif node[0] in ("record", "throw") or (node[0] == "assign" and not self._is_tracked(node[1])):
            values = [value for _name, value in node[1]] if node[0] == "record" else node[1] if node[0] == "throw" else [node[2]]
            yield from (value for value in values if self._kind(value) != "entity" or self._is_in_place(value))

    def _is_copy(self, node) -> bool:
        """Whether a value is a handle that a function of the project has returned, and not a reference to one."""

        bodies = self.proof.locks.bodies(node[1]) if isinstance(node, tuple) and node[0] == "call" and node[7] == "entity" else ()
        return bool(bodies) and not any(self.program.functions[usr]["returns_place"] for usr in bodies)

    def _is_in_place(self, node) -> bool:
        """Whether a value may be a handle where it stands, which a pointer or a reference can change, and not a copy or the entity itself."""

        value = without_brackets(node)
        return value[0] == "member" or (value[0] == "call" and value[4] is not None and self._kind(value[4]) != "entity" and not self._is_own_code(value))

    def _may_return(self, node: tuple) -> bool:
        """Whether a list may leave the function: its callers follow a reference and a view, and nobody can change what is constant."""

        value = without_brackets(node[1])
        is_iterator = isinstance(value, tuple) and value and value[0] == "call" and value[2] not in GETTERS | ELEMENT_ACCESS and not is_view(value)
        return id(node) not in self._inside and (self.function["gives_access"] or not is_iterator and (not is_variable(value) or value[1] in self.unit.borrowed))

    def _changed_whole(self, node: tuple) -> Iterator:
        """Parts of entities that a function without a body here may change with all their marked lists; a new part is empty."""

        _kind, usr, name, _parent, target, arguments = node[:6]

        if self.proof.locks.bodies(usr) or (name in ADDS and all(map(is_empty, arguments))) or self._sizes_new_list(node):
            return

        for index in self._parts_of(node) - {RESULT}:
            value = arguments[index] if index >= 0 else target if target is not None else self._made.get(id(node))

            if not (index < 0 and self._is_own(value)) and not self._is_new(value):
                yield value

    def _sizes_new_list(self, node: tuple) -> bool:
        """Whether a constructor that puts nobody anywhere gives a list of its own object the first parts; a callback in it may run when the list is full."""

        is_first = node[2] == "resize" and len(node[5]) == 1 and id(node) not in self._inside
        return is_first and self._is_silent() and self.program.is_new_part(self.unit, self.function, node[4])

    def _parts_of(self, call: tuple) -> set[int]:
        """The parts of entities with marked lists that a call may change, by their parameters, and the one that it may return."""

        return self.program.callees.get(call[1], {}).get("parts", set())

    def _is_tracked(self, node) -> bool:
        """Whether a node is a variable of the function itself, so that everything which it may stand for is known."""

        return is_variable(node) and node[1] not in self.unit.references

    def _is_own(self, node) -> bool:
        """Whether a change of a node changes only a variable of the function, and nothing that it leads to."""

        return is_variable(node) and node[1] != THIS and node[1] not in self.unit.borrowed and node[1] not in self.unit.captures

    def _is_new(self, node) -> bool:
        """Whether nobody else has a value, because it is a copy, or something that a constructor or the library has made."""

        return all(
            end[2] == end[3] or not self._is_own_code(end) if end[0] == "call" else self._is_own(end) and end[1] not in self.unit.handles
            for end, _is_whole in self._ends(node)
        )

    def _has_someone(self, value) -> bool:
        """Whether a new part may have somebody in it whom no constructor that is followed has put there."""

        pending, seen = [value], set()

        while pending:
            for end, _is_whole in self._ends(pending.pop()):
                if id(end) in seen or is_empty(end):
                    continue

                seen.add(id(end))

                if self._kind(end) in ("entity", "list") or (end[0] == "call" and self._is_own_code(end) and RESULT in self._parts_of(end)):
                    return True
                if end[0] == "record":
                    pending.extend(item for _name, item in end[1])
                elif end[0] == "call" and not (end[2] == end[3] and self.proof.locks.bodies(end[1])):
                    pending.extend(end[5])

        return False

    def _is_nameless(self, node) -> bool:
        """Whether nothing tells to which field of which entity a value belongs, such as one that is reached without its name."""

        for end, _is_whole in self._ends(node, of_variables=False):
            is_from_outside = end[0] == "call" and self.program.callees.get(end[1], {}).get("owner") == "audited"

            if is_from_outside and not self._gives_access(end):
                return True
            if is_variable(end) and end[1] != THIS and not self._is_lent(end[1]):
                return True

        return False

    def _is_lent(self, name: str) -> bool:
        """Whether a variable is a parameter that the function may change, as its callers can see; a cast does not tell them."""

        callee = self.program.callees.get(self.function["usr"])
        return name in self._params and (callee is None or self._params[name] in callee["writes"])

    def _is_nameless_field(self, name: str) -> bool:
        """Whether a variable is a binding of a record: which field it stands for, and with which mark, is not told."""

        return name in self.unit.parts and any(self._kind(source) not in ("entity", "list") and not self._is_entrance(source) for source in self._sources_of(name))

    def _is_entrance(self, node) -> bool:
        """Whether a value is a pair with places in a list, such as a library returns for something that it has put there or has looked for."""

        seen: set[str] = set()

        while isinstance(node, tuple) and node:
            if is_variable(node) and node[1] not in seen:
                seen.add(node[1])
                node = self._values.get(node[1])
            elif node[0] == "other" and len(node[1]) == 1:
                node = node[1][0]
            else:
                break

        return isinstance(node, tuple) and node[:1] == ("call",) and node[2] in ADDS | {"equal_range"} and not self._is_own_code(node)

    def _named(self, node) -> Iterator[str]:
        """Entities that an argument names: itself, the elements of a list, the entity whose id it is or to which an iterator leads."""

        entity = self._entity(node)
        value = unwrap(node, PASS_THROUGH)

        if entity is not None and self._kind(value) in ("entity", ENGINE):
            yield entity
        elif isinstance(value, tuple) and value and value[0] == "var" and value[1] in self._values and self._keeps_value(value[1]):
            sought = sought_by(unwrap(self._values[value[1]], PASS_THROUGH))

            if sought is not None:
                yield from self._named(sought)
                yield from self._got_through(value[1])
        elif isinstance(value, tuple) and value and value[0] == "call":
            if value[2] == "GetId" and value[4] is not None:
                yield from self._named(value[4])
            elif value[2] == value[3]:
                for argument in value[5]:
                    yield from self._named(argument)
        elif isinstance(value, tuple) and value and value[0] == "other":
            for item in value[1]:
                yield from self._named(item)

    def _got_through(self, iterator: str) -> Iterator[str]:
        """The names of the entity that the function takes from the place of an iterator."""

        for name, value in self._values.items():
            value = unwrap(value, PASS_THROUGH)

            if isinstance(value, tuple) and value and value[0] == "member" and value[1] in PAIR and unwrap(value[2], PASS_THROUGH) == ("var", iterator):
                yield name

    def _kind(self, node) -> str:
        """Whether a value is an entity, a list of them, a part of one or the engine."""

        while isinstance(node, tuple) and node and node[0] == "other" and len(node[1]) == 1:
            node = node[1][0]

        if not isinstance(node, tuple) or not node or node[0] not in ("var", "member", "call"):
            return ""

        return (self._this_kind if node[1] == THIS else self.unit.kinds.get(node[1], "")) if node[0] == "var" else node[4] if node[0] == "member" else node[7]

    def _may_be_null(self, name: str, state: State) -> bool:
        return name in self.unit.nullable and (THERE, name, "") not in state.sure

    # Paths

    def with_value(self, state: State | None, node) -> State | None:
        node = unwrap(node[2] if is_own_member(node) else node, PASS_THROUGH - {CHECKED_CAST})

        if is_variable(node):
            return add(state, {(THERE, node[1], "")})

        return add(state, {(KEPT, self._held_of(node), item) for item in ("", node[1])}) if self._is_holder(node) else state

    def without_value(self, state: State | None, node) -> State | None:
        value = node[2] if is_own_member(node) else node
        node = unwrap(value, PASS_THROUGH - {CHECKED_CAST})

        if self._is_holder(node):
            # A null holder of a certain class does not tell that there is none
            return add(state, {(FREE, self._held_of(node), "")}) if self.proof.returns_holder(node[1]) else state

        place = self._place(value)
        is_link = state is not None and place is not None and place.source == LINKS and place.is_whole and place.is_one
        # A variable tells what the link was when it got its value
        return add(state, {(EMPTY, place.owner, place.name)}) if is_link and (not is_variable(node) or (JOINED, place.owner, place.name, node[1]) in state.sure) else state

    def _is_holder(self, node) -> bool:
        """Whether a value is the answer of a function that promises the holder of an entity."""

        return isinstance(node, tuple) and node[:1] == ("call",) and self.program.callees.get(node[1], {}).get("holder_cover", False)

    def _held_of(self, node: tuple) -> str | None:
        """The entity whose holder a call returns: its object, or the first argument when the object is none, such as a manager."""

        return self._entity(node[4] if self._kind(node[4]) == "entity" else node[5][0] if node[5] else None)

    def visit(self, node, state: State | None) -> State | None:
        kind = node[0] if isinstance(node, tuple) and node else ""
        half = self._half_done(state) if kind == "throw" and state is not None and id(node) not in self._caught else ""

        if half:
            self.strange[node[2]] = f"an exception leaves while {half}; throw before both changes or after them"

        state = super().visit(node, state)
        state = self._assigned(node, state) if kind == "assign" and state is not None else state

        self._tries = [join(item, state) for item in self._tries]
        return state

    def known_call(self, node: tuple, state: State) -> tuple[State | None, State | None] | None:
        if node[2] == "operator=":
            self._stay_calm(node, state)

        known = super().known_call(node, state)
        return self._learn(node, *known) if known is not None else None

    def called(self, node: tuple, state: State) -> tuple[State | None, State | None]:
        self._stay_calm(node, state)
        self._ask(node, state)
        yes, no = super().called(node, state)

        # Another entity may stand behind a handle that the callee can write to; who gets into a list or out of it is told
        for name in filter(None, {self.program.variable_behind(self.unit, place) for place in self.program.changed_by(self.unit, node)}):
            is_told = self._remembers_places(name) or (node[4] == ("var", name) and self.unit.kinds.get(name) == "list" and node[2] in READS | CHANGES - SETS)
            yes, no = on_both(yes, no, lambda side, name=name: side.forgotten(name)) if not is_told else (yes, no)
        if self.proof.stirring.runs(self.unit, node):
            # A ban leaves every entity with its holder, but not with its neighbours
            self.facts.grown |= self.proof.filled
            yes, no = on_both(yes, no, lambda side: side.without(lists=self.proof.filled))

        return self._learn(node, yes, no)

    def _stay_calm(self, node: tuple, state: State) -> None:
        """Nothing may end a change between its two halves, or look at it there."""

        half = self._half_done(state)
        is_running = bool(half) and (self._bans == 0 and self.program.is_launch(self.unit, node) or self.proof.stirring.runs(self.unit, node))
        harm = "" if not half else "may throw" if self.proof.may_throw(node) else "may run scripts" if is_running else "waits for locks" if self._lets_others_run(node) else ""

        if harm:
            self.strange[node[6]] = f"{name_of_call(node)} {harm} while {half}; call it before both changes or after them"

    def _lets_others_run(self, node: tuple) -> bool:
        """Whether other threads have a turn during a call, because it waits for locks or gives some away."""

        _kind, usr, name, parent = node[:4]
        locks, taken = self.proof.locks, TAKE_ONLY | TAKE_MORE | {TAKE_HOLDER}
        return name == TAKE_WORLD or (parent in SYNC_CLASSES and name in taken) or any(body in table for body in locks.bodies(usr) for table in (locks.replaces, locks.waits))

    def end(self, state: State | None, _root: str, _launch: Launch) -> State | None:
        return state

    def outlived(self, _over: list[str], _classes: Iterable[tuple[str, ...]], _launch: Launch, state: State) -> State:
        # Whoever has ended an entity has taken it out of the lists before, and tells it with everything else about them
        return state

    def remember(self, name: str, known: State, yes: State | None, no: State | None) -> State:
        sides = tuple(side.sure - known.sure if side is not None else frozenset() for side in (yes, no))
        return replace(known, facts={**known.facts, name: sides}) if any(sides) else known

    def recall(self, name: str, state: State) -> tuple[State, State]:
        yes, no = state.facts[name]
        return state.with_sure(yes), state.with_sure(no)

    def attempt(self, follow, tree, state: State, block: Protected, line: int) -> tuple[State | None, State | None]:
        self._tries.append(state)
        return super().attempt(follow, tree, state, block, line)

    def interrupted(self, _tree, state: State | None, _name: str, _line: int) -> State | None:
        certain = self._tries.pop()
        return join(state, certain) if state is not None else None

    def returned(self, value, state: State | None, _line: int) -> None:
        if state is None or self._inline_returns is not None:
            return

        # Whoever answers with nobody has to know that there is no holder
        entity = THIS if self.function["entity_this"] else self.function["params"][0][0] if self.function["params"] else None
        self.facts.holders.add((FREE, entity, "") in state.sure if is_null(value) else self._is_holder_of(entity, unwrap(value, PASS_THROUGH - {CHECKED_CAST})))

        if self.function["gives_access"] or self._kind(value) == "entity" or is_view(without_brackets(value)):
            self.facts.gives.update(self._told_by(place, value, state) for place in self._places(value))

    def _told_by(self, place: Place | None, value, state: State) -> Given | None:
        """What the caller may know about a result: the list that it leads into, or at least who holds it."""

        if place is None:
            entity = self._entity(value)
            holders = sorted(item[2] for item in state.sure if item[:2] == (HELD, entity) and is_passed(self._slot(item[2])))
            place = Place(holders[0] if holders else None, "", OWNERS)

        slot = self._slot(place.owner)
        return (slot, place.name, place.source, place.is_whole) if is_passed(slot) else None

    def _is_holder_of(self, entity: str | None, node) -> bool:
        """Whether a value is what ``SetParent`` has given to an entity."""

        link = node[4] if isinstance(node, tuple) and node[0] == "call" and node[2] == "load" else node

        if not isinstance(link, tuple):
            return False
        if link[:2] == ("member", HOLDER_LINK):
            return self._entity(link[2]) == entity

        return node[0] == "call" and self._is_holder(node) and self.proof.returns_holder(node[1]) and self._held_of(node) == entity

    def _loop_body(self, body, state: State | None) -> tuple[State | None, list]:
        self._depth += 1
        result = super()._loop_body(body, state)
        self._depth -= 1
        return result

    def _statement_loop(self, node: tuple, state: State) -> State | None:
        return self._repeated(super()._statement_loop, node, state)

    def _statement_range(self, node: tuple, state: State) -> State | None:
        return self._repeated(super()._statement_range, node, state)

    def _statement_do(self, node: tuple, state: State) -> State | None:
        return self._repeated(super()._statement_do, node, state)

    def run_argument_lambdas(self, node: tuple, state: State, launch: Launch | None) -> State | None:
        return self._repeated(self._run_many, node, state, launch)

    def _run_many(self, node: tuple, state: State, launch: Launch | None) -> State | None:
        # A callee may run what it gets any number of times
        self._depth += 1
        result = super().run_argument_lambdas(node, state, launch)
        self._depth -= 1
        return result

    def _repeated(self, follow, node: tuple, state: State, *more) -> State | None:
        """A loop that takes an entity out of all places around a point does not run at all only if there are none."""

        self._rounds.append(Round(node, state))
        out = follow(node, state, *more)
        done = self._rounds.pop()

        for entity, name, owner in sorted(done.left) if out is not None else ():
            out = self._take(entity, name, owner, out)

        # An owner list has everybody once, but only this loop went through its copy one by one
        return replace(out, sure=frozenset(item for item in out.sure if item[0] != HELD or item[1] not in done.freed)) if out is not None and done.freed else out

    def _statement_decl(self, node: tuple, state: State) -> State | None:
        self._depths[node[1]] = self._depth
        return self._found(node[1], node[3], super()._statement_decl(node, state))

    def enter_element(self, name: str, element: str, source, state: State) -> State:
        self._depths[name] = self._depth + 1
        return self._found(name, source, super().enter_element(name, element, source, state))

    def _found(self, name: str, source, state: State | None) -> State | None:
        """Whoever is in a list of its owner has this owner as its holder, and a link names whom it leads to, as long as nothing else happens."""

        kind = self.unit.kinds.get(name) if state is not None else None

        if kind == "list" and name not in self.unit.borrowed:
            return state.with_sure({(HELD, name, self._holder_of_all(source))})
        if kind == "" and sought_by(unwrap(source, PASS_THROUGH)) is not None:
            place = self._place(source)
            return state.with_sure({(SOUGHT, name, place.name, place.owner)}) if place is not None and place.source == OWNERS and place.is_one else state
        if kind != "entity":
            return state

        place, whole = self._place(source), unwrap(without_brackets(source), PASS_THROUGH)

        if self._is_holder(whole):
            return state.with_sure({(HELD, self._held_of(whole), name)})

        holders = {item[2] for item in state.sure if is_variable(whole) and self.unit.kinds.get(whole[1]) == "list" and item[:2] == (HELD, whole[1])} - {ANYONE}
        state = state.with_sure({(HELD, name, holder) for holder in holders})
        return state.with_sure(self._who_is_in(place, name)) if place is not None else state

    def _holder_of_all(self, source) -> str | None:
        """Who holds everybody in a new list of the function: the owner of the list that it copies, or whoever it may be as long as nobody is in it."""

        value = without_brackets(source)

        if is_empty(value):
            return ANYONE

        is_copy = value[0] == "call" and (value[2] in COPIES if value[2] == value[3] else value[2] in ("copy_hold_ref", "to_vector"))
        place = self._place(value[5][0] if value[5] else value[4]) if is_copy else None
        return place.owner if place is not None and place.is_whole and place.source == OWNERS else None

    def _collect(self, name: str, arguments: list, state: State) -> State:
        """A list of the function gets somebody: all in it have the same holder only if this one has it, too."""

        found = [{item[2] for item in state.sure if item[:2] == (HELD, entity)} for argument in arguments for entity in self._named(argument)]
        known = {item[2] for item in state.sure if item[:2] == (HELD, name)}
        common = set.intersection(*found) if found else set()
        kept = common if ANYONE in known else common & known
        return replace(state, sure=frozenset(item for item in state.sure if item[:2] != (HELD, name)) | {(HELD, name, holder) for holder in kept})

    def _who_is_in(self, place: Place, entity: str | None) -> set[tuple]:
        """What it tells about an entity that it is the one, or one of those, in a marked field."""

        return {(HELD, entity, place.owner)} if place.source == OWNERS else {(JOINED, place.owner, place.name, entity)} if place.source == LINKS and place.is_one else set()

    def enter_parameter(self, name: str, kind: str, argument, state: State) -> State:
        self._depths[name] = self._depth
        self._values[name] = argument if name not in self._shared else None

        if argument is not None and all(item is not argument for item in self._sources[name]):
            self._sources[name].append(argument)

        return super().enter_parameter(name, kind, argument, state)

    def known_again(self) -> object:
        return super().known_again(), frozenset(self._shared)

    def run_again(self, entry: dict, arguments: list | None, state: State) -> State:
        self._shared.update(name for name, _kind in entry["params"])
        return super().run_again(entry, arguments, state).without(*ABOUT_HOLDERS, LEFT, EMPTY)

    # Facts

    def _learn(self, node: tuple, yes: State | None, no: State | None) -> tuple[State | None, State | None]:
        yes, no = self._learned(node, yes, no)
        self._tries = [join(join(item, yes), no) for item in self._tries]
        return yes, no

    def _learned(self, node: tuple, yes: State | None, no: State | None) -> tuple[State | None, State | None]:
        """What a call has done, and what its answer tells."""

        _kind, usr, name, parent, target, arguments, _line, _returns = node

        if name in COMPARISONS:
            sides = [*([] if target is None else [target]), *arguments]

            if len(sides) == 2:
                known = (yes or no or self._start).sure
                same, other = (left | right for left, right in zip(self._compared(*sides, known), self._compared(*reversed(sides), known)))
                yes, no = (add(yes, same), add(no, other)) if name == "operator==" else (add(yes, other), add(no, same))

            return yes, no

        place = self._place(target) if name in ASKS | {"empty"} and self._kind(target) != "entity" else None

        if place is not None and name == "empty":
            return add(yes, {(EMPTY, place.owner, place.name)} if place.is_whole else set()), no
        if place is not None and place.source == OWNERS:
            found = {entity for argument in arguments for entity in self._named(argument) if entity != place.owner}
            return add(yes, {(HELD, entity, place.owner) for entity in found}), add(no, {(LEFT, entity, place.name, place.owner) for entity in found if place.is_whole})

        yes, no = on_both(yes, no, lambda side: self._acted(node, side))
        no = self.without_value(no, node) if name == "load" else no
        accessor = ACCESSOR.fullmatch(name)

        if accessor is not None and accessor[1] == "Has" and self._kind(target) == "entity" and self.proof.tells_absence(usr, accessor[2], parent):
            # Without such places the entity is in none of them
            no = add(no, {(LEFT, self._entity(target), f"({accessor[2]})", ANYONE)})

        return self._told(node, yes, 0), self._told(node, no, 1)

    def _acted(self, node: tuple, state: State) -> State:
        """What a call does to holders and lists by itself."""

        _kind, usr, name, parent, target, arguments, line, _returns = node

        if self._lets_others_run(node):
            state = state.suspected((), Launch(line, name, usr))
        if name == "SetParent" and parent == HOLDER_CLASS:
            return self._hold(self._entity(target), arguments[0], line, state)
        if name == "SetEntityLock" and parent == HOLDER_CLASS:
            return self._share_lock(self._entity(target), arguments[0], state)
        if name == "MarkAsDestroyed":
            self._end(self._entity(target), line, state)
            return state.with_sure({(GONE, self._entity(target), "")})

        accessor = ACCESSOR.fullmatch(name)

        if accessor is not None and accessor[1] == "Set" and self._kind(target) == "entity" and len(arguments) == 1:
            return self._tell(self._entity(target), accessor[2], arguments[0], line, state)
        if name not in CHANGES or (self._kind(target) == "entity" and self._is_own_code(node)):
            return state  # Nothing changes, or an entity does whatever its class calls so
        if target is None:
            place, arguments = self._place(arguments[0]) if arguments and name != parent else None, arguments[1:]
        elif self._is_own(target):
            # A view, an iterator or a handle that gets another value changes no field
            return self._collect(target[1], arguments, state) if name in ADDS and self.unit.kinds.get(target[1]) == "list" else state
        else:
            place = self._place(target)

        return self._change(place, name, arguments, line, state) if place is not None else state

    def _assigned(self, node: tuple, state: State) -> State:
        """An assignment that is no call: a pointer or a constructor gives a field its value."""

        _kind, target, value = node
        place = self._place(target) if not is_variable(target) or target[1] in self.unit.references else None
        return self._change(place, "operator=", [value], place.line, state) if place is not None else state

    def _relink(self, owner: str, name: str, given, line: int, state: State) -> State:
        """A link gets another entity, or nobody: it must not have named a third one, and the other side has to change in the same way."""

        other = None if is_null(given) else self._entity(given) or f"an entity@{line}"
        self.facts.grown.add(name)

        if other is not None:
            self._need(self.facts.refilled, EMPTY, owner, {name: line}, state)

        state = self._owe(owner, other or FORMER + name, [frozenset({(True, name, 1 if other else -1)})], line, state)
        return state.without(lists={name}).with_sure({(JOINED, owner, name, other) if other else (EMPTY, owner, name)})

    def _owe(self, owner: str, other: str, more: Iterable[Changes], line: int, state: State) -> State:
        """One of two entities changes what it says about the other, on every way to this point in one of these ways; both have to do the same."""

        if is_former(other):
            # One of the two may be known to name the other, or has just forgotten it
            names = [item[3] for item in state.sure if item[:3] == (JOINED, owner, other.removeprefix(FORMER))] or [item[1] for item in state.sure if item[0] == JOINED and item[3] == owner]
            names = names or [name for pair, cases in state.owed.items() if owner in pair and not all(map(is_even, cases)) for name in pair if name != owner and not is_former(name)]
            other = min(names, default=other)

        pair = tuple(sorted((owner, other), key=lambda name: (is_former(name), name)))
        self._first_changes.setdefault(pair, line)
        ways = {with_changes(changes, item, pair[0] == owner) for changes in state.owed.get(pair, UNCHANGED) for item in more}
        return replace(state, owed={**state.owed, pair: frozenset(ways)})

    def _need(self, table: dict[Slot, dict[str, int]], kind: str, entity: str | None, lists: Mapping[str, int], state: State) -> None:
        """Something has to be certain about an entity and these fields at this point; if it is not, a caller has to know it."""

        for name, line in lists.items():
            if (kind, entity, name) not in state.sure:
                table[self._open_slot(entity, line, state)].setdefault(name, line)

    def _name_holder(self, place: Place, value, line: int, state: State) -> State:
        """A field that names the holder is one more place where the entity has to agree with ``SetParent``."""

        if place.name == HOLDER_LINK:
            if self.function["name"] not in (SET_HOLDER, LAST_HOLDER):
                self.strange[line] = f"{HOLDER_LINK} defines the holder, so only {SET_HOLDER} may give it another value"

            return state

        holder = next(self._named(value), None)
        self.proof.holder_fields.setdefault(place.name, self.lineage_of(place.owner))

        if holder is not None:
            self.facts.named[self._slot(place.owner)].add(place.name)
            return self._put(OWNERS, place.owner, holder, place.name, line, state)

        # A field without a holder tells that there is none, so nothing may come between
        if not is_null(value):
            self.strange[line] = f"{place.name} names the holder, but gets something that has no name here; name it first, and give the same to SetParent"
        elif (FREE, place.owner, "") not in state.sure and not any(
            node[2] == "SetParent" and self._entity(node[4]) == place.owner and is_null(node[5][0]) for node in self._nodes if node[0] == "call" and node[5]
        ):
            self.strange[line] = f"{place.name} names the holder, so SetParent has to get the same value here"

        return self._take(place.owner, place.name, ANYONE, state)

    def _hold(self, entity: str | None, holder, line: int, state: State) -> State:
        """``SetParent``: the entity gets another holder, or none."""

        holders = list(self._named(holder))

        if self._may_be_fixed(entity) and not all(map(self._is_fixed, holders)):
            self.strange[line] = "an entity that may be of a class with one holder for life gets one that may go elsewhere itself, and with it the cover; name both by their own classes"

        if not holders or self._may_be_lost(holder, state) or self._is_left_alone(entity, [item for item in holders if self._may_be_null(item, state)]):
            state = self._free(entity, line, state)

        state = replace(state, sure=frozenset(item for item in state.sure if item[0] not in ABOUT_HOLDERS or entity not in item[1:]))

        if is_null(holder):
            return state.with_sure({(FREE, entity, "")})

        self.facts.holds = True
        return self._begin(entity, holders, state.without(FREE))

    def _may_be_lost(self, node, state: State) -> bool:
        """Whether a handle may be null although whatever it was made from is there: a cast on the way has failed."""

        seen: set[str] = set()

        while isinstance(node, tuple) and node:
            node = without_brackets(node)

            if node[0] == "var" and node[1] not in seen and node[1] not in self._changed and self._may_be_null(node[1], state):
                seen.add(node[1])
                node = self._values.get(node[1])
            elif node[0] == "call" and node[2] in PASS_THROUGH - NEVER_NULL and node[2] not in MAY_LOSE:
                node = node[4] if node[4] is not None else node[5][0] if node[5] else None
            else:
                return node[0] == "call" and node[2] in MAY_LOSE

        return False

    def _begin(self, entity: str | None, holders: list[str], state: State) -> State:
        """Whoever gets a holder had none, and was in none of its lists."""

        pairs = {(entity, holder) for holder in holders if entity is not None}
        lists = {item for item in state.sure if item[0] == HELD and self.unit.kinds.get(item[1]) == "list"}  # Somebody in them may have this holder now
        return replace(state, sure=state.sure - lists | {(HELD, *pair) for pair in pairs}, clear={**state.clear, **dict.fromkeys(pairs, frozenset())})

    def _end(self, entity: str | None, line: int, state: State) -> None:
        if (FREE, entity, "") not in state.sure and may_be_of(self.lineage_of(entity), self.proof.lineages):
            self.facts.held.setdefault(self._open_slot(entity, line, state), line)

    def _is_fixed(self, entity: str | None) -> bool:
        return self.function["fixed_this"] if entity == THIS else entity in self.unit.fixed

    def _may_be_fixed(self, entity: str | None) -> bool:
        return may_be_of(self.lineage_of(entity), self.proof.fixed)

    def _is_left_alone(self, entity: str | None, holders: list[str]) -> bool:
        """Whether one of these handles may be null; for a parameter the callers have to tell."""

        self.facts.given.update((self._slot(entity), self._slot(item)) for item in holders if is_passed(self._slot(item)))
        return any(not is_passed(self._slot(item)) for item in holders)

    def _share_lock(self, entity: str | None, lock, state: State) -> State:
        """An entity that shares the lock of the engine belongs to it; the holder of any other has to be its parent, too."""

        source = unwrap(lock, PASS_THROUGH)
        is_shared = isinstance(source, tuple) and source[0] == "call" and source[2] == "GetEntityLock" and self._kind(source[4]) == ENGINE
        return self._begin(entity, [self._entity(source[4])], state) if is_shared else state

    def _free(self, entity: str | None, line: int, state: State) -> State:
        """An entity gets no holder, or one that has no name here."""

        lineage = self.lineage_of(entity)
        self._leave("", entity, self.proof.places_of(lineage) | {name for _entity, name, _owner, _line in state.strewn}, line, state)
        self._need(self.facts.parted, EMPTY, entity, dict.fromkeys(self.neighbours_of(entity), line), state)
        self.facts.frees = True

        if self._may_be_fixed(entity):
            state = replace(state, loose=state.loose | {(entity or f"an entity@{line}", line)})

        # The entity may have other names here, but it is only once in the list that the loop at hand goes through
        origin = self._elements.get(entity, "").removesuffix("[]")
        listed = {item for item in state.sure if origin and item[:2] == (HELD, origin)}

        for loop in self._rounds[-1:] if listed else ():
            loop.freed.add(origin)

        return state.without(*ABOUT_HOLDERS).with_sure(listed)

    def _leave(self, event: str, entity: str | None, names: Iterable[str], line: int, state: State) -> None:
        """An entity has to be in none of these lists and places of its holder when something happens; if nothing shows that, a caller has to know it."""

        slot = self._open_slot(entity, line, state)
        self.proof.movers.add(self.function["usr"])

        for name in sorted(names):
            if not self._is_out(entity, name, state):
                # It may have left a list of somebody who is not known to be its holder
                owners = {item[-1] for item in state.sure if item[:3] == (LEFT, entity, name)} | {item[1] for item in state.sure if item[0] == EMPTY and item[2] == list_of(name)}
                table = self.facts.unsure[slot, self._slot(min(owners))] if owners else self.facts.stays[event, slot]
                table.setdefault(name, line)

    def _is_out(self, entity: str | None, name: str, state: State) -> bool:
        """Whether an entity is certainly not in a list, or not in these places, of whoever holds it."""

        holders = [item[2] for item in state.sure if item[:2] == (HELD, entity) and not self._may_be_null(item[2], state)]
        return state.is_out(entity, name, ANYONE) or any(state.is_out(entity, name, holder) or not self.proof.may_have(self.lineage_of(holder), name) for holder in holders)

    def _make_room(self, entity: str | None, name: str, line: int, state: State) -> None:
        """An entity gets into places around a point: it has to be out of those around any other one, because a loop takes it out only once."""

        others = {other for other in {*self.proof.places_of(self.lineage_of(entity)), *(item[1] for item in state.strewn)} if way_of(other) == way_of(name)}

        if not all(self._is_out(entity, other, state) for other in others):
            self.facts.stays[OTHER_PLACES, self._open_slot(entity, line, state)].setdefault(way_of(name), line)

        self.proof.movers.add(self.function["usr"])

    def _tell(self, entity: str | None, name: str, value, line: int, state: State) -> State:
        """A property of an entity gets another value, which may tell a loop where the entity is: around this point from here on."""

        told, point = f"({name})", self._point(value, entity)
        self._leave(told, entity, {place for place in self.proof.places_of(self.lineage_of(entity)) if told in place}, line, state)
        self.facts.tells.add(name)

        for item in sorted(item for item in state.strewn if item[0] == entity and point is not None and item[1].endswith(f"({point})")):
            state = replace(state, strewn=state.strewn - {item})
            state = self._enter(entity, item[2], way_of(item[1]) + told[1:], line, state)

        return state

    def _open_slot(self, entity: str | None, line: int, state: State) -> Slot | None:
        """The slot that lets a caller settle something, unless scripts may have undone whatever the caller did."""

        return f"{entity}@{line}" if state.turned and is_passed(self._slot(entity)) else self._slot(entity)

    def _is_many(self, entity: str | None) -> bool:
        """Whether the code at hand runs several times for one entity."""

        return self._depth > self._depths.get(entity, 0)

    def _put(self, source: str, entity: str | None, owner: str | None, name: str, line: int, state: State) -> State:
        """An entity gets into a list of its owner, or of a neighbour."""

        if source == NEIGHBOURS:
            self._join(source, entity, owner, name, line, state)
            self.facts.grown.add(name)
            return state.without(lists={name})
        if name in self.proof.divided:
            is_many = self._is_many(entity)
            name = self._places_in(name, entity, owner, line)
            self._make_room(entity, name, line, self._rounds[self._depths.get(entity, 0)].state if is_many else state)

        return self._enter(entity, owner, name, line, state)

    def _join(self, source: str, entity: str | None, owner: str | None, name: str, line: int, state: State) -> None:
        """Whoever gets into a list has its owner as its holder by then, or the same holder as a neighbour; if nothing shows that, a caller has to know it."""

        if (HELD, entity, owner) not in state.sure if source == OWNERS else not self._have_one_holder(entity, owner, state):
            pair = self._open_slot(entity, line, state), self._slot(owner)
            (self.facts.joins if source == OWNERS else self.facts.meets)[pair].setdefault(name if "@" not in name else way_of(name), line)
        elif source == OWNERS and OPEN.search(name) is None and "::" in name:
            self.proof.members.add((name, self.lineage_of(entity), self.lineage_of(owner)))

    def _enter(self, entity: str | None, owner: str | None, name: str, line: int, state: State) -> State:
        """An entity is in a list from here on, or in places around a point, which only a property of it tells for good."""

        self._join(OWNERS, entity, owner, name, line, state)
        state = state.without(lists={name})

        if OPEN.search(name) is not None:
            return replace(state, strewn=state.strewn | {(entity or f"an entity@{line}", name, owner or f"an owner@{line}", line)})

        self.facts.grown.add(name)
        return state

    def _places_in(self, name: str, entity: str | None, owner: str | None, line: int) -> str:
        """Which ones of the lists of one name the code at hand deals with; no loop takes an entity out of places that nothing describes."""

        way = self._way(entity, owner) if self._is_many(entity) else ""
        return name + PLACE + (way if way is not None else f"?{self.function['name']}:{line}")

    def _way(self, entity: str | None, owner: str | None) -> str | None:
        """The places that the loop at hand goes through with an entity, by what its source says: some around one point, or those in a list."""

        loop = self._rounds[self._depths.get(entity, 0)].node
        texts = loop[4][2] if loop[0] in ("loop", "range") and loop[4] is not None and len(loop[4]) > 2 else {}
        changes = list(CHANGE_IN_LOOP.finditer(texts.get("{", "")))
        own = "|".join(name.split("@")[0] for name in (loop[1] if loop[0] == "range" else [node[1] for node in walk(loop[1]) if node[0] == "decl"]))

        if len(changes) != 1 or not own or entity is None:
            return None

        outside = {name.split("@")[0]: name for name in texts if "@" in name and name not in (entity, owner)}
        before, (place, who, after) = texts["{"][:changes[0].start()].removesuffix("if ("), arguments_in(texts["{"][changes[0].end():])
        source, noted, point = before + place, REMEMBERS_PLACE.match(after), None

        if noted is not None and self._remembers_places(outside.get(noted[1])):
            source, after, point = source.replace(noted[2], "*"), after[noted.end():], outside[noted[1]]
        elif loop[0] == "range":
            source, point = re.sub(rf"\b(?:{own})\b", "*", source), self._point(loop[3], entity)
        else:
            source = texts["("] + source
        if who != entity.split("@")[0] or LEAVES_LOOP.search(after) or re.search(rf"\b(?:{own})\b", after if loop[0] == "loop" and point is None else source + after):
            return None

        # Whatever else the source names belongs to it, too; the point in the middle is what only the callers know
        pending = [source]

        while pending:
            for word in dict.fromkeys(re.findall(r"\w+", pending.pop())):
                name = outside.pop(word, None)

                if name is None:
                    continue
                if not self._keeps_value(name) or (texts[name] is None and point is not None):
                    return None
                if texts[name] is None:
                    point = self._point(("var", name), entity)
                    source = re.sub(rf"\b{word}\b", "#", source)
                else:
                    source += texts[name]
                    pending.append(texts[name])

        source = re.sub(rf"\b{who}\b", "@", source)
        source = re.sub(rf"\b(?:this|{(owner or THIS).split('@')[0]})->", "", source)
        told = sorted(set(ASKS_PROPERTY.findall(source)))

        # Of anything else that the entity answers nobody knows when it changes
        if (point is None and (loop[0] == "range" or "#" in source)) or not self.proof.properties.issuperset(told) or "@" in ASKS_PROPERTY.sub("", source):
            return None

        return f"{self.proof.ways.setdefault(source, len(self.proof.ways))}{''.join(f'({name})' for name in told)}({point or ''})"

    def _remembers_places(self, name: str | None) -> bool:
        """Whether a list of the function only grows, until a property gets it, so that everything put into it is in it for good."""

        if name not in self._growing:
            uses = [node for node in self._nodes if any(is_variable(item) and item[1] == name for part in node if isinstance(part, (tuple, list)) for item in (part, *(part if isinstance(part, list) else ())))]
            self._growing[name] = bool(uses) and self.unit.kinds.get(name, "") == "" and is_empty(self._values.get(name, name)) and all(
                node[0] == "call" and (node[2] in ("reserve", "push_back", "emplace_back", "size", "empty", "move") or node[2] == node[3]) for node in uses
            )

        return self._growing[name]

    def _keeps_value(self, name: str) -> bool:
        """Whether a variable has its first value for good; what an exception does with it on its way out is nobody's business."""

        if name in self._changed and self._moving is None:
            thrown = {id(item) for node in self._nodes if node[0] == "throw" for item in walk(node)}
            changes = [(node, place) for node in self._nodes if id(node) not in thrown for place in self.program.changed_by(self.unit, node)]
            # An iterator only shows a list what to take out
            self._moving = {self.program.variable_behind(self.unit, place) for node, place in changes if node[0] != "call" or node[2] not in TAKES or node[4] is None or place is node[4]}

        return name not in self._changed or name not in self._moving

    def _point(self, node, entity: str | None) -> str | None:
        """What tells a point in the middle of places: a property of the entity, a parameter, or a variable that keeps its value."""

        node = without_brackets(node)

        while isinstance(node, tuple) and node and node[0] == "call" and (node[2] in PASS_THROUGH or node[2] == node[3]) and (node[4] is not None or len(node[5]) == 1):
            node = without_brackets(node[4] if node[4] is not None else node[5][0])

        if not isinstance(node, tuple) or not node:
            return None
        if node[0] == "call":
            accessor = ACCESSOR.fullmatch(node[2])
            is_property = accessor is not None and accessor[1] == "Get" and accessor[2] in self.proof.properties and not node[5]
            return accessor[2] if is_property and entity is not None and self._entity(node[4]) == entity else None
        if node[0] != "var" or node[1] == THIS or not (self._keeps_value(node[1]) or self._remembers_places(node[1])):
            return None
        if isinstance(self._params.get(node[1]), int):
            return f"#{self._params[node[1]]}"

        # Another value of the property does not change the variable
        point = self._point(self._values.get(node[1]), entity) if node[1] not in self._looped else None
        return point if point is not None and point not in self.facts.tells else node[1]

    def _have_one_holder(self, entity: str | None, other: str | None, state: State) -> bool:
        """Whether two entities have a holder, and the same one: both may also have none, and are no neighbours then."""

        first, second = ({item[2] for item in state.sure if item[:2] == (HELD, name) and not self._may_be_null(item[2], state)} for name in (entity, other))
        return bool(first & second) or (MATES, entity, other) in state.sure and bool(first or second or {(KEPT, entity, ""), (KEPT, other, "")} & state.sure)

    def _take(self, entity: str | None, name: str, owner: str | None, state: State) -> State:
        """An entity is in a list no more, or in none of these places."""

        state = state.with_sure({(LEFT, entity, name, owner)})
        return replace(state, strewn=frozenset(item for item in state.strewn if item[:3] != (entity, name, owner))) if state.strewn else state

    def _take_one(self, entity: str, place: Place, is_proved: bool, line: int, state: State) -> State:
        """A call takes an entity out of a list, and may end with an exception if it is not there; a loop does so with all places that it goes through."""

        state = state.with_sure({(HELD, entity, place.owner)}) if is_proved else state

        if place.name not in self.proof.divided:
            return self._take(entity, place.name, place.owner, state) if place.is_whole or is_proved else state
        # Whoever goes on although the entity was not there may have missed the place where it is
        if is_proved and self._is_many(entity) and place.owner is not None:
            self._rounds[self._depths.get(entity, 0)].left.add((entity, self._places_in(place.name, entity, place.owner, line), place.owner))
        elif is_proved and not self._is_many(entity):
            return self._take(entity, place.name + PLACE, place.owner, state)

        return state

    def _change(self, place: Place, name: str, arguments: list, line: int, state: State) -> State:
        """A call that gives a marked field another value, or changes who is in a marked list."""

        owner, field, source = place.owner, place.name, place.source

        if not place.is_one:
            self.strange[line] = f"{name} may change {field}, and nothing tells which of them; change each by its own name"
            return state
        if source == OWNERS and not place.is_whole and name not in SETS:
            self.proof.divided.add(field)
        if source == LINKS:
            return self._relink(owner or f"an owner@{line}", field, arguments[0] if arguments else None, line, state)
        if source == NAMES:
            return self._name_holder(place, arguments[0] if arguments else None, line, state)
        if source == ITSELF:
            self._name_itself(self._entity(arguments[0]) if arguments and not is_null(arguments[0]) else owner, owner, {field: line})
            return state

        entities = list(dict.fromkeys(entity for argument in arguments for entity in self._named(argument) if entity != owner))  # The data of an entity name it, too
        is_emptied = name in EMPTIES or (name in SETS and all(is_null(argument) or is_empty(argument) for argument in arguments))

        if source == NEIGHBOURS and name in ADDS | TAKES:
            step = [frozenset({(True, field, 1 if name in ADDS else -1)})]
            state = self._owe(owner or f"an owner@{line}", next(iter(entities), f"an entity@{line}"), step, line, state)
        elif source == NEIGHBOURS and (EMPTY, owner, field) not in state.sure:
            self.facts.dropped[self._slot(owner)].setdefault(field, line)
        if name in ADDS | SETS and not is_emptied:
            for entity in entities:
                state = self._put(source, entity, owner, field, line, state)

            if any(self._is_unnamed(argument, place) for argument in arguments):
                self.strange[line] = f"{field} gets something that has no name here, so nothing tells who its holder is; name it first"
        elif name in TAKES:
            for entity in entities if source == OWNERS else ():
                state = self._take_one(entity, place, name == "vec_remove_unique_value", line, state)
        elif is_emptied and place.is_whole:
            return state.with_sure({(EMPTY, owner, field)})

        return state

    def _is_unnamed(self, argument, place: Place) -> bool:
        """Whether an argument of an insertion has an entity that nothing names, other than one that is in the list already."""

        if any(True for _entity in self._named(argument)) or not any(self._kind(node) in ("entity", "list") for node in walk(argument)):
            return False

        other = self._place(argument)
        return other is None or (other.owner, other.name) != (place.owner, place.name)

    def _name_itself(self, entity: str | None, owner: str | None, names: Mapping[str, int]) -> None:
        """A field of a part that leads to its entity gets a value: only the entity that has the part will do."""

        if entity is None or entity != owner:
            for name, line in names.items():
                self.facts.itself[self._slot(entity), self._slot(owner)].setdefault(name, line)

    def _compared(self, value, other, known: Sure) -> tuple[set[tuple], set[tuple]]:
        """What it tells about holders that two values are equal, and that they are not."""

        entity, source, given = self._entity(value), unwrap(other, PASS_THROUGH), unwrap(value, PASS_THROUGH)

        if is_variable(source):
            # A variable may stand for the holder of somebody
            return {(HELD, item[1], self._entity(source)) for item in known if item[0] == HELD and item[2] == entity}, set()
        if isinstance(source, tuple) and source[:1] == ("call",) and source[2] in ("end", "cend"):
            return self._searched(given, self._place(source[4]), known)
        if self._is_holder(source):
            if self._is_holder(given):
                pair = self._held_of(given), self._held_of(source)
                # Two that both have no holder of a certain class may have different ones of others
                is_same = all(self.proof.returns_holder(call[1]) for call in (given, source)) or not known.isdisjoint({(KEPT, pair[0], given[1]), (KEPT, pair[1], source[1])})
                return ({(MATES, *pair), (MATES, *reversed(pair))} if is_same else set()), set()

            return {(HELD, self._held_of(source), entity)}, set()

        place = self._place(source) if entity is not None else None
        is_other = place is not None and place.source == OWNERS and place.is_whole and place.is_one  # The only one there would be the same
        return self._who_is_in(place, entity) if place is not None else set(), {(LEFT, entity, place.name, place.owner)} if is_other else set()

    def _searched(self, iterator, place: Place | None, known: Sure) -> tuple[set[tuple], set[tuple]]:
        """What it tells that a search in a list has come to its end, and that it has not."""

        search = unwrap(self._values.get(iterator[1]), PASS_THROUGH) if is_variable(iterator) else iterator
        sought = sought_by(search)

        if sought is None or place is None or place.source != OWNERS or (is_variable(iterator) and (iterator[1] in self._changed or (SOUGHT, iterator[1], place.name, place.owner) not in known)):
            return set(), set()

        found = set(self._named(sought)) if is_variable(iterator) or self._place(search) == replace(place, is_whole=False) else set()
        return {(LEFT, entity, place.name, place.owner) for entity in found if place.is_whole}, {(HELD, entity, place.owner) for entity in found}

    # Callees

    def _names_in(self, node: tuple) -> dict[Slot, str | None]:
        """Whom the parameters of a callee stand for here, or whose parts they are."""

        names = {index: self._owner(argument) if self._kind(argument) == "storage" else next(self._named(argument), None) for index, argument in enumerate(node[5])}
        names[THIS] = self._owner(node[4] if node[4] is not None else self._made.get(id(node)))
        return names

    def _here(self, slot: Slot, node: tuple, names: Mapping[Slot, str | None]) -> str:
        """The name of what a callee knows by a slot; its own variables are nobody here."""

        name = names.get(slot) if is_passed(slot) else slot if slot == ANYONE or is_former(slot) else None
        return name if name is not None else f"{slot} of {node[2]}@{node[6]}"

    def _ask(self, node: tuple, state: State) -> None:
        """What a callee leaves open has to be settled before the call."""

        known = self.proof.known(node[1])

        if not known:
            return

        line, names = node[6], self._names_in(node)
        absent = {index for index, argument in enumerate(node[5]) if is_null(argument)}

        for facts in known:
            for source, needs in ((OWNERS, facts.joins), (NEIGHBOURS, facts.meets)):
                for (entity, owner), lists in needs.items():
                    here = self._here(entity, node, names), self._here(owner, node, names)

                    if is_passed(entity) and is_passed(owner) and owner not in absent and here[0] != here[1]:
                        for name in lists:
                            self._join(source, *here, self._there(name, here[0], node), line, state)

            for (event, entity), lists in facts.stays.items():
                for name in lists if is_passed(entity) else ():
                    if event == OTHER_PLACES:
                        self._make_room(self._here(entity, node, names), name, line, state)
                    else:
                        self._leave(event, self._here(entity, node, names), {name}, line, state)

            for (entity, owner), lists in facts.unsure.items():
                here = self._here(entity, node, names), self._here(owner, node, names)

                if is_passed(entity) and is_passed(owner) and (HELD, *here) not in state.sure:
                    for name in lists:
                        self.facts.unsure[self._open_slot(here[0], line, state), self._slot(here[1])].setdefault(name, line)

            for table, needs in ((self.facts.parted, facts.parted), (self.facts.refilled, facts.refilled)):
                for entity, lists in needs.items():
                    if is_passed(entity):
                        self._need(table, EMPTY, self._here(entity, node, names), dict.fromkeys(lists, line), state)

            for (entity, owner), fields in facts.itself.items():
                if is_passed(entity) and is_passed(owner) and entity not in absent:
                    self._name_itself(self._here(entity, node, names), self._here(owner, node, names), dict.fromkeys(fields, line))

            for entity in filter(is_passed, facts.held):
                self._end(self._here(entity, node, names), line, state)

            for entity in filter(is_passed, facts.dropped):
                self.facts.dropped[self._slot(self._here(entity, node, names))].update(dict.fromkeys(facts.dropped[entity], line))

            for entity, owner in facts.given:
                name = self._here(entity, node, names)

                if is_passed(entity) and (owner in absent or (names.get(owner) is not None and self._may_be_null(names[owner], state) and self._is_left_alone(name, [names[owner]]))):
                    self._free(name, line, state)

    def _told(self, node: tuple, state: State | None, answer: int) -> State | None:
        """What the bodies of a call have done, and what they make certain when it answers so."""

        known = self.proof.known(node[1])

        if state is None or not known:
            return state

        line, names = node[6], self._names_in(node)
        absent = {index for index, argument in enumerate(node[5]) if is_null(argument)}
        sure: set[tuple] | None = None
        clear: dict[tuple[str, str], frozenset[str]] | None = None
        others = UNCHANGED if len(known) < len(self.proof.locks.bodies(node[1])) else frozenset()

        for pair in dict.fromkeys(pair for facts in known for pair in facts.uneven):
            if all(is_passed(slot) or is_former(slot) for slot in pair):
                # The callee leaves it to its caller to do the same on the other side
                ways = others.union(*(facts.uneven[pair] if pair in facts.uneven else UNCHANGED for facts in known))
                state = self._owe(*(self._here(slot, node, names) for slot in pair), ways, line, state)

        for facts in known:
            loose = {(self._here(entity, node, names), line) for entity in facts.loose if is_passed(entity)}
            state = replace(state, loose=state.loose.union(item for item in loose if (GONE, item[0], "") not in state.sure)) if loose else state

            self.facts.grown |= facts.grown
            self.facts.tells |= facts.tells
            self.facts.frees |= facts.frees
            self.facts.holds |= facts.holds
            outdated = [*(ABOUT_HOLDERS if facts.frees else ()), *((FREE,) if facts.holds else ())]
            state = state.without(*outdated, lists=facts.grown) if facts.grown or outdated else state

            for entity, fields in facts.named.items():
                self.facts.named[self._slot(self._here(entity, node, names))] |= fields

            if any(owner in absent or self._may_be_null(names.get(owner), state) for _entity, owner in facts.given):
                state = state.without(*ABOUT_HOLDERS)

            told = {self._told_here(item, node, names) for item in facts.sure[answer]}
            sure = told if sure is None else sure & told
            pairs = {(self._here(entity, node, names), self._here(owner, node, names)): lists for (entity, owner), lists in facts.clear.items()}
            clear = pairs if clear is None else {pair: lists | pairs[pair] for pair, lists in clear.items() if pair in pairs}

        # A body that says nothing makes nothing certain
        if len(known) == len(self.proof.locks.bodies(node[1])):
            state = replace(state, clear={**state.clear, **(clear or {})})

            for item in sorted(sure or (), key=repr):
                state = self._take(*item[1:], state) if item[0] == LEFT else state.with_sure({item})

        for facts in known:
            for (entity, name, owner), _line in facts.strewn.items():
                if is_passed(entity) and is_passed(owner) and "@" not in name:
                    here = self._here(entity, node, names)
                    state = self._enter(here, self._here(owner, node, names), self._there(name, here, node), line, state)

        return state

    def _told_here(self, fact: tuple, node: tuple, names: Mapping[Slot, str | None]) -> tuple:
        """What a callee has made certain, by the names that everything has here."""

        fact = renamed(fact, lambda slot: self._here(slot, node, names))
        return (*fact[:2], self._there(fact[2], fact[1], node), *fact[3:]) if fact[0] == LEFT else fact

    def _there(self, name: str, entity: str | None, node: tuple) -> str:
        """The name that places have here when a callee knows the point in their middle by one of its parameters."""

        given = {f"(#{index})": self._point(argument, entity) for index, argument in enumerate(node[5])}
        return POINT.sub(lambda match: f"({given.get(match[0]) or f'?@{node[6]}'})", name)


def renamed(fact: tuple, name: Callable[[Slot], Slot]) -> tuple:
    """The same fact with other names of its entities."""

    places = PLACES.get(fact[0], (1,))
    return tuple(name(item) if index in places else item for index, item in enumerate(fact))


def is_former(slot: Slot | None) -> bool:
    return isinstance(slot, str) and slot.startswith(FORMER)


def with_changes(changes: Changes, more: Changes, is_same: bool) -> Changes:
    """The changes of two entities with some more, which may count the two the other way round; those that take each other back are gone."""

    counts = defaultdict(int, {item[:2]: item[2] for item in changes})

    for is_first, name, step in more:
        counts[is_first == is_same, name] += step

    return frozenset((*key, max(-FARTHEST, min(FARTHEST, count))) for key, count in counts.items() if count)


def is_even(changes: Changes) -> bool:
    """Whether two entities have got each other into as many lists and links, and out of as many."""

    return all(sum(count if is_first else -count for is_first, _name, count in changes if (count > 0) == is_new) == 0 for is_new in (True, False))


def lists_in(changes: Changes, is_new: bool) -> frozenset[frozenset[str]]:
    """The lists and links of the one entity and those of the other that have got somebody, or lost somebody."""

    return frozenset(frozenset(name for is_first, name, count in changes if is_first == side and (count > 0) == is_new) for side in (True, False))


def shown(name: str | None) -> str:
    """How a message calls an entity."""

    return "the receiver" if name == THIS else "an entity" if name is None or " of " in name else name.split("@")[0]


def name_of_call(node: tuple) -> str:
    return "a callback" if node[2] == "operator()" else node[2]


def on_both(yes: State | None, no: State | None, change: Callable[[State], State]) -> tuple[State | None, State | None]:
    """What a call leaves after one more change, by its answer; most calls leave the same either way."""

    first = change(yes) if yes is not None else None
    return first, first if yes is no else change(no) if no is not None else None


def add(state: State | None, facts: Iterable[tuple]) -> State | None:
    return state.with_sure(facts) if state is not None else None


def may_be_of(lineage: tuple[str, ...], classes: Iterable[tuple[str, ...]]) -> bool:
    """Whether an entity known by a class, which may be of one that derives from it, may belong to one of these."""

    return not lineage or any(not item or lineage[0] in item or item[0] in lineage for item in classes)


def is_passed(slot: Slot | None) -> bool:
    return slot == THIS or isinstance(slot, int)


def show(lists: Iterable[str]) -> str:
    return ", ".join(sorted(set(map(list_of, lists))))


def list_of(name: str) -> str:
    """The name of a list without the places in it."""

    return name.partition(PLACE)[0]


def way_of(name: str) -> str:
    """The same places around whatever point."""

    return name[:name.rfind("(") + 1] or name


def arguments_in(source: str) -> tuple[str, str, str]:
    """The two arguments at the beginning of a source, which ends with whatever follows their call."""

    depth, comma = 0, 0

    for index, letter in enumerate(source):
        if letter == "," and not depth:
            comma = comma or index
        elif letter == ")" and not depth:
            return source[:comma].strip(), source[comma + 1:index].strip(), source[index + 1:]

        depth += (letter in "([{") - (letter in ")]}")

    return "", "", ""


def is_plain_question(body: tuple) -> bool:
    """Whether a function only returns whether something has a value."""

    answer = body[1][0][1] if body[0] == "seq" and len(body[1]) == 1 and body[1][0][0] == "ret" else None

    while isinstance(answer, tuple) and answer[:1] == ("not",) and answer[1][:1] == ("not",):
        answer = answer[1][1]

    return isinstance(answer, tuple) and answer[:1] == ("call",) and answer[2] in ("operator bool", "has_value")


def is_variable(node) -> bool:
    return isinstance(node, tuple) and node[:1] == ("var",)


def name_of_field(node: tuple) -> str:
    """The name of a marked field with its class, as long as a lock guards it, and without for all others."""

    guarded = node[5] if not node[5].startswith(UNWATCHED) else ""
    return guarded.removeprefix(WRITTEN).removeprefix(READ_ONLY).removeprefix(MUTABLE) or node[1]


def sought_by(node):
    """What a search in a list looks for: ``list.find(value)`` or ``std::ranges::find(list, value)``."""

    if not isinstance(node, tuple) or not node or node[0] != "call":
        return None
    if node[2] == "find" and node[5]:
        return node[5][0]

    return node[5][1] if FIND_ALGORITHM.match(node[3]) is not None and len(node[5]) > 1 else None


def is_report(node: tuple) -> bool:
    """Whether a protected block only throws, which is how an assert tells what is wrong."""

    body = node[1]

    while body and body[0] == "seq" and len(body[1]) == 1:
        body = body[1][0]

    return bool(body) and body[0] == "expr" and isinstance(body[1], tuple) and body[1][0] == "throw"


def without_brackets(node):
    """The value of an expression that only wraps another one."""

    while isinstance(node, tuple) and node and node[0] == "other" and len(node[1]) == 1:
        node = node[1][0]

    return node


def is_view(node) -> bool:
    """Whether a value is a new view of a list."""

    return isinstance(node, tuple) and node[:1] == ("call",) and node[2] == node[3] and node[2] in LIST_VIEWS and bool(node[5])


def is_empty(node) -> bool:
    """Whether a value is a new one that is made of nothing."""

    value = without_brackets(node)
    return value is None or (value[0] == "call" and value[2] == value[3] and value[4] is None and not value[5])


def is_null(node) -> bool:
    """Whether an argument is a null handle."""

    value = unwrap(node, PASS_THROUGH)

    while isinstance(value, tuple) and value and value[0] == "other" and len(value[1]) == 1:
        value = unwrap(value[1][0], PASS_THROUGH)

    return value is None or (isinstance(value, tuple) and bool(value) and value[0] == "call" and value[2] == value[3] and value[2] in HANDLES and not value[5])
