"""Proof that native server code holds the lock of an entity whenever it uses the data of that entity.

The data are the fields of classes marked ``FO_LTA_ENTITY_STORAGE``, except atomic ones, those under a mutex of their own
and those marked ``FO_LTA_ANY_THREAD``, which may change only while no other thread knows the object.  Reading or writing
a field is a *demand* for cover of its object.  A function that cannot meet a demand itself passes it to its callers as a
*need* for ``this`` or a parameter, so the proof ends at the places that take locks: jobs, network handlers and script
calls.

Cover comes in two strengths.  A *held* entity has its own lock in a scope that outlives the function; nothing but the
end of that scope takes it away.  An entity covered *through* another one stays covered only while it belongs there: a
script, or another thread during a lock wait, may move it, so after a launch it has to be reached again or to be held by
``EnsureEntitySynced`` before the launch.  An entity without a holder may get one then, also one of a class that keeps
its first holder for life.  Only what this function has created and nobody else can find stays as it is.

Two entities that are locked together name each other through a *link*, an atomic pointer that any thread may compare
without a lock.  The pointer keeps nothing in memory, so whoever changes a link or uses the entity behind it needs the
lock of the object with the link.  A counted reference outlives the link; it is taken under that lock or under the mutex
that every change of the link takes as well.  A link of the type ``atomic_refcount_nptr`` has both inside, so it gives a
reference to any thread.  Cover that one end has only through the other ends together with the link.

The engine is no entity with a lock in a scope: its properties and the entities it holds are protected by the Game lock,
which code takes around each use.  A value that leads there has the cover *game*, and a demand on it asks whether the
Game lock is held at that moment, exclusively unless the data are only read.  An entity of any type may be the engine, so
the demand goes on to the callers with that question, until one of them takes the lock with ``LockForPropertyAccess``,
which does nothing for any other entity, also for one that the engine holds.  A check at run time does not tell a shared
hold of that lock from an exclusive one, so for the engine it is enough for reading only.  No scope knows of a lock taken
that way, so the block that takes it gives it back on every way out, and nobody waits for entities meanwhile.

A field or a variable with a mutex of its own asks for that mutex, in every function.  A mutex is known by the names on the
way to it, and it is held from its guard, or from the call that takes it, until the block ends or something happens to the
guard or to the way.  Whoever calls a function with ``FO_TSA_REQUIRES`` holds what it names, and a guard class of the project
holds what the bodies of all its constructors leave taken.  A constructor needs no mutex for its own object until ``this``, or
something that leads to it, goes anywhere but into a field of the object.  A destructor needs none only if that never happens,
in no method of the class, of its bases or of the classes derived from it.  A part of the object whose fields they use must not
have given itself away either.  An entity that one constructor gives away is new to none of those after it.
"""

from __future__ import annotations

import re
from collections import defaultdict
from contextlib import contextmanager
from dataclasses import dataclass, field, replace
from heapq import heapify, heappop, heappush
from typing import Callable, Iterable, Iterator, Mapping, NamedTuple

from native_source_audit.entity_lifetime_ast import BUILDING, COUNTED_LINK, LENT_WAY, LOOKERS, MUTABLE, OUTSIDE, READ_ONLY, TRUSTED, TWOFOLD, UNRESOLVED, UNWATCHED, WRITTEN
from native_source_audit.entity_lifetime_flow import (
    ACCEPTED, CHECKED_CAST, CONTAINER_WRITES, ELEMENT_ACCESS, ENTRY, FACTORIES, FUNCTION_OBJECTS, KEEP_ELEMENTS, LIST_COPY, PASS_THROUGH, REMOVERS, RESULT, TAKING, THIS,
    AnalysisLimit, Flow, Launch, Program, Protected, State, describe, is_open_callback, is_own_member, join, library_name, rank_by_calls, unwrap, variable_of, walk,
)


# What a demand asks for; every one of them asks for cover at the moment
NOW = 1
KEEP = 2  # The cover must outlive the scripts that run meanwhile
OWN = 4  # The entity must have its lock to itself, because what holds it is about to change
SHARED = 8  # Other threads can find the entity from now on, so it does not help that only this one knows it
HIDDEN = 16  # No other thread may know the entity yet, because something changes that they read without a lock
GUARD = 32  # If the engine holds the entity, the Game lock must be held
WRITE = 64  # And a shared one is not enough
USE = NOW | GUARD
CACHE = 128  # A const function writes a mutable field, so even an object that never changes needs a lock
FIRST = 256  # Asked of a holder: there must be none yet, because the class of the entity keeps the first one for life
GIVEN = 3072  # Other threads can find the entity when this is over, so one that only this thread knows needs its lock from then on
LENT = 2048  # The part of ``GIVEN`` that is left when the function has taken that lock in the scope of its caller
ITSELF = 512  # The same as ``GUARD`` for an entity that may be the engine itself, which takes that lock with ``LockForPropertyAccess``
KINDS = ("entity", "list", "storage")
ENGINE = "engine"  # Kind of a value that is the engine itself
HOLDER = "^"  # Suffix of a name that stands for the entity that holds the named one, repeated for the holder of the holder
CUT = "cut: "  # Before the cause of a need that a change of a link has made, not scripts
GONE = "~"  # Before the name of a list whose entities have just been moved somewhere else
STRAY = "?"  # Before every class of the entities that got another holder under a name that no caller has given; together they are one name
FACETS = ("", HOLDER, HOLDER * 2)
SAME = PASS_THROUGH | LIST_COPY | FUNCTION_OBJECTS
KEEP_MEMBERS = CONTAINER_WRITES | (KEEP_ELEMENTS - REMOVERS) | {"vec_add_unique_value", "vec_safe_add_unique_value"}  # What takes nothing out of a list
LIST_VIEWS = {"span", "const_span", "initializer_list"}
CALLBACKS = {"function", "move_only_function", "copyable_function"}  # Whose body is not known at the call
SYNC_CLASSES = {"SyncContext", "ScopedSyncContext"}
TAKE_ONLY = {"SyncEntities", "SyncEntity", "Sync", "Release"}
WIDEN = "WidenEntities"
TAKE_MORE = {WIDEN, "YieldLocks"}
TAKE_HOLDER = "SyncHolder"
TAKE_WORLD = "SyncWholeWorld"
RETAIN = {"EnsureEntitySynced", "EnsureEntitiesSynced"}
RETAIN_OWN = "RetainAccess"
CAPTURE_FRESH = "EnsureFreshEntitySynced"
PROBE = "IsEntityAccessValid"
CHECKS = {"ValidateEntityAccess", "ValidateAccess"}
PRIMITIVES = {*TAKE_ONLY, *TAKE_MORE, TAKE_HOLDER, TAKE_WORLD, *RETAIN, RETAIN_OWN, CAPTURE_FRESH, PROBE, *CHECKS}
TAKE_GAME = {"LockForPropertyAccessShared": 1, "LockForPropertyAccess": 2, "LockSingleton": 2}
FREE_GAME = {"UnlockForPropertyAccessShared", "UnlockForPropertyAccess", "UnlockSingleton"}
GIVES_BACK = {"LockForPropertyAccessShared": "UnlockForPropertyAccessShared", "LockForPropertyAccess": "UnlockForPropertyAccess"}  # The methods in pairs
KNOWN_CALLS = {*PRIMITIVES, *TAKE_GAME, *FREE_GAME}
READING, EXCLUSIVE = "reading", "exclusive"  # How the Game lock is held for an entity that may be the engine
GAME_SLOT = ("game", "")  # Where a function says that its caller has to hold the Game lock
LINK_CHANGES = {"store", "exchange", "operator=", "compare_exchange_strong", "compare_exchange_weak"}
LINK_CALLS = LINK_CHANGES | {"load"}
LINK_COMPARISONS = {"operator==", "operator!="}
COUNTING = {"hold_ref", "try_hold_ref", "from_addref"}  # Calls that add a reference to an entity, which has to be in memory for that
COUNTED_HANDLES = {"refcount_ptr", "refcount_nptr", "require_refcount_ptr", "copy_hold_ref"}
# Calls that look only at the pointer to an entity or put it somewhere, but do not touch the entity
ONLY_POINTER = (PASS_THROUGH | LIST_VIEWS | CONTAINER_WRITES | {"load", "store", "operator==", "operator!=", "static_pointer_cast"}) - COUNTING - COUNTED_HANDLES - {CHECKED_CAST}
MUTEX_GUARDS = {"scoped_lock", "unique_lock", "shared_lock"}
WAITS = {"wait", "wait_for", "wait_until"}  # Calls of a library that give a mutex back only until they return
KEEPS_MUTEX = {"owns_lock", "operator bool", "operator->", "operator*"}  # Methods of a guard that leave its mutex as it is
BY_HAND = {"lock": True, "try_lock": True, "lock_shared": True, "try_lock_shared": True, "unlock": False, "unlock_shared": False}  # Methods of a mutex, and whether they take it
MAPS = {"map", "unordered_map", "table"}  # Containers that make an element for an index that they have not had
CALLER = "the caller"  # Who gives back a mutex that a function promises to be called with
UNNAMED = ", and give the object a name of its own, because nobody can tell which one an element or a result is"  # What else to do about a mutex without a known way to it
SAME_OBJECT = PASS_THROUGH - TAKING  # Calls whose result is the object that they get, or leads to it
PLACE_OF_NAME = re.compile(r"@\d+:\d+[^.>-]*(?:~[\d-]+)?(?:#\d+)?")  # What sets one variable apart from others in the trees
ENDS_OR_PLACES = {"SetParent", "MarkAsDestroying", "MarkAsUnloading", "MarkAsDestroyed"}
SCRIPT_CALLS = {("Fire", "EntityEventWrapper"), ("FireEvent", "Entity"), ("Call", "ScriptFunc"), ("CallWithCompletion", "ScriptFunc")}
BOUNDARY = "Source/Scripting/"
THIS_CONTEXT, OUTER_CONTEXT = "GetCurrentOnThisThread", "GetOutermostOnThisThread"
OUTERMOST = -1  # Depth of the first lock scope of the thread, which may be any of those that the callers have opened
SETTLE_STEPS = 12  # Later passes over one body only add needs, so that the solution settles
MAX_STEPS = 40


def is_followed_path(path: str) -> bool:
    """Whether the proofs read the code of a file: the server and what it shares, but not the implementation of the locks."""

    return not any(item in path for item in (*OUTSIDE, *TRUSTED))


def _is_known(name: str) -> bool:
    """Whether the proofs know what a function does without its body, because it is a part of the locks."""

    parent, _colons, own = name.rpartition("::")
    return own in KNOWN_CALLS or parent in SYNC_CLASSES


class Cover(NamedTuple):
    """One way in which a value is, or is not, covered; a value reached on several paths has several."""

    kind: str
    name: object = ""  # Slot of an entry or through cover, else the text of the reason
    line: int = 0  # Line of the launch that an entry cover has to survive, or of the loss
    cause: str = ""
    depth: int = 0  # Nested lock scope that the cover belongs to
    game: str = ""  # How the Game lock is held here in case the entity is the engine
    engine: bool = False  # The cover counts only in case the entity is the engine
    part: bool = False  # The same is said about whatever holds the entity, so the entity itself is not the engine
    sure: bool = False  # Whoever holds the entity is not the engine either, as the class of a cast tells
    link: str = ""  # The link that named the entity: without this cover the entity may be gone from memory
    via: str = ""  # The link through which the cover itself comes, also when a reference keeps the entity in memory
    found: bool = False  # Others can find the entity by now, so it does not help the caller that only this thread has made it
    given: tuple = ()  # Slot of the entry cover that a lock of this function has replaced: the caller has given the entity

    @property
    def slot(self) -> tuple:
        """The slot whose entity this is about, or nothing for one that the caller has not given."""

        return self.name if self.kind in ("entry", "through") else self.given

    def lost(self, cause: str, line: int = 0, *, link: str = "") -> Cover:
        """What is left of it when nothing covers the entity any more."""

        return Cover("lost", cause, line, link=link, given=self.slot)


FREE = Cover("free")
NEW = Cover("new")  # Just created: no other thread can find it
INSIDE = Cover("new", "inside")  # The same as long as nobody finds another new entity that may lead to it
DATA = Cover("new", "data")  # Data made for no entity: a callback that asks them for one gets none, so there is nothing to lock
MADE = frozenset({NEW, INSIDE, DATA})
NONE = Cover("none")  # No entity at all: null, an empty list, a result that is not computed yet
ALONE = Cover("none", "alone")  # No holder for now: scripts and other threads may give the entity one
GAME = Cover("game")  # The engine or something it holds: the Game lock protects it while it is held
SAFE = ("held", "new", "free", "none")
FIXED = ("new", "free", "none", "game", "lost", "unknown")
NOTHING = frozenset({NONE})


def is_good(covers: Iterable[Cover]) -> bool:
    """Whether the covers can meet a demand at least with the help of the caller."""

    return bool(covers) and not any(item.kind in ("lost", "unknown") for item in covers)


def is_nobody(covers: Iterable[Cover]) -> bool:
    """Whether there is certainly no entity."""

    return bool(covers) and all(item.kind == "none" for item in covers)


def is_new(covers: Iterable[Cover]) -> bool:
    """Whether some path has just created the entity."""

    return any(item.kind == "new" for item in covers)


def is_asking(covers: Iterable[Cover]) -> bool:
    """Whether the caller has to provide the cover."""

    return any(item.kind in ("entry", "through") for item in covers)


def unknown(text: str) -> Cover:
    return Cover("unknown", text)


def launched(covers: frozenset[Cover], cause: str, line: int) -> frozenset[Cover]:
    """What is left after scripts ran or another thread had its turn."""

    result = set()

    for item in covers:
        if item.engine:
            # A lock taken here is still held, but a shared one that a check has found may be gone
            result.add(item._replace(game="") if item.game == READING else item)
        elif item.kind in ("covered", "through"):
            result.add(item.lost(cause, line, link=item.link))
        elif item.kind == "entry" and not item.line:
            result.add(item._replace(line=line, cause=cause))
        else:
            result.add(item)

    return frozenset(result)


def released(covers: frozenset[Cover]) -> frozenset[Cover]:
    """What is left after the Game lock, taken in case the entity is the engine, is free again."""

    # A check made meanwhile has relied on that lock
    relied = {GAME._replace(engine=True, part=item.part) for item in covers if item.kind == "covered" and item.game}
    return frozenset(item._replace(game="", part=item.part and item.kind == "game") for item in covers) | relied


def moved(covers: frozenset[Cover], cause: str, line: int) -> frozenset[Cover]:
    """The same for the holder of an entity: the entity may have a new one."""

    return frozenset(item if item.engine or (item.kind in FIXED and item.kind != "new" and item != ALONE) else item.lost(cause, line) for item in covers)


def settled_for_life(covers: frozenset[Cover], cause: str, line: int) -> frozenset[Cover]:
    """The same for the holder of an entity that keeps its first one: only one that had none may have a new one."""

    return frozenset(
        Cover("lost", cause, line) if item == ALONE else item._replace(line=line, cause=cause) if item.kind == "entry" and not item.line else item
        for item in covers
    )


def locked(kind: str, depth: int, known: Iterable[Cover]) -> frozenset[Cover]:
    """Covers by a lock that this function has taken or has found for an entity with the known ones."""

    return frozenset(Cover(kind, depth=depth, given=slot) for slot in {item.slot for item in known if item.slot} or {()})


def through(covers: frozenset[Cover]) -> frozenset[Cover]:
    """Cover of an entity that belongs to one with the given cover."""

    return frozenset(
        item._replace(kind="covered") if item.kind == "held" else item._replace(kind="through") if item.kind == "entry"
        else INSIDE if item.kind == "new" else item._replace(link="", part=item.part or item.kind == "game" or (item.kind == "covered" and bool(item.game)))
        for item in covers
    )


def linked(covers: Iterable[Cover], link: str, via: str = "") -> frozenset[Cover]:
    """The same for an entity that is named by a link, or with an empty name for one that is kept in memory anyway."""

    return frozenset(item._replace(link=link, via=via or link or item.via) if item.kind in ("covered", "through", "lost", "unknown") else item for item in covers)


def split(name: str) -> tuple[str, str]:
    """A name and the holder suffix after it."""

    base = name.rstrip(HOLDER)
    return base, name[len(base):]


class Mutex(NamedTuple):
    """A mutex that is held, by the names of the function that relies on it."""

    place: str  # The names on the way to it
    is_shared: bool = False  # Held only for reading
    guard: str = ""  # The variable or the field that gives it back, ``this`` for a guard that is at hand itself, or the caller; nothing for one that is taken by hand


def is_below(place: str, root: str) -> bool:
    """Whether a way leads through a thing, or to it."""

    return place == root or place.startswith(root + ".")


def shown(way: str) -> str:
    """The way to a mutex as the source has it."""

    return PLACE_OF_NAME.sub("", way).removeprefix("?").removeprefix("this.")


@dataclass(frozen=True)
class LockState(State):
    covers: Mapping[str, frozenset[Cover]] = field(default_factory=dict)
    members: Mapping[str, frozenset[str]] = field(default_factory=dict)  # Variables put into a list, still the same entities
    holds: Mapping[str, frozenset[str]] = field(default_factory=dict)  # Entities that an object of another kind may have inside
    also: Mapping[str, frozenset[Cover]] = field(default_factory=dict)  # A second proof for the same entity, valid until the next launch
    learned: Mapping[str, tuple] = field(default_factory=dict)  # What a remembered condition says about covers when it is true and false
    twins: Mapping[str, str] = field(default_factory=dict)  # Variables that name the holder of another one
    fixed: frozenset[str] = frozenset()  # Variables and fields whose entities keep one holder for life
    world: int = 0  # Depth of the lock scope that holds every entity, counted from one
    game: int = 0  # How the Game lock is held: not at all, shared or exclusively
    eased: frozenset[str] = frozenset()  # Entities that may be the engine, under its lock if they are
    borrowed: Mapping[tuple[str, str, int, int], bool] = field(default_factory=dict)  # Locks that no scope gives back: the entity, how it was taken, the line and the call, and whether that is so on every path
    adopted: Mapping[str, frozenset[Cover]] = field(default_factory=dict)  # Who covers an entity from now on if it was new here
    placed: frozenset[str] = frozenset()  # Entities that were given another holder here
    mutexes: frozenset[Mutex] = frozenset()  # The mutexes that are held here
    outdated: frozenset[str] = frozenset()  # Lambdas with a copy of a variable that has got another value since then
    engines: frozenset[str] = frozenset()  # Variables of the function that are the engine itself

    def is_fixed(self, name: str) -> bool:
        base = split(name)[0].removesuffix("[]")
        return base in self.fixed or ("." in base and base.rsplit(".", 1)[1] in self.fixed)

    def is_private(self, name: str) -> bool:
        """Whether a name stands for the holder of an entity that nobody else can find, and so nobody can give it another one."""

        below = name.removesuffix(HOLDER)
        covers = self.covers.get(below, frozenset())
        return bool(covers) and all(item.kind in ("new", "none") for item in covers) and (not below.endswith(HOLDER) or self.is_private(below))

    def entangled(self, roots: Iterable[str]) -> LockState:
        """New entities that may lead to each other: whoever finds one of them finds all."""

        return replace(self, covers={**self.covers, **{root: self.covers[root] - {NEW, DATA} | {INSIDE} for root in roots if {NEW, DATA} & self.covers.get(root, NOTHING)}})

    def found(self, covers: frozenset[Cover]) -> LockState:
        """A new entity got a lock, a holder or a place where others look, and with it everything that it may lead to."""

        return replace(
            self, covers={name: value | covers if INSIDE in value else value for name, value in self.covers.items()},
            also={name: value | covers if INSIDE in value else value for name, value in self.also.items()},
            adopted={name: value | covers if INSIDE in value else value for name, value in self.adopted.items()},
        )

    def forgotten(self, root: str) -> State:
        state = super().forgotten(root)
        names = tuple(root + facet for facet in FACETS)

        if any(item[0] == root for item in state.borrowed):
            state = replace(state, borrowed={(f"the former {item[0]}" if item[0] == root else item[0], *item[1:]): is_sure for item, is_sure in state.borrowed.items()})
        if any(name in state.covers for name in names) or state.members or state.holds or state.mutexes or root in state.learned or root in state.eased or state.twins:
            state = replace(
                state, mutexes=frozenset(item for item in state.mutexes if not is_below(item.place, root)),
                covers={name: value for name, value in state.covers.items() if name not in names},
                members={name: value - {root} for name, value in state.members.items() if name != root},
                holds={name: value - {root} for name, value in state.holds.items() if name != root},
                also={name: value for name, value in state.also.items() if name not in names},
                learned={name: value for name, value in state.learned.items() if name != root and not any(item in side for side in value for item in names)},
                twins={name: value for name, value in state.twins.items() if name != root and split(value)[0] != root},
                eased=state.eased - {root},
            )

        return state

    def with_covers(self, values: Mapping[str, frozenset[Cover]]) -> LockState:
        also = {name: value for name, value in self.also.items() if name not in values} if self.also else self.also
        return replace(self, covers={**self.covers, **values}, also=also)

    def for_twins(self, values: Mapping[str, frozenset[Cover]]) -> dict[str, frozenset[Cover]]:
        """The same facts under every name of the entity: a variable may stand for the holder of another one."""

        result = dict(values)
        pending = list(values) if self.twins or self.same else []

        while pending:
            name = pending.pop()
            base, facet = split(name)
            names = [other + facet for other in self.names_of(base)]

            for twin, target in self.twins.items():
                other, above = split(target)

                if base == twin:
                    names.append(target + facet)
                elif base == other and facet.startswith(above):
                    names.append(twin + facet[len(above):])

            for item in names:
                if item not in result:
                    result[item] = result[name]
                    pending.append(item)

        return result

    def proved(self, values: Mapping[str, frozenset[Cover]]) -> LockState:
        """Add proofs: one that was missing takes its place, another one waits beside what is known."""

        covers, also = dict(self.covers), dict(self.also)

        for name, value in self.for_twins(values).items():
            if not is_good(value):
                continue
            if name in covers and is_good(covers[name]):
                # A proof that asks nothing of the caller is not given up for one that may
                if value != covers[name] and any(item.kind not in SAFE for item in covers[name]) and (name not in also or is_asking(also[name])):
                    also[name] = value
            else:
                covers[name] = value

        return replace(self, covers=covers, also=also)

    def after_launch(self, roots: Iterable[str], launch: Launch) -> State:
        return super().after_launch(roots, launch).weakened(launch.name, launch.line)

    def weakened(self, cause: str, line: int) -> LockState:
        """Scripts ran, or other threads had a turn: only held entities and those that never move keep their cover."""

        change = {name: self._left_of(name, value, cause, line) for name, value in self.covers.items()}
        also = {name: value for name, value in self.also.items() if self.is_fixed(name) and ALONE not in value}
        adopted = {name: self._left_of(name, value, cause, line) for name, value in self.adopted.items()}
        return replace(self, covers=change, also=also, learned={}, adopted=adopted, twins={name: value for name, value in self.twins.items() if self.is_fixed(value)})

    def _left_of(self, name: str, value: frozenset[Cover], cause: str, line: int) -> frozenset[Cover]:
        above = split(name)[1]

        if not above:
            return value if self.is_fixed(name) else launched(value, cause, line)
        if self.is_private(name):
            return value

        # What an entity keeps for life is its own holder, not the holder of that one
        return (settled_for_life if above == HOLDER and self.is_fixed(name) else moved)(value, cause, line)

    def merged(self, other: State) -> State:
        here, there = self.of_live(), other.of_live()
        covers = {name: value | (there[name] if name in there else other.untold(name)) for name, value in here.items()}
        covers.update((name, value | self.untold(name)) for name, value in there.items() if name not in here)
        return replace(super().merged(other), covers=covers, members={
            name: self._common_members(other, name) | other._common_members(self, name) for name in {*self.members, *other.members}
        }, holds={
            name: self.holds.get(name, frozenset()) | other.holds.get(name, frozenset()) for name in {*self.holds, *other.holds}
        }, also=self._common_proofs(other), learned={
            name: value for name, value in self.learned.items() if other.learned.get(name) == value
        }, twins={
            name: value for name, value in self.twins.items() if other.twins.get(name) == value
        }, fixed=self.fixed | other.fixed, world=self.world if other.world == self.world else 0, game=min(self.game, other.game), eased=self.eased & other.eased, borrowed={
            key: self.borrowed.get(key, False) and other.borrowed.get(key, False) for key in {*self.borrowed, *other.borrowed}
        }, adopted={
            name: self.adopted.get(name, frozenset({NEW})) | other.adopted.get(name, frozenset({NEW})) for name in {*self.adopted, *other.adopted}
        }, placed=self.placed | other.placed, mutexes=self.mutexes & other.mutexes, outdated=self.outdated | other.outdated)

    def of_live(self) -> dict[str, frozenset[Cover]]:
        """Covers without the names that are null here: another path may set them, and this one needs nothing for them."""

        return {name: NOTHING if self.is_null(name) else value for name, value in self.covers.items()}

    def untold(self, name: str) -> frozenset[Cover]:
        """What a path that says nothing about a name adds to what another path knows: the entity comes from elsewhere there, unless there is none."""

        base, above = split(name)
        whole = base.removesuffix(".first").removesuffix(".second") + above

        if self.is_null(name):
            return NOTHING
        if name.startswith((STRAY, RESULT)):
            return frozenset()
        if base in self.engines:
            return frozenset({GAME})
        if whole != name and whole in self.covers:
            return self.covers[whole]

        return frozenset({unknown(f"{'the holder of ' * len(above)}{base.split('@')[0]}")})

    def is_null(self, name: str) -> bool:
        return split(name)[0].removesuffix("[]") in self.absent

    def _common_proofs(self, other: LockState) -> dict[str, frozenset[Cover]]:
        """A second proof that only one path has stands beside what the other path knows."""

        result = {}

        for name in {*self.also, *other.also}:
            here, there = (NOTHING if side.is_null(name) else side.also.get(name, side.covers.get(name, frozenset())) for side in (self, other))

            if is_good(here) and is_good(there):
                result[name] = here | there

        return result

    def _common_members(self, other: LockState, name: str) -> frozenset[str]:
        """A list has an entity for certain when both paths put it there, or when it is null on the path that did not."""

        there = other.members.get(name, frozenset())
        return frozenset(item for item in self.members.get(name, ()) if item in there or item in other.absent or is_nobody(other.covers.get(item, ())))


class Need(NamedTuple):
    level: int
    what: str
    line: int
    cause: str = ""
    via: tuple = ()  # The body of a callee and its slot, when it is the callee that asks


def add_need(needs: dict[tuple, Need], slot: tuple, item: Need) -> None:
    known = needs.get(slot)

    if known is None or item.level & ~known.level:
        needs[slot] = item if known is None else item._replace(level=known.level | item.level)


def after(cause: str) -> str:
    """What has taken away a cover before the use, for a message."""

    return f"the link that covered it was cut ({cause.removeprefix(CUT)})" if cause.startswith(CUT) else f"scripts ran ({cause or 'inside'})"


class Gap(NamedTuple):
    """A demand that nothing meets."""

    line: int
    entity: str
    what: str
    reason: str
    via: tuple = ()  # As in ``Need``


class LinkSite(NamedTuple):
    """A place that changes a link, or takes a reference through it without the lock of the object with the link."""

    link: str
    is_change: bool
    line: int
    mutexes: frozenset[str]  # Those of the same object


class LockProof:
    """Needs, results and exits of every function, computed over the whole program until nothing changes."""

    def __init__(self, program: Program) -> None:
        self.program = program
        self.needs: dict[str, dict[tuple, Need]] = {}
        self.results: dict[str, dict[str, frozenset[Cover]]] = {}  # Covers of the returned entity and of its holder
        self.exits: dict[str, dict[tuple, object]] = {}
        self.replaces: dict[str, tuple[str, int]] = {}  # Functions that drop the locks their caller had taken
        self.widens: dict[str, tuple[str, int]] = {}  # Functions that ask for more of them, and lose all if that fails
        self.waits: dict[str, tuple[str, int]] = {}  # Functions that let other threads have a turn, whatever they do to the locks of their caller
        self.cuts: dict[str, tuple[str, int]] = {}  # Functions that change a link
        self.frees: dict[str, tuple[str, int]] = {}  # Functions that free a Game lock which they have not taken themselves
        self.learns: dict[str, tuple[dict, dict]] = {}  # What a true and a false answer of a function proves about its arguments
        self.hands: dict[str, dict[tuple[int, int], dict[str, frozenset[Cover]]]] = {}  # What a function gives to a callback parameter
        self.adopts: dict[str, dict[tuple, frozenset[Cover]]] = {}  # Who covers a parameter afterwards if the caller has just created it
        self.places: dict[str, dict[tuple, frozenset[Cover]]] = {}  # Covers of the new holder of a parameter
        self.strays: dict[str, dict[tuple[str, ...], dict[str, frozenset[Cover]]]] = {}  # The same for entities that a function has found itself, by their class
        self.gaps: dict[str, list[Gap]] = {}
        self.checks: dict[str, dict[int, str]] = {}  # Run-time checks of what is proved anyway
        self.open_calls: dict[str, set[tuple[int, str, bool]]] = {}  # Lines and names of what a template leaves open and no instance shows, each with whether it gets an entity
        self.link_sites: dict[str, set[LinkSite]] = {}
        self.guards: dict[str, frozenset[Mutex]] = {}  # Constructors of guard classes with the mutexes that their objects hold
        self.movers: dict[str, set[str]] = defaultdict(set)  # Fields and outer variables by their names, with the functions that give them another value, except a constructor to its own object
        self._moving: dict[str, set[str]] = {}  # The same with everybody who calls such a function
        self.open_params: set[tuple[str, str]] = set()  # Parameters of callbacks that are called without locks
        self._bodies: dict[str, list[str]] = {}
        self._callers: dict[str, set[str]] = defaultdict(set)
        self.called_unread: set[str] = set()  # Functions that the implementation of the locks calls, which the proofs do not read
        self._index()
        self._ranks = rank_by_calls(self.needs, self._callers)
        self._find_guards()
        self._solve()

        # Needs found while results were still incomplete are not real, so they are collected again from the final ones
        self.needs = {usr: {} for usr in self.needs}
        self._solve()

        for usr, gap in (*self._link_gaps(), *self._guard_gaps()):
            self.gaps[usr].append(gap)

    def first_cover(self, function: dict) -> Cover:
        """Nobody else has an entity that is just being made, or one that ends, unless a constructor that has run before gives it away."""

        if not self.is_constructor(function["usr"]):
            return NEW

        own, lineage = function["parent"], function["classes_this"]
        makers = [item for item in map(self.program.functions.get, self.needs) if item["parent"] in lineage and self.is_constructor(item["usr"])]
        # One constructor may go on from another one of its class
        delegated = {body for node in walk(function["body"]) if node[0] == "call" and node[4] is None and node[2] == node[3] == own for body in self.bodies(node[1])}
        # Bases and the first values of fields come before the body of a constructor
        earlier = [item["usr"] for item in makers if item["implicit"] or item["parent"] != own or item["usr"] in delegated]
        ends = [self.exits.get(usr, {}).get((THIS, ""), "") for usr in earlier]
        is_told = any(item.kind != "new" for end in ends if not isinstance(end, str) for item in end)
        return unknown("an entity that an earlier constructor gives to others") if is_told else NEW

    def _find_guards(self) -> None:
        """What the constructors of guard classes take: the other methods, and whoever has such a guard, rely on it."""

        functions = self.program.functions
        guards = sorted((usr for usr in self.needs if functions[usr]["guard_this"]), key=lambda usr: self._ranks[usr])

        # One method may take the mutex for another one or give it back, and what still changes in the end is not held
        for _round in range(len(guards) + 1):
            before, self.guards = self.guards, {usr: LockFlow(self, functions[usr]).run().left_held() for usr in guards}

            if self.guards == before:
                break

        self.guards = {usr: held & before[usr] for usr, held in self.guards.items()}

    def _guard_gaps(self) -> Iterator[tuple[str, Gap]]:
        """Whoever has an object of a guard class relies on the guards in its fields, so its methods may ask them and do nothing else to them."""

        for usr in self.guards:
            owner, nodes = usr.rsplit("@F@", 1)[0], list(walk(self.program.trees_of(self.program.functions[usr])))
            fields = {item.guard for other, held in self.guards.items() if other.rsplit("@F@", 1)[0] == owner for item in held}
            known = {id(node[4]) for node in nodes if node[0] == "call" and node[2] in KEEPS_MUTEX and self.program.is_of_library(node)}
            known |= {id(node[1]) for node in nodes if node[0] == "assign"} if self.is_constructor(usr) else set()

            for node in nodes:
                if node[0] == "member" and node[2] == ("var", THIS) and f"{THIS}.{node[1]}" in fields and id(node) not in known:
                    yield usr, Gap(node[6], node[1], "this function", "is a guard that whoever has this object relies on; keep no guard in the field, take the mutex with lock and give it back with unlock")

    def held_by_guard(self, usr: str) -> frozenset[Mutex]:
        """What a method of a guard class may rely on: all that every constructor has taken."""

        owner = usr.rsplit("@F@", 1)[0]
        found = [{item._replace(guard=THIS) for item in held if is_below(item.place, THIS)} for other, held in self.guards.items() if other.rsplit("@F@", 1)[0] == owner and self.is_constructor(other)]
        return frozenset(set.intersection(*found)) if found else frozenset()

    def is_constructor(self, usr: str) -> bool:
        function = self.program.functions[usr]
        return function["owns_this"] and "~" not in function["name"]

    def leaves_held(self, usr: str, *, is_taken: bool = False) -> bool:
        """Whether a guard still holds its mutex after one of its methods, or with ``is_taken`` holds it whether it has done so before or not."""

        left = {(item.place, item.is_shared) for item in self.guards.get(usr, ()) if not item.guard or not is_taken}
        return usr in self.guards and all((item.place, item.is_shared) in left for item in self.held_by_guard(usr))

    def _link_gaps(self) -> Iterator[tuple[str, Gap]]:
        """A reference taken without the lock of the object with the link needs a mutex that every change of the link takes."""

        sites = [(usr, site) for usr, found in self.link_sites.items() for site in sorted(found, key=str)]

        for usr, taken in sites:
            for other, change in sites:
                if not taken.is_change and change.is_change and change.link == taken.link and not change.mutexes & taken.mutexes:
                    name = self.program.functions[other]["name"]
                    yield usr, Gap(taken.line, taken.link, "the new reference", f"is changed by {name} at line {change.line} without the mutex that is held here")

    def is_followed(self, function: dict) -> bool:
        return is_followed_path(function["path"])

    def disturbance(self, call: tuple) -> str:
        """What a call does to lives, holders and locks that the code around it has to know, or an empty string."""

        _kind, usr, name, parent = call[:4]
        bodies = self.bodies(usr) if usr else []

        if self.program.is_end(call):
            return "ends an entity"
        if (name == "SetParent" and parent == "ServerEntity") or any(self.places.get(body) for body in bodies):
            return "gives an entity another holder"
        if name == TAKE_WORLD or (parent in SYNC_CLASSES and name in TAKE_ONLY | TAKE_MORE | {TAKE_HOLDER}) or any(body in table for body in bodies for table in (self.replaces, self.waits)):
            return "takes or gives away locks"

        return "changes a link" if any(body in self.cuts for body in bodies) else "frees the Game lock" if any(body in self.frees for body in bodies) else ""

    def effect(self, usr: str, *, is_copy: bool = False) -> str:
        """What a function does that whoever runs it has to know, or an empty string; what a copy reads is known where it is made."""

        if self.program.runs_scripts(usr):
            return f"runs scripts ({self.program.launch_path(usr)})"
        if self.program.reaches_end(usr):
            return "ends entities"

        for body in self.bodies(usr):
            if any(body in table for table in (self.replaces, self.waits, self.cuts, self.frees)):
                return "changes who is locked"

            need = next((item for item in self.needs[body].values() if item.level & ~GIVEN), None) if not is_copy else None

            if need is not None:
                return f"needs a lock for {need.what}"

        return ""

    @staticmethod
    def is_boundary(function: dict) -> bool:
        """Code that receives entities straight from scripts and has to check them at run time."""

        return function["export"] or BOUNDARY in function["path"]

    def targets(self, usr: str) -> set[str]:
        """Every function that a call may run: the one that it names and what overrides it."""

        seen = {self.program.resolve(usr), *self.program.constructors(usr)}
        queue = [*seen]

        while queue:
            for item in self.program.derived.get(queue.pop(), ()):
                if item not in seen:
                    seen.add(item)
                    queue.append(item)

        return seen

    def bodies(self, usr: str) -> list[str]:
        """Every body of them that the proofs have read."""

        if usr not in self._bodies:
            self._bodies[usr] = sorted(item for item in self.targets(usr) if item in self.needs)

        return self._bodies[usr]

    def is_told(self, node: tuple, place) -> bool:
        """Whether a change is that of a method which the proofs have read, so that they see there which parts of the object it changes."""

        return node[0] == "call" and place is node[4] and bool(self.bodies(node[1]))

    def moves(self, usr: str, name: str) -> bool:
        """Whether a function, or one that it calls, gives a field or an outer variable of this name another value."""

        if name not in self._moving:
            self._moving[name], pending = set(), [*self.movers.get(name, ())]

            while pending:
                other = pending.pop()

                if other not in self._moving[name]:
                    self._moving[name].add(other)
                    pending.extend(self._callers[other])

        return not self._moving[name].isdisjoint(self.bodies(usr))

    def unread_body(self, usr: str) -> str:
        """A function that a call may run and whose body is in no parsed file, unless the proofs know what it does.

        They know the lock functions by their names.  A mark tells that a function runs scripts, but not what it does with locks.
        """

        for item in sorted(self.targets(usr)):
            places = self.program.declarations.get(item, {}).values() if self.program.resolve(item) not in self.program.functions else ()

            # A pure function needs a body of its own only while nobody else has one for it
            if any(place["definition"] or (place["pure"] and self.bodies(usr)) for place in places):
                continue
            if any(is_followed_path(place["path"]) and not _is_known(place["name"]) for place in places):
                return item

        return ""

    def need(self, usr: str) -> dict[tuple, Need]:
        result: dict[tuple, Need] = {}

        for body in self.bodies(usr):
            for slot, item in self.needs[body].items():
                add_need(result, slot, item._replace(via=(body, slot)))

        return result

    def way(self, via: tuple) -> list[tuple[dict, Need]]:
        """The functions from a callee that asks for a lock down to the one that uses the data itself, each with its need."""

        found, seen = [], set()

        while via and via not in seen and via[1] in self.needs[via[0]]:
            seen.add(via)
            found.append((self.program.functions[via[0]], self.needs[via[0]][via[1]]))
            via = found[-1][1].via

        return found

    def is_unseen(self, usr: str) -> bool:
        """Engine code whose body is in no parsed file, so it may touch any data of the object."""

        return self.program.callees.get(usr, {}).get("owner") == "audited" and self.program.resolve(usr) not in self.program.functions and not self.bodies(usr)

    def is_called(self, usr: str) -> bool:
        return bool(self._callers.get(usr))

    def is_foreign(self, usr: str) -> bool:
        """Whether a library may call a function, because that is a method which the library declares."""

        return any(item in self.program.called_by_libraries for item in self.program.ancestors(usr))

    def callers(self, usr: str) -> list[str]:
        return sorted(self._callers.get(usr, ()))

    def unmet(self, usr: str) -> dict[tuple, Need]:
        """Needs of a function that no analyzed caller can meet.

        The bridges check at run time only the receiver of a script method; the method itself answers for its other
        arguments, for the holders of all of them and for what scripts it runs may take away.  A function used as a value
        may be called from anywhere, like a method that a library or the implementation of the locks calls, and one like the
        main one, which no analyzed code calls and nobody tells the engine, has nobody to take the Game lock for it.
        """

        function, needs = self.program.functions[usr], self.needs.get(usr, {})

        if function["export"]:
            # A receiver that may be the engine comes without the Game lock, as the engine itself does; other threads know whatever a script has
            checked = USE | SHARED | GIVEN | WRITE | CACHE
            return {slot: item for slot, item in needs.items() if item.level & ~(checked if slot in ((THIS, ""), (0, "")) else GIVEN)}

        if usr in self.program.taken or usr in self.called_unread or self.is_foreign(usr):
            # Whoever calls a function that nobody here can name takes a new entity for one that others know from then on
            return {slot: item for slot, item in needs.items() if item.level & ~GIVEN}

        is_program = not function["parent"] and not any(kind in (*KINDS, ENGINE) for _name, kind in function["params"])
        return {GAME_SLOT: needs[GAME_SLOT]} if GAME_SLOT in needs and is_program and not self.is_called(usr) else {}

    def uses_data(self, usr: str) -> bool:
        """Whether a method uses the data that the lock of its own entity protects."""

        need = self.needs.get(usr, {}).get((THIS, ""))
        return need is not None and need.level & USE == USE

    def sensitive_names(self) -> set[str]:
        """Names of fields and functions that nobody may use without knowing whose they are."""

        functions = self.program.functions
        names = {*KNOWN_CALLS}
        names |= {functions[usr]["name"] for usr, needs in self.needs.items() if needs or usr in self.replaces or functions[usr]["before_destruction"]}
        names |= {functions[usr]["name"] for usr in self.program.effects if usr in functions}
        names |= {
            node[1] for function in functions.values() for node in walk(function["body"]) if node[0] == "member" and node[5]
        }
        return {name.rsplit("::", 1)[-1] for name in names}

    def flow(self, function: dict, *, silent: bool = False, unchecked: Iterable[str] = ()) -> LockFlow:
        return LockFlow(self, function, silent=silent, unchecked=unchecked)

    def _index(self) -> None:
        for usr, function in self.program.functions.items():
            if self.is_followed(function):
                self.needs[usr] = {}

        for function in self.program.functions.values():
            if any(path in function["path"] for path in TRUSTED):
                self.called_unread.update(body for node in walk(self.program.trees_of(function)) if node[0] == "call" and node[1] for body in self.bodies(node[1]))

        for usr in self.needs:
            function = self.program.functions[usr]
            unit, own = self.program.units[function["unit"]], {THIS, *(name for name, _kind in function["params"])}
            changed: set[str] = set()

            for node in walk(self.program.trees_of(function)):
                own.update(node[1:2] if node[0] == "decl" else ())
                changed.update(
                    place[1] for place in self.program.changed_by(unit, node)
                    if isinstance(place, tuple) and place[0] in ("var", "member") and not self.is_told(node, place) and not (function["owns_this"] and place[2:3] == (("var", THIS),))
                )

                for key in _open_callbacks(self.program, unit, node):
                    self.open_params.update((unit.path, name) for name, _kind in unit.lambdas[key]["params"])
                if node[0] == "call" and node[1]:
                    for body in self.bodies(node[1]):
                        self._callers[body].add(usr)

            for name in changed - own:
                self.movers[name].add(usr)

    def _solve(self) -> None:
        self._settle(self.needs, SETTLE_STEPS)

    def _settle(self, changed: Iterable[str], settle_steps: int) -> dict[str, int]:
        """Read functions, and whoever calls one whose answers have changed, until nothing changes."""

        queue = [(self._ranks[usr], usr) for usr in changed]
        heapify(queue)
        waiting = {usr for _rank, usr in queue}
        steps: dict[str, int] = defaultdict(int)

        while queue:
            _rank, usr = heappop(queue)
            waiting.discard(usr)
            steps[usr] += 1

            if steps[usr] > MAX_STEPS:
                raise AnalysisLimit(f"The locks of {self.program.functions[usr]['name']} did not settle")
            if self._step(usr, settle=steps[usr] > settle_steps):
                for caller in self.callers(usr):
                    if caller not in waiting:
                        waiting.add(caller)
                        heappush(queue, (self._ranks[caller], caller))

        return steps

    ANSWERS = ("needs", "results", "exits", "replaces", "widens", "waits", "cuts", "frees", "learns", "hands", "adopts", "places", "strays")  # What the callers of a function go by
    TABLES = (*ANSWERS, "gaps", "checks")

    def _answers(self, usr: str) -> tuple:
        return tuple(getattr(self, name).get(usr) for name in self.ANSWERS)

    def save(self) -> dict[str, dict]:
        return {name: dict(getattr(self, name)) for name in self.TABLES}

    def restore(self, saved: dict[str, dict]) -> None:
        for name, table in saved.items():
            setattr(self, name, table)

    def fails_after(self, usr: str, settle_steps: int) -> bool:
        """Whether a change of one body leaves something unproved in it or in whoever calls it.

        A function that nobody calls here has nobody to ask for a lock, but it asks: another configuration may have its callers.
        """

        before, asked = {name: set(found) for name, found in self.gaps.items()}, dict(self.needs)
        steps = self._settle([usr], settle_steps)
        return any(set(self.gaps[item]) - before.get(item, set()) or self.unmet(item) or (self.is_unused(item) and self._asks_more(item, asked[item])) for item in steps)

    def is_unused(self, usr: str) -> bool:
        """Whether nobody calls a function, as far as the analysis sees, and nobody else is known to."""

        is_open = self.program.functions[usr]["export"] or usr in self.program.taken or usr in self.called_unread or self.is_foreign(usr)
        return not is_open and not self.is_called(usr)

    def _asks_more(self, usr: str, before: dict[tuple, Need]) -> bool:
        return any(item.level & ~(before[slot].level if slot in before else 0) for slot, item in self.needs[usr].items())

    def _step(self, usr: str, *, settle: bool) -> bool:
        function = self.program.functions[usr]
        unit = self.program.units[function["unit"]]
        flow = LockFlow(self, function)
        flow.run()
        gaps, checks, useful, visited, opened, sites = [*flow.gaps], {**flow.checks}, {*flow.useful_checks}, flow.visited_lambdas, flow.open_calls, flow.link_sites

        for key in unit.later(function, visited):
            kept = LockFlow(self, function)
            kept.run_deferred(key)
            gaps.extend(kept.gaps)
            opened |= kept.open_calls
            sites |= kept.link_sites

            for place, covers in kept.handed.items():
                known = flow.handed.setdefault(place, {facet: set() for facet in FACETS})

                for facet, value in covers.items():
                    known[facet] |= value

            checks.update(kept.checks)
            useful |= kept.useful_checks
            visited |= kept.visited_lambdas | {key}

        # A need that an earlier pass had only because its callees were not known yet is dropped
        needs = dict(self.needs[usr]) if settle else {}

        for slot, item in flow.needs.items():
            add_need(needs, slot, item)

        before = self._answers(usr)
        self.hands[usr] = {place: {facet: frozenset(item) for facet, item in covers.items()} for place, covers in flow.handed.items()}
        self.learns[usr] = (flow.learned(flow.on_true), flow.learned(flow.on_false))
        self.needs[usr], self.results[usr], self.exits[usr] = needs, {facet: frozenset(item) or NOTHING for facet, item in flow.result.items()}, flow.exits()
        self.gaps[usr], self.checks[usr], self.adopts[usr], self.places[usr] = list(dict.fromkeys(gaps)), {check: entity for check, entity in checks.items() if check not in useful}, flow.adoptions(), flow.placements()

        self.strays[usr], self.open_calls[usr], self.link_sites[usr] = flow.strays(), opened, sites

        for table, found in ((self.replaces, flow.replaced), (self.widens, flow.widened), (self.waits, flow.turned), (self.cuts, flow.parted), (self.frees, flow.freed)):
            if found is not None:
                table[usr] = found

        return self._answers(usr) != before


class LockFlow(Flow):
    """One pass over one body that follows who covers every entity."""

    state_type = LockState

    def __init__(self, proof: LockProof, function: dict, *, silent: bool = True, unchecked: Iterable[str] = ()) -> None:
        super().__init__(proof.program, function, silent=silent, unchecked=unchecked)
        self.proof = proof
        self.boundary = proof.is_boundary(function)
        self.needs: dict[tuple, Need] = {}
        self.gaps: list[Gap] = []
        self.checks: dict[int, str] = {}
        self.open_calls: set[tuple[int, str, bool]] = set()
        self.link_sites: set[LinkSite] = set()
        self.useful_checks: set[int] = set()  # Checks that some pass over a loop or a lambda could not do without
        self.result: dict[str, set[Cover]] = {facet: set() for facet in FACETS}
        self.handed: dict[tuple[int, int], dict[str, set[Cover]]] = {}
        self.replaced: tuple[str, int] | None = None
        self.widened: tuple[str, int] | None = None
        self.turned: tuple[str, int] | None = None
        self.parted: tuple[str, int] | None = None
        self.freed: tuple[str, int] | None = None
        self._fresh: State | None = None  # Right after a lock for properties was taken; a failure to take it leaves nothing to give back
        self.depth = 0
        self._scopes: dict[str, int | None] = {name: 0 for name, kind in function["params"] if kind == "scope"}  # Variables that name a lock scope, with its depth if that is known
        self._games: dict[int, int] = {}  # What was held of the Game lock when each lock scope of this function was opened
        self._engine_locks: set[str] = set()  # Variables that stand for the lock of the engine
        self._mutexes: dict[str, frozenset[Mutex]] = {}  # Guards with what each of them holds
        self._promised: frozenset[Mutex] = frozenset()  # What whoever runs the lambda at hand holds for it
        self._bound: dict[str, str] = {}  # Fields of a new object with what they lead to
        self._ways_to_read: set[int] | None = None  # Uses of fields that show the way to a part of them, and only to read it there
        self._late: list[tuple] = []  # Addresses of data in a constructor of a guard that takes the mutex only afterwards
        self._blocks: list[tuple[int, int, frozenset[str], frozenset[Mutex], dict]] = []  # The lock scope, the Game lock, the eased entities, the mutexes and what has to be given back at the start of each open block
        self._callee_scope: int | None = None  # The lock scope in which engine code runs the callback that is being read
        self._emptied: list[dict[tuple[str, int], int]] = []  # For each open block that an exception may stop halfway the calls that have emptied a lock scope, with its depth
        self._world_keys: set[str] = set()  # Lambdas that a callee runs while it holds the whole world
        self._later = False  # Whether the body runs later, when nobody has taken a lock for it
        self._now = False  # Whether the covers in question have to last only until the next launch
        self._slots: dict[str, tuple] = {}
        self._ends: list[State] = []
        self._lambda_results: list[dict[str, set[Cover]]] = []
        self._lambda_values: dict[str, dict[str, frozenset[Cover]]] = {}
        self._again_covers: dict[str, dict[str, frozenset[Cover]]] = {}  # What lambdas that call themselves pass to a parameter
        self._closure_results: dict[tuple[str, int], dict[str, frozenset[Cover]]] = {}  # By the lambda and the call
        self._narrowed: set[str] = set()  # Variables that are null also when the holder they ask for is of another class
        self._lambda_source: dict[str, frozenset[Cover]] = {
            facet: frozenset({unknown("the holder of a callback argument") if facet else Cover("covered")}) for facet in FACETS
        }
        covers: dict[str, frozenset[Cover]] = {}

        if function["storage_this"]:
            self._name_slot(covers, THIS, (THIS, ""))

            if function["owns_this"]:
                covers[THIS] = frozenset({proof.first_cover(function)})

        for index, (name, kind) in enumerate(function["params"]):
            if kind in KINDS:
                self._name_slot(covers, name, (index, ""))

            if kind == "list":
                covers.update({name + "[]" + facet: covers[name + facet] for facet in FACETS})

        for (index, name), root in function.get("_fields", ()):
            self._name_slot(covers, root, (index, "." + name))

        entry = self._entry
        self._entry = self.state_type(
            entry.unchecked, entry.absent, entry.owned, entry.facts, covers=covers, fixed=self._fixed_names(), world=int(function["world_locked"]), engines=self._engine_names(),
            mutexes=self.promised_mutexes(function),
        )

        if function["guard_this"] and not self._makes_guard():
            # A method that takes the mutex by hand is called without it
            taken = {(item.place, item.is_shared) for item in proof.guards.get(function["usr"], ()) if not item.guard}
            self._entry = replace(self._entry, mutexes=self._entry.mutexes | {item for item in proof.held_by_guard(function["usr"]) if (item.place, item.is_shared) not in taken})

    def _fixed_names(self) -> frozenset[str]:
        return frozenset(self.unit.fixed | ({THIS} if self.function["fixed_this"] else set()))

    def _engine_names(self) -> frozenset[str]:
        if "_engines" not in self.function:
            names = {node[1] for node in walk(self.trees()) if node[0] == "var"}
            self.function["_engines"] = frozenset(name for name in {THIS, *names} if self._kind_of_variable(name) == ENGINE)

        return self.function["_engines"]

    def _name_slot(self, covers: dict[str, frozenset[Cover]], root: str, slot: tuple) -> None:
        for facet in FACETS:
            self._slots[root + facet] = (slot[0], slot[1] + facet)
            covers[root + facet] = frozenset({Cover("entry", self._slots[root + facet])})

    def run(self) -> Flow:
        end = self.statement(self.function["body"], self._entry)

        if end is not None:
            self._ends.append(end)
            self.on_true, self.on_false = join(self.on_true, end), join(self.on_false, end)

        for node in self._late:
            for state in self._ends:
                self.demand_mutex(node, state, is_late=True)

        return self

    def _makes_guard(self) -> bool:
        """Whether the function at hand is a constructor of a guard class."""

        return self.function["guard_this"] and self.proof.is_constructor(self.function["usr"])

    def left_held(self) -> frozenset[Mutex]:
        """The mutexes that are held when the function is left, by the names of its parameters as well as by those of its object."""

        held = frozenset.intersection(*(state.mutexes for state in self._ends)) if self._ends else frozenset()
        # What a variable or the caller gives back is not held by the object
        held = frozenset(item for item in held if not item.guard or is_below(item.guard, THIS))
        pairs = [pair for name, source in self._bound.items() if source for pair in ((name, source), (source, name))]
        return held | {item._replace(place=other + item.place[len(name):]) for item in held for name, other in pairs if is_below(item.place, name)}

    def run_deferred(self, key: str, *, world: bool = False) -> Flow:
        """A callback kept for later: whoever calls it covers its arguments, nobody covers what it captured."""

        entry = self.unit.lambdas[key]
        self.gaps.extend(Gap(entry["line"], shown(way), "a lambda", "is held by nobody when the lambda runs later") for way in sorted({way for way, _is_shared in entry["mutexes"]}))
        params = {name for name, kind in entry["params"] if kind in KINDS and (self.unit.path, name) not in self.proof.open_params}
        names = self.unit.captured(key) | {name for name, _kind in entry["params"]}
        self._scopes = {name: 0 for name, kind in entry["params"] if kind == "scope"}
        covers: dict[str, frozenset[Cover]] = {}

        for name in names:
            given = Cover("covered", game=READING if self.may_be_engine(name, None) else "")
            value = frozenset({given if name in params else unknown("captured by a callback that runs later")})
            covers.update(dict.fromkeys({*self.entities_of([name]), *([name] if self._kind_of_variable(name) == "storage" else [])}, value))

        self._tracked = set(covers)
        self._aliases = {}
        self._slots = {}
        self._later = not world
        stored = Launch(0, "the function that stored this callback", "")
        captured = {name: stored for name in covers if variable_of(name) not in params and not world}
        self.statement(entry["body"], self.state_type(captured, covers=covers, fixed=self._fixed_names(), world=int(world), engines=self._engine_names(), mutexes=self.promised_mutexes(entry)))
        return self

    def exits(self) -> dict[tuple, object]:
        """What a call leaves of ``this`` and every parameter.

        ``'held'``; ``'guarded'`` when that is so for every entity but the engine; ``'same'`` when the function holds the entity itself before scripts run, so nothing changes for the caller;
        ``'kept'`` when only the caller can have held it meanwhile; or the cover of a new value.
        """

        result: dict[tuple, object] = {}

        for root, slot in self._slots.items():
            if slot[1]:
                continue

            left = frozenset().union(*(state.covers.get(root, frozenset({unknown("?")})) for state in self._ends))
            covers = frozenset(item._replace(given=()) for item in left)

            if root in self.rebound:
                # What a parameter names now is nothing that the caller knows, unless the caller gave the variable itself
                if slot[0] in self.function["outputs"]:
                    result[slot] = self.exported(left)
            elif Cover("held") in covers and all(item in (Cover("held"), NONE) or (item.engine and item.name == slot) for item in covers):
                result[slot] = "held" if covers <= {Cover("held"), NONE} else "guarded"
            elif all(item in (Cover("held"), NONE) or (item.kind == "entry" and item.name == slot) for item in covers):
                result[slot] = "kept" if any(item.line for item in covers) else "same"
            else:
                result[slot] = self.exported(left)

        return result

    def adoptions(self) -> dict[tuple, frozenset[Cover]]:
        result = {}

        for root, slot in self._slots.items():
            covers = frozenset().union(*(state.adopted.get(root, frozenset({NEW})) for state in self._ends))

            if covers - {NEW} and root not in self.rebound:
                result[slot] = self.exported(covers)

        return result

    def placements(self) -> dict[tuple, frozenset[Cover]]:
        """Who covers the holder of ``this`` and of every parameter that got another one."""

        return {
            slot: self.exported(frozenset().union(*(state.covers.get(root, frozenset({unknown("?")})) for state in self._ends)))
            for root, slot in self._slots.items()
            if slot[1].endswith(HOLDER) and split(root)[0] not in self.rebound and any(split(root)[0] in state.placed for state in self._ends)
        }

    def strays(self) -> dict[tuple[str, ...], dict[str, frozenset[Cover]]]:
        """Who covers the entities, and their holders, that got another holder and that the caller may know by names of its own."""

        result: dict[tuple[str, ...], dict[str, frozenset[Cover]]] = defaultdict(dict)

        for state in self._ends:
            for name, covers in state.covers.items():
                if name.startswith(STRAY):
                    base, facet = split(name)
                    known = result[tuple(filter(None, base.split(STRAY)))]
                    known[facet] = known.get(facet, frozenset()) | self.exported(covers)

        return dict(result)

    def learned(self, state: State | None) -> dict[tuple, frozenset[Cover]]:
        """What is known about ``this`` and the parameters after a certain answer beyond what the caller knows anyway."""

        result: dict[tuple, frozenset[Cover]] = {}

        for root, slot in self._slots.items():
            covers = state.also.get(root, state.covers.get(root, frozenset())) if state is not None else frozenset()

            if split(root)[0] in self.rebound or not is_good(covers) or any(item.kind == "held" or item.name == slot or item.depth > 0 for item in covers):
                continue
            if slot[1].endswith(HOLDER) or any(item.kind not in SAFE for item in covers):
                result[slot] = covers

        return result

    # What a condition says about the locks

    def remember(self, name: str, known: State, yes: State | None, no: State | None) -> State:
        if name in self.unit.addressed:
            return known

        state = super().remember(name, known, yes, no)
        sides = tuple({
            key: value for values in ((side.covers, side.also) if side is not None else ()) for key, value in values.items()
            if is_good(value) and value != known.covers.get(key)
        } for side in (yes, no))

        if not any(sides):
            return state

        return replace(state, learned={**state.learned, name: sides}, facts={name: (frozenset(), frozenset()), **state.facts})

    def recall(self, name: str, state: State) -> tuple[State, State]:
        yes, no = super().recall(name, state)
        sides = state.learned.get(name)
        return (yes.proved(sides[0]), no.proved(sides[1])) if sides else (yes, no)

    @staticmethod
    def exported(covers: Iterable[Cover]) -> frozenset[Cover]:
        """Covers as the caller sees them: a nested lock scope of this function has ended by then."""

        # A lock taken here in case the entity is the engine goes with the function, and what a check has found stays
        kept = {item for item in covers if item.kind == "covered" and item.game == READING}
        return frozenset(
            unknown("released with a nested lock scope")._replace(given=item.slot) if item.kind in ("held", "covered") and item.depth > 0 else item
            for item in kept | released(covers - kept)
        )

    # Values

    def covers_of(self, node, state: State, facet: str = "") -> frozenset[Cover]:
        """Who covers the value, or with ``HOLDER`` the entity that holds it; ``NOTHING`` for null, empty for a value that is no entity."""

        given, node = node, unwrap(node, SAME)

        if isinstance(node, list):
            return frozenset().union(*(self.covers_of(item, state, facet) for item in node))
        if not isinstance(node, tuple) or not node:
            return NOTHING

        root = self.root(given) or self.root(node)

        if root is not None and root in state.absent:
            return NOTHING
        if self.kind_of(node) == ENGINE:
            # A handle of the engine made of an entity stands for that entity
            return state.covers.get(f"{root}{facet}", frozenset({GAME})) if root is not None else frozenset({GAME})
        if state.world and self.kind_of(node) in KINDS:
            return locked("held", state.world - 1, self.covers_of(given, replace(state, world=0), facet))

        # A part of a pair belongs to the container of the pair
        for name in (root, root.rsplit(".", 1)[0]) if root is not None and root.endswith((".first", ".second")) else (root,):
            if name is not None and name + facet in state.covers:
                known = state.covers[name + facet]
                return self.chosen(name + facet, known, state) if self._now else known

        result = self._covers_of_node(node, state, facet)

        if result or not self._gives_entity(given):
            return result

        return frozenset({unknown(f"the holder of {self.name_of(node)}" if facet else self.name_of(node))})

    def _gives_entity(self, node) -> bool:
        """Whether an expression is an entity or a list, or what an accessor around it makes of it."""

        while isinstance(node, tuple) and node and node[0] == "call" and node[2] in SAME:
            if node[7] in ("entity", "list"):
                return True

            node = node[4] if node[4] is not None and node[2] != "from_addref" else node[5][0] if node[5] else None

        return self.kind_of(node) in KINDS

    def holder_of(self, node, state: State) -> frozenset[Cover]:
        return self.covers_of(node, state, HOLDER)

    def covers_now(self, node, state: State, facet: str = "") -> frozenset[Cover]:
        """The best cover until the next launch, which is all that matters for what belongs to the entity."""

        saved, self._now = self._now, True
        known = self.covers_of(node, state, facet)
        self._now = saved
        name = self.name_in_state(node)
        return self.chosen(name + facet, known, state) if name is not None else known

    def name_in_state(self, node) -> str | None:
        """The name under which the state keeps the value, also when the value is a part or the holder of a named entity."""

        root = self.root(node)
        node = unwrap(node, SAME)

        while root is None and isinstance(node, tuple) and node[0] == "member" and self.is_part(node):
            root, node = self.root(node[2]), unwrap(node[2], SAME)

        return root if root is not None else self.name_of_holder(node)

    def is_part(self, node: tuple) -> bool:
        """Whether a member belongs to its object, so what covers the object covers it too."""

        _kind, name, base, _quiet, kind, guarded, _line, source = node
        guarded = guarded and not guarded.startswith(UNWATCHED)

        if kind == "storage" or name in ("first", "second"):
            return True

        return source not in ("owner", "link", "holder", "near", "free") and kind not in KINDS and (bool(guarded) or self.kind_of(base) not in ("entity", "storage"))

    def second_proofs(self, name: str, value, state: State) -> dict[str, frozenset[Cover]]:
        """The second proofs of a value, for the variable that it is given to."""

        if not state.also:
            return {}

        # The value may be a part of an entity, so it is looked at with every second proof in its place
        other = replace(state, covers={**state.covers, **state.also})
        second = {facet: self.covers_of(value, other, facet) for facet in FACETS}
        return {name + facet: covers for facet, covers in second.items() if is_good(covers) and covers != self.covers_of(value, state, facet)}

    def chosen(self, name: str, known: frozenset[Cover], state: State) -> frozenset[Cover]:
        return self.cheaper(known, state.also.get(name), state)

    def cheaper(self, known: frozenset[Cover], other: frozenset[Cover] | None, state: State) -> frozenset[Cover]:
        """Of two proofs the one that asks less of the caller."""

        return other if other and self.price(other, state) < self.price(known, state) else known

    def price(self, covers: frozenset[Cover], state: State) -> list[int]:
        """What a proof costs until the next launch, the worst first: nothing, a need the caller has to meet anyway, a new need, or it proves nothing."""

        def price(item: Cover) -> int:
            if item.kind in ("lost", "unknown"):
                return 5
            if item.kind == "game" and not state.game and not state.world and not item.game:
                return 4
            if item.kind not in ("entry", "through"):
                return 0

            level = USE | KEEP if item.line else USE
            return 1 if item.name in self.needs and not level & ~self.needs[item.name].level else 3 if item.line else 2

        return sorted({price(item) for item in covers}, reverse=True) or [5]

    def _covers_of_node(self, node: tuple, state: State, facet: str) -> frozenset[Cover]:
        kind = node[0]

        if kind == "member":
            return self._covers_of_member(node, state, facet)
        if kind == "cond":
            return self.covers_of([node[2], node[3]], state, facet)
        if kind in ("and", "or"):
            return self.covers_of([node[1], node[2]], state, facet)
        if kind == "other":
            return self.covers_of(node[1], state, facet)
        if kind == "record":
            return self.covers_of([value for _name, value in node[1]], state, facet)

        return self._covers_of_call(node, state, facet) if kind == "call" else frozenset()

    def _covers_of_member(self, node: tuple, state: State, facet: str) -> frozenset[Cover]:
        _kind, name, base, _quiet, kind, guarded, _line, source = node
        has_mutex = guarded.startswith(UNWATCHED) and f" {TWOFOLD}" not in guarded
        guarded = guarded and not guarded.startswith(UNWATCHED)

        # The properties of an entity belong to the entity, and a pair belongs to its container
        if name in ("first", "second"):
            return self.covers_of(base, state, facet)
        if kind == "storage":
            # A mutex of its own protects the data of a class of entities wherever they are
            return frozenset({FREE}) if has_mutex else self.covers_of(base, state, facet) or frozenset({FREE})
        if source == "owner" and kind == "entity" and self.kind_of(base) == "storage":
            return self.covers_of(base, state, facet)  # The entity whose data this object keeps
        if source == "link":
            # Entities that are locked together, and neither holds the other
            return frozenset({unknown(f"the holder of {name}")}) if facet else linked(self.held_by(base, self.covers_now(base, state)), name)
        if source == "owner":
            return self.covers_now(base, state, facet.removeprefix(HOLDER)) if facet else self.held_by(base, self.covers_now(base, state))
        if source == "holder":
            return self.covers_of(base, state, facet + HOLDER)
        if source == "near":
            return self.covers_now(base, state, facet) if facet else self._covers_of_neighbours(name, base, state)
        if source == "free":
            return frozenset({FREE})

        if kind in KINDS:
            return frozenset({unknown(f"field {name}")})
        if not guarded and self.kind_of(base) in ("entity", "storage", ENGINE):
            return frozenset({FREE})  # A field that is safe without the lock of the entity has its own protection

        # Any other part of an entity leads to what the entity keeps in it
        return self.covers_of(base, state, facet)

    def _covers_of_neighbours(self, name: str, base, state: State) -> frozenset[Cover]:
        """Neighbours have the holder in common; without one nothing covers them together."""

        held = self.covers_now(base, state, HOLDER)

        if ALONE in held or (NONE in held and NONE not in self.covers_now(base, state)):
            held = held - {ALONE, NONE} | {unknown(f"{name} of an entity without a holder")}

        return through(held)

    def _covers_of_call(self, node: tuple, state: State, facet: str) -> frozenset[Cover]:
        _kind, usr, name, parent, target, arguments, _line, returns = node
        fresh = frozenset({ALONE if facet else NEW})

        if name in FACTORIES or self.program.callees.get(usr, {}).get("snapshot"):
            return fresh if facet or name not in FACTORIES else self.made_by(node)
        if target is not None and (name in ELEMENT_ACCESS or (name == "GetEntity" and self.kind_of(target) == "storage")):
            return self.covers_of(target, state, facet)
        if name == parent and returns == "storage":
            given = [item for item in arguments if self.kind_of(item) in KINDS]
            return self.covers_of(given, state, facet) if given else frozenset({ALONE if facet else DATA})
        if name == "operator()":
            keys = self.closure_keys(target, usr)

            if keys:
                return self._results_of(keys, node, facet)

        callee = self.program.callees.get(usr, {})
        label = f"the {'holder of the ' if facet else ''}result of {f'{parent}::{name}' if parent else name}"

        if returns in KINDS and self.is_unknown_callback(node):
            return frozenset({unknown(label)})

        if callee.get("holder_cover"):
            held = target if self.kind_of(target) in KINDS else arguments[0] if arguments else None
            return self.covers_of(held, state, facet + HOLDER)

        bodies = self.proof.bodies(usr) if usr else []

        results = frozenset().union(*(self.proof.results.get(body, {}).get(facet, NOTHING) for body in bodies))

        if bodies:
            return self.translate(results, node, state, label) if returns in KINDS or results - NOTHING else frozenset()
        if callee.get("owner") == "audited" and returns in KINDS and not (callee.get("template") and target is not None and self.kind_of(target) not in KINDS):
            if facet or not self.program.provides_cover(usr):
                return frozenset({unknown(label)})

            return through(self.covers_now(target, state)) if target is not None else frozenset({Cover("covered", depth=self.depth)})

        # A container or a view hands out what it was built from, or what a lambda has made of that
        given = self.covers_of(target, state, facet) if target is not None else frozenset()

        if given - NOTHING:
            given |= self.covers_of([item for item in arguments if self.kind_of(item) in KINDS], state, facet) if arguments and name not in LOOKERS else frozenset()
        else:
            # Out of nulls and numbers only a constructor makes a value that certainly has no entity
            known = self.covers_of(list(arguments), state, facet) if arguments else NOTHING
            given = known if known - NOTHING or name == parent or name in BUILDING else frozenset()

        return given | self._results_of(self.givers(node), node, facet)

    def made_by(self, node: tuple) -> frozenset[Cover]:
        """A new object as its constructors leave it: still new, locked in the scope at hand, or known to others."""

        result: set[Cover] = set()

        for body in self.proof.bodies(node[1]):
            left = self.proof.exits.get(body, {}).get((THIS, ""), MADE)
            shown = Cover("lost", f"others can find it in {self.program.functions[body]['name']}", node[6])
            result |= {Cover("held", depth=self.depth)} if isinstance(left, str) else {NEW if item in MADE else shown for item in left}

        return frozenset(result or {NEW})

    def _results_of(self, keys: list[str], node: tuple, facet: str) -> frozenset[Cover]:
        """What the lambdas that a call runs have returned there."""

        return frozenset().union(*(self._closure_results.get((key, id(node)), {}).get(facet, frozenset({unknown("the result of a lambda")})) for key in keys))

    def translate(self, covers: Iterable[Cover], node: tuple, state: State, source: str) -> frozenset[Cover]:
        """Covers that a callee reported, in terms of this function; after scripts ran in the callee only what the caller holds is still covered."""

        result: set[Cover] = set()

        for item in covers:
            slots = {known.slot for known in self.covers_of_slot(item.given, node, state) if known.slot} if item.given else set()

            if item.kind in ("entry", "through"):
                given = self.covers_of_slot(item.name, node, state, now=self._now or item.kind == "through")
                given = launched(given, node[2], node[6]) if item.line else given
                given = self.held_by(self.value_of_slot(item.name, node), given) if item.kind == "through" else given
                result |= linked(given, item.link, item.via) if item.via else given
            elif item.kind in ("held", "covered"):
                result.update(item._replace(depth=self.depth, given=slot) for slot in slots or {()})
            elif item.kind in ("new", "free", "none", "game"):
                result.add(item)
            else:
                result.update(unknown(source)._replace(link=item.link, via=item.via, given=slot) for slot in slots or {()})

        return frozenset(result)

    @staticmethod
    def value_of_slot(slot: tuple, node: tuple):
        """The argument, or the target of a call, that a slot of its callee stands for; nothing for a part of one."""

        value = node[4] if slot[0] == THIS else node[5][slot[0]] if slot[0] < len(node[5]) else None
        return value if not slot[1] else None

    def held_by(self, value, covers: frozenset[Cover]) -> frozenset[Cover]:
        """Covers of what a value holds, by the covers of the value."""

        is_sure = not self.may_be_engine(self.root(value), self.cast_of(value))
        return frozenset(item._replace(sure=item.sure or is_sure) if item.kind == "through" else item for item in through(covers))

    def is_link(self, node) -> bool:
        """Whether an expression is a link itself or the pointer read from it."""

        node = unwrap(node, PASS_THROUGH)
        node = node[4] if isinstance(node, tuple) and node[0] == "call" and node[2] == "load" else node
        return isinstance(node, tuple) and bool(node) and node[0] == "member" and node[7] == "link"

    def is_borrowed(self, node) -> bool:
        """Whether an expression names an entity without a counted reference that lasts as long as the expression."""

        while isinstance(node, tuple) and node and node[0] == "call":
            _kind, usr, name, _parent, target, arguments, _line, _returns = node

            if name in COUNTING or name in COUNTED_HANDLES:
                return False
            if name not in SAME and name not in ELEMENT_ACCESS and name != "load":
                return self.program.callees.get(usr, {}).get("borrows", True)

            node = target if target is not None else arguments[0] if arguments else None

        if isinstance(node, (tuple, list)) and node and node[0] != "var":
            parts = node if isinstance(node, list) else node[1] if node[0] == "other" else node[2:4] if node[0] == "cond" else node[1:3] if node[0] in ("and", "or") else ()
            return any(self.is_borrowed(item) for item in parts) if parts else node[0] == "member"

        return isinstance(node, tuple) and bool(node) and node[1] in self.unit.borrowers

    def name_of_slot(self, slot: tuple, node: tuple) -> str | None:
        """The name under which the state of the caller keeps what a callee says about a slot."""

        base, suffix = slot
        value = node[4] if base == THIS else node[5][base] if base < len(node[5]) else None
        root = self.object_root(value) if value is not None else None
        name, facet = split(suffix)

        if root is None:
            return None

        key = root + name
        return self._aliases.get(key, key) + facet

    def covers_of_slot(self, slot: tuple, node: tuple, state: State, *, now: bool = False) -> frozenset[Cover]:
        if now:
            saved, self._now = self._now, True
            known = self.covers_of_slot(slot, node, state)
            self._now = saved
            own_name = self.name_of_slot(slot, node)

            if own_name is None and split(slot[1])[0] == "":
                value = node[4] if slot[0] == THIS else node[5][slot[0]] if slot[0] < len(node[5]) else None
                own_name = self.name_in_state(value)
                own_name = own_name + slot[1] if own_name is not None else None

            return self.chosen(own_name, known, state) if own_name is not None else known

        base, suffix = slot
        value = node[4] if base == THIS else node[5][base] if base < len(node[5]) else None
        name, facet = split(suffix)

        if not name:
            # An object of a class that is never destroyed, such as a prototype, is nobody's entity
            return self.covers_of(value, state, facet) or frozenset({FREE})

        told = self.told_fields("", value) if self.root(value) is None else {}

        if name[1:] in told:
            return self.covers_of(told[name[1:]], state, facet)

        key = f"{self.root(value)}{name}"
        return state.covers.get(self._aliases.get(key, key) + facet, frozenset({unknown(f"field {name[1:]}")}))

    def name_of(self, node) -> str:
        node = unwrap(node, SAME)

        if not isinstance(node, tuple) or not node:
            return "the value"
        if node[0] == "var":
            return node[1].split("@")[0]
        if node[0] == "member":
            return node[1]
        if node[0] == "call":
            return f"the result of {f'{node[3]}::{node[2]}' if node[3] else node[2]}"

        return "the value"

    # Demands

    def demand(self, node, state: State | None, level: int, line: int, what: str, cause: str = "") -> bool:
        if state is None or node is None:
            return True

        root = self.root(node)
        level = level & ~KEEP if root is not None and state.is_fixed(root) else level
        level = level | ITSELF if level & GUARD and self.may_be_engine(root, self.cast_of(node)) else level
        covers = self.covers_of(node, state) if level & (KEEP | OWN) else self.covers_now(node, state)
        return self.demand_covers(covers, state, self.name_of(node), level, line, what, cause)

    def demand_covers(self, covers: frozenset[Cover], state: State, entity: str, level: int, line: int, what: str, cause: str = "", *, for_life: bool = False, via: tuple = ()) -> bool:
        """Ask every cover for what the demand needs; ``for_life`` tells that a holder, once there, stays the same whatever scripts do."""

        met = True
        asked_of_all = level

        def gap(reason: str) -> None:
            self.gaps.append(Gap(line, entity, what, reason, via))

        for item in sorted(covers, key=str):
            level, lock = asked_of_all, GUARD if item.part else ITSELF
            level = level & ~GIVEN | (SHARED if item.found and level & NOW else 0)

            # What an entity holds belongs to the engine if the entity is the engine
            if item.kind == "through" and level & GUARD:
                level |= ITSELF
            if item.kind in ("entry", "through") and (item.sure or not self.may_be_engine_slot(item.name)):
                level &= ~ITSELF
            if item.engine:
                level = level & (lock | WRITE) if level & lock else 0

            if item == ALONE and level & KEEP:
                gap(f"is not there yet, and scripts may choose one before {what} needs it ({cause.removeprefix(CUT) or 'inside'})")
                met = False
                continue
            # Only a caller can tell whether its entity has a holder; one that has a name here is there
            is_asked = item.kind == "entry" and item.name[1].endswith(HOLDER)

            if level & FIRST and not is_asked and item.kind != "none":
                gap("may be there already, and its class keeps the first one for life")
                met = False
            if not is_asked:
                level &= ~(FIRST | (KEEP if for_life else 0))

            strong = level & (KEEP | OWN)

            if not level or (not level & NOW and item.kind == "lost"):
                continue
            if item.game == READING and level & lock and level & WRITE and state.game < 2 and not state.world:
                gap(f"may be {'held by ' if item.part or item.kind == 'through' else ''}the engine, whose lock is only shared here")
                met = False
                continue
            if item.kind == "game":
                met = (not level & lock or bool(item.game) or self.demand_game(state, level, line, what, via)) and met
                continue
            if item.kind == "new" and level & SHARED and item != DATA:
                gap("is not locked yet, and other threads can find it from now on")
                met = False
                continue
            if level & HIDDEN and item.kind in ("held", "covered", "through"):
                gap("may be known to other threads, which read this without a lock")
                met = False
                continue
            if item == FREE and level & CACHE:
                gap("is shared by all threads, and a const function writes to it")
                met = False
                continue
            if item.kind in SAFE or (item.kind == "covered" and not strong):
                continue
            if item.kind == "entry" or (item.kind == "through" and not strong):
                held = 2 if state.world else state.game
                asked = level & ~(GUARD | ITSELF | WRITE) if held > int(bool(level & WRITE)) else level & ~ITSELF if item.game else level

                if asked & ~WRITE:
                    add_need(self.needs, item.name, Need(asked | KEEP if item.line else asked, what, line, item.cause or cause, via))

                continue

            met = False

            if item.kind in ("covered", "through"):
                reason = (
                    f"is covered only through its holder, which {what} replaces" if level & OWN
                    else f"is covered only through its holder, and {what} needs it after {after(cause)}"
                )
            elif item.kind == "lost":
                reason = f"may have lost its cover ({item.name}{f' at line {item.line}' if item.line else ''})"
            else:
                reason = f"has no proved cover ({item.name})"

            gap(reason)

        return met

    def demand_game(self, state: State, level: int, line: int, what: str, via: tuple = ()) -> bool:
        """The data of the engine are used: the Game lock has to be held here or by whoever called."""

        held, wanted = 2 if state.world else state.game, 2 if level & WRITE else 1

        if held >= wanted:
            return True
        if held or self._later:
            self.gaps.append(Gap(line, "the Game lock", what, "is only shared here" if held else "is not held by a callback that runs later", via))
            return False

        add_need(self.needs, GAME_SLOT, Need(NOW | (level & WRITE), what, line, via=via))
        return True

    def demand_links(self, node: tuple, state: State) -> None:
        """Whoever changes a link or uses the entity behind it needs the lock of the object with the link."""

        _kind, _usr, name, parent, target, arguments, line, _returns = node
        label = f"{parent}::{name}" if parent else name
        is_pin = parent == COUNTED_LINK and name in COUNTING  # Such a link gives a reference to any thread

        for value in [*([] if target is None else [target]), *arguments]:
            if isinstance(value, tuple) and value and value[0] == "member" and value[7] == "link" and (value is not target or not (is_pin or name in LINK_CALLS)) and name not in LINK_COMPARISONS:
                self.gaps.append(Gap(line, value[1], label, "is a link, which only load, store and exchange may touch"))
        if name in LINK_CHANGES and isinstance(target, tuple) and self.is_link(target):
            self.link_sites.add(LinkSite(target[1], True, line, self.mutexes_of(target, state, is_change=True)))
            self.demand(target[2], state, USE | WRITE, line, target[1])
        if is_pin or name in ONLY_POINTER:
            return

        for value in [*([] if target is None else [target]), *arguments]:
            if self.kind_of(value) != "entity" or not self.is_borrowed(value):
                continue
            if name in COUNTING and state.mutexes and self.is_link(value):
                link = unwrap(value, PASS_THROUGH | {"load"})
                self.link_sites.add(LinkSite(link[1], False, line, self.mutexes_of(link, state)))
                continue

            covers = frozenset(item for item in self.covers_now(value, state) if item.link)

            if covers:
                self.demand_covers(covers, state, self.name_of(value), NOW, line, label)

    def demand_one_name(self, value, what: str, line: int) -> None:
        """Only the link itself tells whose lock it needs, so no reference or pointer may stand for it."""

        if isinstance(value, tuple) and value and value[0] == "member" and value[7] == "link":
            self.gaps.append(Gap(line, value[1], what, "is a link, which only load, store and exchange may touch"))

    def place(self, node) -> str | None:
        """The names on the way to an object, the same for every expression that leads there; nothing for an element or a result, which may be another one the next time."""

        while isinstance(node, tuple) and node:
            # What an accessor gets, or a number in angle brackets, may tell which object it leads to
            if node[0] == "call" and node[2] in SAME_OBJECT and node[4] is not None and not node[5]:
                node = node[4]
            elif node[0] == "call" and node[2] in SAME_OBJECT - {"get"} and len(node[5]) == 1 and (node[4] is None or node[2] == "from_addref"):
                node = node[5][0]
            elif node[0] == "other" and len(node[1]) == 1:
                node = node[1][0]
            else:
                break

        if not isinstance(node, tuple) or not node or node[0] not in ("var", "member"):
            return None
        if node[0] == "var":
            return self.resolve(node[1])

        base = self.place(node[2])
        return f"{base}.{node[1]}" if base is not None else None

    @staticmethod
    def held_as(place: str | None, state: State) -> str:
        """How a mutex is held: not at all, only for reading, or by nobody else at the same time."""

        found = [item.is_shared for item in state.mutexes if item.place == place]
        return "" if not found else READING if all(found) else EXCLUSIVE

    def demand_mutex(self, node: tuple, state: State, *, is_late: bool = False) -> None:
        """Whoever uses a field with a mutex holds that mutex: Clang is blind in handlers, behind names and pointers and wherever its warnings are off."""

        way, field = node[5].removeprefix(UNWATCHED).split(" ", 1)
        is_twofold, field = field.startswith(TWOFOLD), field.removeprefix(TWOFOLD)
        is_change = field.startswith(WRITTEN) or (field.startswith(LENT_WAY) and id(node) not in self.ways_to_read())
        is_address, field = field.startswith(LENT_WAY), field.removeprefix(WRITTEN).removeprefix(LENT_WAY).removeprefix(READ_ONLY)
        base = self.place(node[2])
        place = way.replace("->", ".") if "@" in way else f"{base}.{way.replace('->', '.')}" if base is not None else None
        how, mutex = self.held_as(place, state), shown(way)

        if not how and is_address and self._makes_guard() and not is_late:
            # An address is only good for later, when the guard is complete
            self._late.append(node)
            return

        # Nobody changes such a field without the lock of its entity, so that lock is enough to read it
        if is_twofold and (is_change or not how):
            self.demand(node[2], state, USE | (WRITE if is_change else 0), node[6], f"{field}, and a change of it needs {mutex} as well as the lock of the entity" if is_change else field)
            self.use_data(node, state)
        if how == EXCLUSIVE or (how and not is_change) or (is_twofold and not is_change):
            return

        hint = "take a guard of it first" if not how else "take a scoped_lock or a unique_lock of it"
        hint = f"{hint}, also while nobody else can know the object" if not how and self.function["owns_this"] else hint
        hint = f"{hint}, because a change needs it as well as the lock of the entity" if is_twofold else hint
        hint = f"{hint}{UNNAMED}" if place is None else hint
        self.gaps.append(Gap(node[6], field, "this function", f"needs {mutex}, which nothing holds here; {hint}" if not how else f"needs {mutex} for a change, which is held only for reading here; {hint}"))

    def ways_to_read(self) -> set[int]:
        """The uses of fields that show the way to a part of them, where nothing is changed along that way: a search, a loop, a comparison."""

        if self._ways_to_read is None:
            names, changed, written, found = [], set(), set(), set()

            for node in walk(self.trees()):
                if node[0] == "decl":
                    names.append(((node[1],), node[3]))
                elif node[0] == "range":
                    names.extend((tuple(node[1]), source) for source in node[3][1])
                elif node[0] == "ret" and not self.function["returns_place"]:
                    names.append(((), node[1]))
                elif node[0] == "call" and node[2] in LINK_COMPARISONS:
                    names.extend(((), item) for item in (node[4], *node[5]) if item is not None)
                elif node[0] == "other" and node[1][-1:] == [("other", [])]:
                    names.extend(((), item) for item in node[1][:-1])
                elif node[0] in ("if", "loop", "switch", "cond", "not", "and", "or"):
                    names.extend(((), item) for item in node[1:2 if node[0] == "cond" else 3])

                for place in self.program.changed_by(self.unit, node):
                    # An object whose data all have locks of their own may change at any time
                    is_apart = node[0] == "call" and place is node[4] and self.program.callees.get(node[1], {}).get("synchronized", False)
                    name = self.program.variable_behind(self.unit, place) if not is_apart else None

                    # A new value of the variable itself changes nothing where it has led to
                    if name is not None and (place != ("var", name) or name in self.unit.borrowed):
                        changed.add(name)
                    if not is_apart:
                        # ``x++`` reads the very use that it changes
                        written.add(id(way_into(place)))

            for _step in names:
                changed.update(filter(None, (self.program.variable_behind(self.unit, value) for given, value in names if changed & {*given})))

            for given, value in names:
                member = way_into(value)

                if member is not None and not changed & {*given}:
                    found.add(id(member))

            self._ways_to_read = found - written

        return self._ways_to_read

    def demand_promised(self, node: tuple, state: State) -> None:
        """Whoever calls a function that promises a mutex holds it."""

        _kind, usr, name, parent, _target, _arguments, line, _returns = node

        for body in self.proof.bodies(usr):
            for way, is_shared in sorted(self.program.functions[body]["mutexes"]):
                place = self.given_place(way, body, node)
                how = self.held_as(place, state)

                if how != EXCLUSIVE and not (how and is_shared):
                    label, hint = f"{parent}::{name}" if parent else name, f"take a guard of it first{UNNAMED if place is None else ''}"
                    self.gaps.append(Gap(line, shown(place or way), f"a call of {label}", "is held only for reading here; take a scoped_lock or a unique_lock of it" if how else f"is not held here; {hint}"))

    def given_place(self, way: str, body: str, node: tuple) -> str | None:
        """The way to a mutex that a function knows by its own names, by those of its caller."""

        root, dot, rest = way.partition(".")
        params = [name for name, _kind in self.program.functions[body]["params"]]

        if root != THIS and root not in params:
            return way

        given = node[4] if root == THIS else node[5][params.index(root)] if params.index(root) < len(node[5]) else None
        base = self.place(given) if given is not None else None
        return base + dot + rest if base is not None else None

    def mutexes_of(self, link: tuple, state: State, *, is_change: bool = False) -> frozenset[str]:
        """The mutexes held here that belong to the object with a link; one that is held for reading does not protect a change."""

        place = self.place(link[2])
        return frozenset(item.place[len(place) + 1:] for item in state.mutexes if is_below(item.place, place) and not (is_change and item.is_shared)) if place is not None else frozenset()

    # Expressions

    def visit(self, node, state: State | None) -> State | None:
        if isinstance(node, tuple) and node and node[0] == "member" and node[7] == UNRESOLVED and state is not None:
            self.open_calls.add((node[6], node[1], False))
        if isinstance(node, tuple) and node and node[0] == "member" and state is not None and not is_own_member(node) and self.kind_of(node[2]) == "entity" and self.is_borrowed(node[2]):
            # The memory of an entity that only a link names is there as long as the lock is held
            covers = frozenset(item for item in self.covers_now(node[2], state) if item.link)

            if covers:
                self.demand_covers(covers, state, self.name_of(node[2]), NOW, node[6], node[1])
        if isinstance(node, tuple) and node and node[0] == "member" and node[5].startswith(UNWATCHED) and state is not None:
            state = super().visit(node, state)

            if state is not None:
                self.demand_mutex(node, state)

            return state
        if isinstance(node, tuple) and node and node[0] == "member" and node[5].startswith(WRITTEN) and state is not None:
            state = super().visit(node, state)
            self.demand(node[2], state, NOW | HIDDEN, node[6], node[5].removeprefix(WRITTEN))
            self.use_data(node, state)
            return state
        if isinstance(node, tuple) and node and node[0] == "member" and node[5] and state is not None:
            state = super().visit(node, state)
            how = WRITE | CACHE if node[5].startswith(MUTABLE) else 0 if node[5].startswith(READ_ONLY) else WRITE
            self.demand(node[2], state, USE | how, node[6], node[5].removeprefix(READ_ONLY))
            self.use_data(node, state)
            return state
        if isinstance(node, tuple) and node and node[0] in ("record", "other") and state is not None:
            values = [value for _name, value in node[1]] if node[0] == "record" else node[1]
            state = super().visit(node, state)
            self.check_row(values, "the expression", 0, state, is_ordered=node[0] == "record")
            self.keep_promise(values, self.function["line"], state)
            return state
        if isinstance(node, tuple) and node and node[0] == "lambda" and state is not None and node[1] in self.unit.lambdas:
            state = super().visit(node, state)
            self.check_row(self.unit.values_of(node), "a lambda", self.unit.lambdas[node[1]]["line"], state, is_ordered=True)
            self.keep_promise(self.unit.values_of(node), self.unit.lambdas[node[1]]["line"], state)

            if state is not None and state.outdated:
                # Its copies are made now
                state = replace(state, outdated=state.outdated - {node[1], *self.unit.lambdas[node[1]]["instances"].values()})
            if node[1] in self.unit.kept:
                state = self.given_away([("var", name) for name in sorted(self.unit.captured(node[1]))], "a callback that runs later", self.unit.lambdas[node[1]]["line"], state)

            return state

        return super().visit(node, state)

    def use_data(self, node: tuple, state: State | None) -> None:
        """A body uses the data of an entity by itself, and not through a method: whoever has called it answers only for what it got."""

        root = self.life_of(node[2])
        launch = state.unchecked.get(root) if state is not None and root is not None else None

        if launch is not None and launch not in (ENTRY, ACCEPTED):
            self.use(state, root, node[6], f"field {node[1]}")

    def assign(self, target, value, state: State | None) -> State | None:
        before = self.covers_of_place(target, state)
        state = super().assign(target, value, state)

        if state is not None and isinstance(target, tuple) and target[0] == "member":
            state = self.moved_on(target, state)

            if self.function["guard_this"] and target[2] == ("var", THIS):
                state = self.fill_guard(f"{THIS}.{target[1]}", value, state)

        if state is not None and before:
            state = state.with_covers({name: state.covers[name] - MADE | covers for name, covers in before.items() if MADE & state.covers.get(name, NOTHING)})

        place = unwrap(target)
        return self.put_into(target, value, place[6] if isinstance(place, tuple) and place[0] in ("member", "call") else 0, state)

    def moved_on(self, place, state: State) -> State:
        """A field has another value: whatever was locked behind it is no longer what its name leads to."""

        name = self.place(place) if state.mutexes else None
        return replace(state, mutexes=frozenset(item for item in state.mutexes if item.place == name or not is_below(item.place, name))) if name is not None else state

    def fill_guard(self, name: str, value, state: State) -> State:
        """A field of a guard class gets its first value: a guard of the library, or what leads to the object with the mutex."""

        taken = self.taken_by(value, name)

        if taken:
            return replace(state, mutexes=state.mutexes | taken)

        source = self.place(value) or ""

        # Of two values nobody knows which one is in the field in the end
        self._bound[name] = source if self._bound.get(name, source) == source else ""
        return state

    def taken_by(self, value, name: str) -> frozenset[Mutex]:
        """The mutexes that a new guard holds, by the names here."""

        source = unwrap(value)

        if not isinstance(source, tuple) or source[0] != "call" or not source[5]:
            return frozenset()
        if source[2] in MUTEX_GUARDS and self.program.is_of_library(source):
            place = self.place(source[5][0]) if len(source[5]) == 1 else None
            return frozenset({Mutex(place, source[2] == "shared_lock", name)}) if place is not None else frozenset()

        held = [self.proof.guards[body] for body in self.proof.bodies(source[1]) if body in self.proof.guards] if source[2] == source[3] else []
        places = {(self.given_place(item.place, source[1], source), item.is_shared) for item in frozenset.intersection(*held) if not is_below(item.place, THIS)} if held and self.proof.bodies(source[1]) == [source[1]] else set()
        return frozenset(Mutex(place, is_shared, name) for place, is_shared in places if place is not None)

    def covers_of_place(self, target, state: State | None) -> dict[str, frozenset[Cover]]:
        """Covers that stay when a reference gets a value: a new object in the place behind it is a part of whatever the place belongs to."""

        if state is None or target is None or target[0] != "var" or target[1] not in self.unit.references or self._kind_of_variable(target[1]) in ("entity", "list"):
            return {}

        return {name + facet: self.covers_of(target, state, facet) for facet in FACETS for name in (target[1], target[1] + "[]")}

    def bind(self, name: str, value, state: State) -> State:
        kind, given = self._kind_of_variable(name), self.root(value)
        self.keep_promise([value], self.function["line"], state)

        if name in self.unit.references | self.unit.borrowed:
            self.demand_one_name(value, name.split("@")[0], value[6] if isinstance(value, tuple) and value[0] == "member" else 0)

        covers = {facet: self.covers_of(value, state, facet) for facet in FACETS}
        also = self.second_proofs(name, value, state)
        known = {name + facet: state.covers[given + facet] for facet in FACETS if given is not None and given + facet in state.covers}
        state = self.outdate(name, super().bind(name, value, state)) if "." not in name or not self.program.is_behind(self.unit, None, variable_of(name)) else super().bind(name, value, state)

        if kind == ENGINE:
            return state.with_covers(known) if known else state
        if name in self.unit.snapshots:
            return state  # Nobody else reaches such a copy, and making it needed the lock
        if kind not in KINDS:
            # An iterator leads to the entities of its container, and a reference to what its object keeps
            known = covers if self.leads_to_entity(name) else {facet: cover for facet, cover in covers.items() if cover - NOTHING}
            state = state.with_covers({item + facet: cover for facet, cover in known.items() if cover for item in (name, name + "[]")})
            return self.kept_inside(name, self.entities_in(value, state), state)

        state = self.name_value(name, value, covers, state)
        return replace(state, also={**state.also, **also}) if also else state

    def named(self, name: str, value, state: State) -> State:
        return self.outdate(name, super().named(name, value, state))

    def outdate(self, name: str, state: State) -> State:
        """A variable changes, and the copies that lambdas have of it do not."""

        copies = self.unit.copiers.get(variable_of(name), set()) - state.outdated if self.leads_to_entity(variable_of(name)) else set()
        return replace(state, outdated=state.outdated | copies) if copies else state

    def put(self, name: str, values: list, state: State, node: tuple | None = None) -> State:
        """A list takes values in: from now on any of its elements may be one of them."""

        if self._kind_of_variable(name) != "list":
            return super().put(name, values, state, node)

        given = {facet: self._results_of(self.givers(node), node, facet) if node is not None else frozenset() for facet in FACETS}
        covers = {facet: self.covers_of(values, state, facet) | given[facet] or frozenset({unknown(name.split("@")[0])}) for facet in FACETS}
        named = {item for item in map(self.single, values) if item is not None and self._kind_of_variable(item) == "entity"}

        if NEW in covers[""]:
            state = state.entangled(named)
            covers[""] = covers[""] - {NEW} | {INSIDE}

        names = [(item + facet, facet) for facet in FACETS for item in (name, name + "[]")]
        now = {facet: self.covers_now(values, state, facet) | given[facet] or covers[facet] for facet in FACETS}
        before = {item: state.covers.get(item, frozenset({unknown(name.split("@")[0])})) for item, _facet in names}
        change = {item: before[item] | covers[facet] for item, facet in names}
        also = {item: state.also.get(item, before[item]) | now[facet] for item, facet in names}
        state = super().put(name, values, state, node).with_covers(change)
        kept = state.members.get(name, frozenset()) if node is not None else frozenset()  # An element that gets another value may have been any of them
        state = replace(state, members={**state.members, name: kept | named})
        return replace(state, also={**state.also, **{item: value for item, value in also.items() if value != change[item] and is_good(value)}})

    def rewritten(self, node: tuple, state: State | None) -> State | None:
        state = super().rewritten(node, state)
        is_library = self.program.is_of_library(node) and node[3] not in FUNCTION_OBJECTS and (library_name(node) not in KEEP_ELEMENTS or node[2] == "operator[]")
        places = list(self.program.changed_by(self.unit, node))

        for place in [*places, *([node[4]] if node[2] in LINK_CHANGES and node[4] not in places else [])]:
            if is_library:
                state = self.put_into(place, [item for item in (node[4], *node[5]) if item is not None and item is not place], node[6], state)

            state = self.moved_on(place, state) if state is not None and not self.proof.is_told(node, place) else state
            root = self.root(place) if state is not None else None

            if root is None:
                continue

            state = self.outdate(root, state) if not self.program.is_behind(self.unit, place, variable_of(root)) else state

            if variable_of(root) in state.members and library_name(node) not in KEEP_MEMBERS:
                state = replace(state, members={name: value for name, value in state.members.items() if name != variable_of(root)})

        return self.moved_by(node, state) if state is not None and state.mutexes else state

    def moved_by(self, node: tuple, state: State) -> State:
        """What a call runs may give a field on the way to a mutex another value, and scripts and unknown callbacks may do so with every field."""

        def names_on(item: Mutex) -> set[str]:
            return {*item.place.split(".")[:-1]} - {THIS}

        names = set().union(*map(names_on, state.mutexes))
        is_open = bool(names) and (
            self.program.is_launch(self.unit, node) or (node[2] == "operator()" and not self.proof.bodies(node[1]) and not self.program.called_closures(self.unit, node))
        )
        moved = {name for name in names if (name in self.proof.movers if is_open else self.proof.moves(node[1], name))}
        return replace(state, mutexes=frozenset(item for item in state.mutexes if not moved & names_on(item))) if moved else state

    def name_value(self, name: str, value, covers: Mapping[str, frozenset[Cover]], state: State) -> State:
        source = unwrap(value, SAME)

        # A field of a record may be no entity at all, and an object of the data class that this function has made is nobody else's
        is_own = "." in name or (self._kind_of_variable(name) == "storage" and isinstance(source, tuple) and source[0] == "var")
        missing = frozenset({FREE if is_own or covers[""] else unknown(self.name_of(value))})
        covers = {facet: cover or missing for facet, cover in covers.items()}

        # Nobody tells here whether a field of a record counts what it leads to
        if any(item.link for item in covers[""]) and (("." not in name and name not in self.unit.borrowers) or not self.is_borrowed(value)):
            covers[""] = linked(covers[""], "")
        if NEW in covers[""] and not (name in self.unit.loners and self.is_made_apart(value)):
            # The value may be, or may belong to, something that is new under another name
            others = {root for node in walk(value) if node[0] in ("var", "member") and is_new(state.covers.get(root := self.root(node) or "", ()))}

            if others:
                state = state.entangled(others)
                covers[""] = covers[""] - {NEW} | {INSIDE}

        state = state.with_covers({name + facet: cover for facet, cover in covers.items()})

        if name in self.unit.nullable and self.is_there(value, state):
            state = state.with_present(name)
        if self._kind_of_variable(name) != "list":
            twin = self.name_of_holder(value)

            if twin is not None and not self.is_whole_answer(value):
                self._narrowed.add(name)

            return replace(state, twins={**state.twins, name: twin}) if twin is not None and split(twin)[0] != name else state

        state = state.with_covers({name + "[]" + facet: cover for facet, cover in covers.items()})
        known = set(self.named_values(value))
        taken = {GONE + item for node in walk(value) if node[0] == "call" and node[2] in TAKING for item in self.named_values(node)}
        members = {item for item in known if self._kind_of_variable(item) == "entity"}.union(*(state.members.get(item, ()) for item in known | taken))
        return replace(state, members={**state.members, name: frozenset(members)})

    def is_made_apart(self, value) -> bool:
        """Whether a call has made an object of its own that nobody else can lead to: none of its bodies has shown it to anybody."""

        value = unwrap(value, SAME)

        if not isinstance(value, tuple) or not value or value[0] != "call":
            return False

        bodies = self.proof.bodies(value[1]) if value[1] else []
        return value[2] in FACTORIES or bool(bodies) and all(self.proof.results.get(body, {}).get("", NOTHING) <= {NEW, NONE} for body in bodies)

    def without_value(self, state: State | None, node) -> State | None:
        state = super().without_value(state, node)
        node = node[2] if is_own_member(node) else node

        if state is None or not self.is_whole_answer(node):
            return state

        root = self.root(node)
        holder = self.name_of_holder(node) if root is None else state.twins.get(root)
        return state.proved({holder + facet: frozenset({ALONE}) for facet in FACETS[:-1]}) if holder is not None else state

    def is_whole_answer(self, node) -> bool:
        """Whether a null holder tells that there is none, and not only that it is of another class."""

        source = unwrap(node, SAME)

        if self.cast_of(node) is not None or not isinstance(source, tuple):
            return False
        if source[0] == "var":
            return source[1] not in self._narrowed and self.root(source) not in self._narrowed

        return source[0] == "call" and all(NONE not in self.proof.results.get(body, {}).get("", ()) for body in self.proof.bodies(source[1]) if source[1])

    def is_there(self, node, state: State) -> bool:
        """Whether a handle certainly leads to an entity."""

        if self.cast_of(node) is not None:
            # A failed cast gives null although its source is there, so its own answer counts
            source = unwrap(node, PASS_THROUGH - {CHECKED_CAST})
            return isinstance(source, tuple) and source[0] == "var" and (source[1] in state.proper or source[1] not in self.unit.nullable)

        while isinstance(node, tuple) and node:
            root = self.root(node)

            if root is not None and (root in state.present or (root in self.unit.kinds and root not in self.unit.nullable)):
                return True
            if node[0] == "var":
                return node[1] not in self.unit.nullable

            if node[0] == "other" and len(node[1]) == 1:
                node = node[1][0]
            elif node[0] == "call" and not self.program.callees.get(node[1], {}).get("nullable", True):
                return True
            elif node[0] == "call" and node[2] in PASS_THROUGH - {CHECKED_CAST}:
                node = node[4] if node[4] is not None else node[5][0] if node[5] else None
            else:
                return False

        return False

    def name_of_holder(self, value) -> str | None:
        """``x^`` for a value that names the holder of ``x``."""

        source = unwrap(value, SAME)

        if not isinstance(source, tuple) or source[0] != "call" or not self.program.callees.get(source[1], {}).get("holder_cover"):
            return None

        held = source[4] if self.kind_of(source[4]) in KINDS else source[5][0] if source[5] else None
        root = self.single(held)
        return root + HOLDER if root is not None else None

    def named_values(self, value) -> Iterator[str]:
        """Variables a list or a view is built from; what a function computes from its arguments is not among them."""

        for item in self.named_nodes(value):
            source = unwrap(item, SAME)
            yield self.resolve(source[1]) if source[0] == "var" else self.single(item)

    def named_nodes(self, value) -> Iterator[tuple]:
        """The same variables, each still under the checked cast around it."""

        if isinstance(value, list):
            for item in value:
                yield from self.named_nodes(item)
        elif isinstance(value, tuple) and value:
            source = unwrap(value, SAME)

            if isinstance(source, tuple) and (source[0] == "var" or (source[0] == "member" and self.single(value) is not None)):
                yield value
            elif value[0] == "other":
                yield from self.named_nodes(value[1])
            elif value[0] == "call" and (value[2] == value[3] or value[2] in SAME | LIST_VIEWS):
                yield from self.named_nodes(value[4])
                yield from self.named_nodes(value[5])

    def call(self, node: tuple, state: State) -> tuple[State | None, State | None]:
        if node[3] == UNRESOLVED:
            self.open_calls.add((node[6], node[2], any(self.kind_of(item) in ("entity", "list") for item in (node[4], *node[5]))))

        return super().call(node, state)

    def broken_off(self, node: tuple, state: State | None) -> State | None:
        """A request whose wait fails leaves the scope empty that it was to fill, also for whatever runs on the way out."""

        name, target, arguments, line = node[2], node[4], node[5], node[6]

        if state is None or not self.calls_one_of(node, TAKE_ONLY | {WIDEN}, self.proof.replaces, self.proof.widens) or name == TAKE_HOLDER:
            return None

        is_own = name == TAKE_WORLD or node[3] in SYNC_CLASSES
        contexts = [arguments[0] if arguments else None] if name == TAKE_WORLD else [target] if is_own else [None, *(item for item in (target, *arguments) if self.is_context(item))]
        # What the call does when nothing fails has told all that others have to know of it
        told, known = (self.replaced, self.turned), len(self.gaps)

        for context in contexts:
            with self.in_scope(context, name, line):
                state = self.drop(state, name, line)

        (self.replaced, self.turned), self.gaps[known:] = told, []
        return state

    def known_call(self, node: tuple, state: State) -> tuple[State | None, State | None] | None:
        _kind, usr, name, parent, target, arguments, line, _returns = node

        if name == TAKE_WORLD:
            state = self.visit_operands(node, state)

            with self.in_scope(arguments[0] if arguments else None, name, line):
                state = replace(self.drop(state, name, line), world=self.depth + 1) if state is not None else None

            return state, state
        if parent in SYNC_CLASSES and (name in TAKE_ONLY or name in TAKE_MORE or name == TAKE_HOLDER):
            state = self.asked_for_links(node, self.visit_operands(node, state))
            state = self.take(node, state) if state is not None else None
            return state, state
        if ((name in RETAIN or name == CAPTURE_FRESH) and arguments) or (name == RETAIN_OWN and parent in ("Entity", "ServerEntity")):
            state = self.asked_for_links(node, self.visit_operands(node, state))

            with self.in_scope(target if parent in SYNC_CLASSES else None, name, line, is_added=True):
                state = self.retain(target if name == RETAIN_OWN else arguments[0], name, line, state) if state is not None else None

            return state, state
        if name in CHECKS and (arguments or target is not None) and self._is_access_check(usr, name, parent):
            state = self.asked_for_links(node, self.visit_operands(node, state))
            state = self.check_access(node, state) if state is not None else None
            return state, state
        if name in TAKE_GAME and (parent in SYNC_CLASSES or self.kind_of(target) == ENGINE):
            state = self.visit_operands(node, state)
            # A scope takes whatever lock it gets, and only the one of the engine protects what the engine keeps
            is_engine = parent not in SYNC_CLASSES or (bool(arguments) and self.is_engine_lock(arguments[0]))
            state = replace(state, game=max(state.game, TAKE_GAME[name])) if state is not None and is_engine else state
            state = self.lend(node, state) if parent not in SYNC_CLASSES else state
            return state, state
        if name in TAKE_GAME and self.root(target) is not None:
            state = self.visit(target, state)
            state = self.eased(self.single(target), TAKE_GAME[name], state) if state is not None and self.single(target) is not None else state
            state = self.lend(node, state)
            return state, state
        if name in FREE_GAME and (parent in SYNC_CLASSES or self.kind_of(target) == ENGINE):
            state = self.visit_operands(node, state)
            state = self.freed_game(state, None, name, line) if state is not None else None
            state = self.gave_back(node, state) if parent not in SYNC_CLASSES else state
            return state, state
        if name in FREE_GAME and self.root(target) is not None:
            state = self.visit(target, state)
            state = self.freed_game(state, self.root(target), name, line) if state is not None else None
            state = self.gave_back(node, state)
            return state, state
        if name in {*GIVES_BACK, *GIVES_BACK.values()} and target is not None:
            self.gaps.append(Gap(line, self.name_of(target), name, "has no name here, so that nothing tells whose lock is given back; keep it in a variable"))
        if name == PROBE and arguments:
            state = self.asked_for_links(node, self.visit(arguments, state))
            return self.probed(arguments[0], state) if state is not None else None, state

        known = super().known_call(node, state)

        if known is None:
            return None

        self.demand_callee(node, state)
        return self.leave_call(node, state, *known)

    def asked_for_links(self, node: tuple, state: State | None) -> State | None:
        if state is not None:
            self.demand_links(node, state)

        return state

    def called(self, node: tuple, state: State) -> tuple[State | None, State | None]:
        self.check_order(node, state)
        self.demand_callee(node, state)

        if self._bans == 0 and state.borrowed and self.program.is_launch(self.unit, node):
            for root, _name, taken, _call in sorted(item for item in state.borrowed if TAKE_GAME[item[1]] == 1):
                entity = f"the lock of {root.split('@')[0] or 'the engine'}"
                self.gaps.append(Gap(node[6], entity, node[2], f"is shared since line {taken}, and scripts may wait for other entities or write what it protects; give it back before"))

        return self.leave_call(node, state, *super().called(node, state))

    def check_order(self, node: tuple, state: State) -> None:
        """An entity computed for a call may lose its lock while another argument of the same call is evaluated."""

        self.check_row([node[4], *node[5]], node[2], node[6], state)

    def check_row(self, values: list, what: str, line: int, state: State | None, *, is_ordered: bool = False) -> None:
        """Of several values one without a name may lose its lock while the others are computed, or only the ones after it if there is an order."""

        for index, value in enumerate(values) if state is not None and len(values) > 1 else ():
            if self.kind_of(value) not in KINDS or self.root(value) is not None or all(item.kind in FIXED and item != ALONE for item in self.covers_of(value, state)):
                continue
            if any(self.moves_locks(other) for other in (values[index + 1:] if is_ordered else values) if other is not value):
                place = line or min((item[6] for item in walk(value) if item[0] in ("call", "member")), default=0)
                self.gaps.append(Gap(place, self.name_of(value), what, "is computed beside a value that runs scripts or changes the locks; keep it in a variable"))

    def disturbs(self, node) -> bool:
        return self.moves_locks(node) or super().disturbs(node)

    def moves_locks(self, tree) -> bool:
        """Whether something that the expression calls runs scripts, waits or gives locks away."""

        proof = self.proof
        return any(
            self.program.is_launch(self.unit, call) or self.calls_one_of(call, TAKE_ONLY | TAKE_MORE, proof.replaces, proof.waits, proof.cuts, proof.frees)
            for call in self.unit.calls_in(self.program, tree)
        )

    def calls_one_of(self, call: tuple, primitives: set[str], *tables: dict) -> bool:
        """Whether a call takes locks in one of these ways, or reaches a function of one of the tables."""

        if call[2] == TAKE_WORLD or (call[3] in SYNC_CLASSES and (call[2] in primitives or call[2] == TAKE_HOLDER)):
            return True

        return bool(call[1]) and any(body in table for body in self.proof.bodies(call[1]) for table in tables)

    def demand_callee(self, node: tuple, state: State) -> None:
        """What a call needs, asked of the locks that its evaluated arguments have left."""

        _kind, usr, name, parent, target, arguments, line, _returns = node
        needs = self.proof.need(usr) if usr else {}
        label = f"{parent}::{name}" if parent else name

        for slot, item in needs.items():
            if slot == GAME_SLOT:
                self.demand_game(state, item.level, line, label, item.via)
                continue

            known = self.name_of_slot(slot, node)
            field_name, above = split(slot[1])
            is_fixed = known is not None and state.is_fixed(known)
            level = item.level & ~KEEP if is_fixed and not above else item.level
            for_life = is_fixed and above == HOLDER
            covers = self.covers_of_slot(slot, node, state, now=not level & (OWN if for_life else KEEP | OWN))
            value = target if slot[0] == THIS else arguments[slot[0]] if slot[0] < len(arguments) else None
            entity = self.name_of(value)

            if above or (not field_name and not self.may_be_engine(self.root(value), self.cast_of(value))):
                level &= ~ITSELF

            self.demand_covers(covers, state, "the holder of " * len(above) + entity + field_name, level, line, label, item.cause, for_life=for_life, via=item.via)

            if level & (SHARED | GIVEN):
                self.show_caller(self.covers_of_slot(slot, node, state), label, line, item.via, is_lent=level & (SHARED | GIVEN) == LENT)

        self.demand_links(node, state)
        self.demand_promised(node, state)
        callee = self.program.callees.get(usr, {})

        if target is not None and self.proof.is_unseen(usr) and not name.startswith("operator") and self.kind_of(target) != ENGINE and not callee.get("hollow"):
            self.demand(target, state, USE | (0 if -1 in callee.get("reads", ()) else WRITE), line, label)
        is_script = (name, parent) in SCRIPT_CALLS or (bool(usr) and self.program.is_marked(usr) and not self.proof.bodies(usr))

        if self.proof.is_unseen(usr) and name not in PRIMITIVES and name != "operator()" and not callee.get("hidden") and not is_script:
            # Nobody has read the body, so it may use whatever it gets
            for argument in arguments:
                if self.kind_of(argument) in KINDS:
                    self.demand(argument, state, USE | WRITE, line, label)
                if self.is_context(argument):
                    self.gaps.append(Gap(line, "the lock scope", label, "goes to a function whose body nobody has read"))
        for index, is_written in self.program.whole_objects(node, self.kind_of).items():
            # Nobody has read what does this, but it reads the data of its source and replaces those of its target
            if index < len(arguments):
                self.demand(arguments[index] if index >= 0 else target, state, USE | (WRITE if is_written else 0), line, label)
        if callee.get("world_locked") and not state.world:
            self.gaps.append(Gap(line, "the world", label, "is not locked as a whole here"))

        if name in ENDS_OR_PLACES and parent in ("Entity", "ServerEntity") and target is not None and self.kind_of(target) == "":
            self.gaps.append(Gap(line, self.name_of(target), label, "is of a class whose objects have no lock and never end"))
        if name == "SetParent" and parent == "ServerEntity" and target is not None:
            self.demand(target, state, USE | WRITE | OWN, line, label)
            self.demand(arguments[0], state, USE, line, label)

            # Whoever relies on a holder that never changes does not ask again after scripts ran
            if self.object_root(target) is not None and state.is_fixed(self.object_root(target)) and not is_nobody(self.covers_of(arguments[0], state)):
                self.demand_covers(self.covers_now(target, state, HOLDER), state, f"the holder of {self.name_of(target)}", FIRST, line, label)
        if name == "operator()":
            self.keep_promise([target], line, state)
        if name not in SAME:
            self.keep_promise([item for index, item in enumerate(arguments) if index not in callee.get("world", ())], line, state)
        if name == "operator()" and parent in CALLBACKS and not self.closure_keys(target, usr):
            self.hand_over(target, arguments, line, state)
        if usr:
            self.hand_on(node, state)
        if is_script:
            # Handlers may read their arguments at once, and the entity of an event is the first of them
            first = target[2] if name == "Fire" and isinstance(target, tuple) and target[0] == "member" else target

            for argument in [*([] if first is None else [first]), *arguments]:
                if self.kind_of(argument) in KINDS:
                    self.demand(argument, state, NOW | SHARED, line, f"scripts called by {describe(target)}")
                    self.show_caller(self.covers_of(argument, state), f"scripts called by {describe(target)}", line)

    def leave_call(self, node: tuple, state: State, yes: State | None, no: State | None) -> tuple[State | None, State | None]:
        """What is known after a call, by what it answered."""

        _kind, usr, name, parent, target, arguments, line, _returns = node

        if isinstance(target, tuple) and target[0] == "var" and target[1] in self._mutexes:
            yes, no = self.after_guard_call(target[1], node, yes, no)
        elif name in BY_HAND and "mutex" in parent.lower() and self.program.is_of_library(node):
            yes, no = self.after_mutex_call(node, yes, no)
        elif self.program.resolve(usr) in self.proof.guards or self._asserted_by(usr):
            yes, no = (self.after_own_call(node, side) if side is not None else None for side in (yes, no))
        if name == "IsGlobal" and yes is not None and target is not None and self.single(target) is not None:
            root = self.single(target)
            yes = yes.with_covers({root: frozenset({GAME._replace(game=item.game) for item in yes.covers.get(root, {GAME})})})
        if name in TAKING:
            # The list has lost what it had, and whoever gets the result has it
            source = unwrap(node, PASS_THROUGH)
            taken = self.resolve(source[1]) if isinstance(source, tuple) and source[:1] == ("var",) else ""
            yes, no = (replace(side, members={GONE + key if key == taken else key: value for key, value in side.members.items() if key != GONE + taken}) if side is not None else None for side in (yes, no))
        if name == "operator=" and isinstance(target, tuple) and target[0] == "member" and target[4] == "storage" and arguments:
            yes = no = self.kept(target, arguments[0], state, yes)
        if name == "SetParent" and parent == "ServerEntity" and self.object_root(target) is not None:
            given = {facet: self.covers_of(arguments[0], state, facet.removeprefix(HOLDER)) for facet in FACETS[1:]}
            covers = {facet: frozenset(ALONE if item.kind == "none" else INSIDE if item.kind == "new" else item for item in value) for facet, value in given.items()}
            yes = no = self.placed_by(self.object_root(target), covers, yes, self.second_proofs(HOLDER, arguments[0], state))
            yes = no = self.adopt(target, arguments[0], state, yes)
        if name == "SetEntityLock" and parent == "ServerEntity":
            yes = no = self.share_lock(target, self.lock_owner(arguments[0]), state, yes)
        if name in LINK_CHANGES and self.is_link(target):
            yes, no = (self.part(side, f"the change of {unwrap(target, PASS_THROUGH)[1]}", line) if side is not None else None for side in (yes, no))
        if usr:
            yes, no = self.leave_callee(node, state, yes, 0), self.leave_callee(node, state, no, 1)

        together = {root for root in map(self.root, (target, *arguments)) if root is not None and is_new(state.covers.get(root, ()))}

        if len(together) > 1:
            yes, no = (side.entangled(together) if side is not None else None for side in (yes, no))
        if name == "operator==":
            sides = [*([] if target is None else [target]), *arguments]

            if len(sides) == 2:
                left, right = sides
                yes = self.related(left, right, self.related(right, left, yes))
                yes = self.same(left, right, self.same(right, left, yes))

        return yes, no

    def after_guard_call(self, guard: str, node: tuple, yes: State | None, no: State | None) -> tuple[State | None, State | None]:
        """Whatever is done to a guard may free its mutex, unless the method is known."""

        held, usr, name, is_library = self._mutexes[guard], self.program.resolve(node[1]), node[2], self.program.is_of_library(node)

        if name == "lock" if is_library else self.proof.leaves_held(usr, is_taken=True):
            # The guard still knows the mutex of the object that the way has led to at first
            held = frozenset(item for item in held if not any(name in self.unit.assigned or name in self.proof.movers for name in item.place.split(".")[:-1]))
            return tuple(replace(side, mutexes=side.mutexes | held) if side is not None else None for side in (yes, no))
        if name in KEEPS_MUTEX if is_library else self.proof.leaves_held(usr):
            return yes, no

        return tuple(replace(side, mutexes=side.mutexes - held) if side is not None else None for side in (yes, no))

    def after_mutex_call(self, node: tuple, yes: State | None, no: State | None) -> tuple[State | None, State | None]:
        """A mutex is taken or given back without a guard."""

        name, place = node[2], self.place(node[4])

        if BY_HAND[name]:
            held = frozenset({Mutex(place, name.endswith("_shared"))} if place is not None else ())
            return replace(yes, mutexes=yes.mutexes | held) if yes is not None else None, replace(no, mutexes=no.mutexes | held) if no is not None and not name.startswith("try") else no

        held = {item for side in (yes, no) if side is not None for item in side.mutexes if item.place == place}

        if place is None or not held or any(item.guard == CALLER for item in held):
            self.gaps.append(Gap(node[6], shown(place or name), "this function", "is given back here without having been taken here, and whoever has taken it still relies on it; let the function that takes a mutex give it back"))

        return tuple(replace(side, mutexes=side.mutexes - held) if side is not None else None for side in (yes, no))

    def _asserted_by(self, usr: str) -> list[tuple[str, str, bool]]:
        """The mutexes that are held after a call because the function checks that when it runs, each with the body that says so."""

        bodies = self.proof.bodies(usr) if usr else []
        return [(bodies[0], *item) for item in self.program.functions[bodies[0]]["asserted"]] if len(bodies) == 1 else []

    def after_own_call(self, node: tuple, state: State) -> State:
        """A method of a guard class has taken the mutex of its object or has given it back, or a function has checked that the mutex is held."""

        usr = self.program.resolve(node[1])
        left = self.proof.guards.get(usr, frozenset()) if node[2] != node[3] else frozenset()
        freed = {self.given_place(item.place, usr, node) for item in self.proof.held_by_guard(usr) if item.place not in {known.place for known in left}} if node[2] != node[3] else set()
        taken = {(self.given_place(way, body, node), is_shared) for body, way, is_shared in [*((usr, item.place, item.is_shared) for item in left if not item.guard), *self._asserted_by(node[1])]}
        return replace(state, mutexes=frozenset(item for item in state.mutexes if item.place not in freed) | {Mutex(place, is_shared) for place, is_shared in taken if place is not None})

    def eased(self, root: str, held: int, state: State) -> State:
        """An entity that may be the engine: its lock is taken here in case it is, until the end of the block."""

        def eased(item: Cover) -> Cover:
            # What the engine holds is no engine
            is_open = item.kind in ("entry", "covered", "game", "unknown", "lost") and not item.part
            return item._replace(game=EXCLUSIVE if held > 1 or item.game == EXCLUSIVE else READING) if is_open else item

        # What is not known yet may be asked later, and the answer then counts together with this lock
        covers = {root: frozenset({unknown("")}), **state.covers}

        return replace(
            state, eased=state.eased | {root},
            covers={name: frozenset(map(eased, value)) if name == root else value for name, value in covers.items()},
            also={name: frozenset(map(eased, value)) if name == root else value for name, value in state.also.items()},
        )

    def part(self, state: State, cause: str, line: int) -> State:
        """A link was changed: whoever was covered only through it, here or in a caller, is not covered any more."""

        self.parted = self.parted or (cause, line)

        def left(covers: frozenset[Cover]) -> frozenset[Cover]:
            return frozenset(
                item.lost(cause, line, link=item.link) if item.via and item.kind in ("covered", "through")
                else item._replace(line=line, cause=CUT + cause) if item.kind in ("entry", "through") and not item.line and self.may_be_linked(item.name) else item
                for item in covers
            )

        covers, also, adopted = ({name: left(value) for name, value in known.items()} for known in (state.covers, state.also, state.adopted))
        return replace(state, covers=covers, also=also, adopted=adopted, learned={})

    def may_be_linked(self, slot: tuple) -> bool:
        """Whether ``this``, a parameter or what holds it may be one end of a link; only a declared class of its own tells that it is not."""

        name = THIS if slot[0] == THIS else self.function["params"][slot[0]][0]
        return bool(slot[1]) or any(self.may_be(name, lineage) for lineage in self.program.links.values())

    def may_be_engine(self, root: str | None, cast: str | None) -> bool:
        """Whether the class of a checked cast or the declared one allows the engine; what holds an entity by ``SetParent`` has a lock."""

        base, above = split(root or "")
        own = (cast,) if cast else self.lineage_of(base)
        return not above and (not own or own[0] in self.program.engine_classes)

    def may_be_engine_slot(self, slot: tuple) -> bool:
        """The same for ``this``, a parameter or a field of one."""

        field_name, above = split(slot[1])
        return not above and (bool(field_name) or self.may_be_engine(THIS if slot[0] == THIS else self.function["params"][slot[0]][0], None))

    def is_shared_place(self, node) -> bool:
        """Whether a value is kept where several threads meet, such as a registry under its own mutex."""

        node = unwrap(node, PASS_THROUGH | ELEMENT_ACCESS)

        return isinstance(node, tuple) and node[0] == "member" and node[7] == "shared"

    def put_into(self, place, value, line: int, state: State | None) -> State | None:
        """Something gets into a place, and whoever finds the owner of the place finds the entities in it as well."""

        roots = self.entities_in(value, state) if state is not None and place is not None else set()

        if not roots:
            return state
        if self.is_shared_place(place):
            state = self.published(roots, self.name_of(place), line, state)
        if self.is_open_place(place):
            return self.found_by_others(roots, self.name_of(place), line, state)

        owner = self.owner_behind(place)

        if owner is None:
            name = self.program.variable_behind(self.unit, place)
            return self.kept_inside(self.resolve(name), roots, state) if name is not None and self._kind_of_variable(self.resolve(name)) == "" else state

        covers = through(self.covers_now(owner, state))
        covers = linked(covers, "", unwrap(place, PASS_THROUGH)[1]) if self.is_link(place) else covers

        if not covers or FREE in covers:
            return self.found_by_others(roots, self.name_of(place), line, state)

        for root in sorted(roots):
            # A holder tells more than a neighbour with a list
            state = self.adopted_by(root, covers, state) if root not in state.adopted else state

        return state

    def kept_inside(self, name: str, roots: set[str], state: State) -> State:
        """An object that is no entity has entities inside from now on: whoever finds it finds them."""

        roots = roots - {name}
        return replace(state.entangled(roots), holds={**state.holds, name: state.holds.get(name, frozenset()) | roots}) if roots and "." not in name else state

    def owner_behind(self, place):
        """The entity, or the part of one, that has a place inside."""

        node = unwrap(place, PASS_THROUGH | ELEMENT_ACCESS)

        while isinstance(node, tuple) and node and node[0] == "member" and node[7] != "shared":
            if self.kind_of(node[2]) in KINDS:
                return node[2]

            node = unwrap(node[2], PASS_THROUGH | ELEMENT_ACCESS)

        return None

    def published(self, roots: Iterable[str], place: str, line: int, state: State) -> State:
        """From now on other threads can find these entities and take their locks."""

        for root in sorted(roots):
            known = state.covers.get(root, frozenset())
            self.show_caller(known, place, line)

            for item in known:
                if item.kind == "entry":
                    add_need(self.needs, item.name, Need(NOW | SHARED, "a registry", line))
            if is_new(known):
                gone = frozenset({Cover("lost", f"others can find it in {place}", line)})
                state = state.found(gone).with_covers({root: known - MADE | gone})

        return state

    def show_caller(self, covers: Iterable[Cover], place: str, line: int, via: tuple = (), *, is_lent: bool = False) -> None:
        """Others can find an entity that the caller alone may have known before, and only a lock in the scope of the caller lasts longer than this function.

        ``is_lent`` tells that a callee has taken the lock in the scope at hand.
        """

        for item in covers:
            if item.slot and not item.engine:
                depth = item.depth if item.kind == "held" else self.depth if is_lent else 1
                add_need(self.needs, item.slot, Need(GIVEN if depth else LENT, place, line, via=via))

    def is_open_place(self, node) -> bool:
        """Whether others may find what is put here: in anything that this function has not made itself, but for an entity, which has a lock."""

        node = unwrap(node, PASS_THROUGH | ELEMENT_ACCESS)
        inside = False

        while isinstance(node, tuple) and node and node[0] == "member":
            if node[7] == "shared":
                return True
            if self.kind_of(node[2]) in KINDS:
                return False

            node, inside = unwrap(node[2], PASS_THROUGH | ELEMENT_ACCESS), True

        if not isinstance(node, tuple) or not node or node[0] != "var":
            return inside
        if node[1] == THIS:
            return inside and not self.function["owns_this"]

        name = self.resolve(node[1])
        return name in self.unit.references or (inside and (name in self.unit.borrowed or name in self.unit.handles))

    def given_away(self, value, place: str, line: int, state: State | None) -> State | None:
        """Entities are put where others may find them: one that only this thread has known needs its lock from now on."""

        if state is None:
            return None

        return self.found_by_others(self.entities_in(value, state), place, line, state)

    def found_by_others(self, roots: set[str], place: str, line: int, state: State) -> State:
        # Any other name of an entity that the caller has given has the same slot
        slots = {item.slot for root in roots for item in state.covers.get(root, ())}

        def found(covers: frozenset[Cover]) -> frozenset[Cover]:
            return frozenset(item._replace(found=True) if item.kind in ("entry", "through") and not item.engine and item.slot in slots else item for item in covers)

        for root in sorted(roots):
            self.show_caller(state.covers.get(root, ()), place, line)

        fresh = {root for root in roots if is_new(state.covers.get(root, ()))}
        gone = frozenset({Cover("lost", f"others can find it in {place}", line)})
        state = state.found(gone) if fresh else state
        return replace(
            state,
            covers={name: found(value - MADE | gone if name in fresh else value) for name, value in state.covers.items()},
            also={name: found(value) for name, value in state.also.items() if name not in fresh},
        )

    def entities_in(self, value, state: State) -> set[str]:
        """Names of the entities that a value is or has in it."""

        found: set[str] = set()
        pending = [value]

        while pending:
            node = pending.pop()

            if isinstance(node, list):
                pending.extend(node)
                continue
            if not isinstance(node, tuple) or not node:
                continue

            root = self.root(node)

            if root is not None:
                kind = self._kind_of_variable(root)
                found |= {root} if kind == "entity" else {root, f"{root}[]", *state.members.get(root, ())} if kind == "list" else {*state.holds.get(root, ())}
                found |= {self._aliases.get(name, name) for name in (*self._aliases, *state.covers) if not kind and name.startswith(f"{root}.")}
            elif node[0] == "record":
                pending.extend(item for _name, item in node[1])
            elif node[0] in ("other", "and", "or", "cond"):
                pending.extend(node[1:] if node[0] != "cond" else node[2:])
            elif node[0] == "call" and self.program.callees.get(node[1], {}).get("holds", True):
                pending.extend((node[4], *node[5]))

        return found

    @staticmethod
    def lock_owner(node):
        """The entity whose lock is given to another one."""

        node = unwrap(node)
        return node[4] if isinstance(node, tuple) and node[0] == "call" and node[2] == "GetEntityLock" else None

    def is_engine_lock(self, node) -> bool:
        """Whether an expression names the lock of the engine; a variable does only if it never gets another value."""

        source, owner = unwrap(node, PASS_THROUGH), self.lock_owner(node)
        return self.kind_of(owner) == ENGINE if owner is not None else isinstance(source, tuple) and source[0] == "var" and source[1] in self._engine_locks

    def adopt(self, target, holder, before: State, state: State | None) -> State | None:
        """An entity that nobody else knows gets a holder and is covered through it."""

        root = self.object_root(target)

        if state is None or root is None or is_nobody(self.covers_of(holder, before)):
            return state

        return self.adopted_by(root, through(self.covers_now(holder, before)) or frozenset({FREE}), state)

    def share_lock(self, target, owner, before: State, state: State | None) -> State | None:
        """An entity that nobody else knows shares the lock of another one, which covers it only while that very lock is held."""

        root = self.object_root(target)

        if state is None or root is None or owner is None or root in before.placed or is_nobody(self.covers_of(owner, before)):
            return state

        covers = self.covers_now(owner, before)

        if self.kind_of(owner) != ENGINE:
            covers = {item if item.kind in SAFE else Cover("unknown", "it shares a lock that may not be held itself") for item in covers}

        return self.adopted_by(root, through(covers) or frozenset({FREE}), state)

    def placed_by(self, root: str, covers: Mapping[str, frozenset[Cover]], state: State | None, second: Mapping[str, frozenset[Cover]] | None = None) -> State | None:
        """An entity has got another holder, so what was known about the old one is not about it any more."""

        if state is None:
            return None

        akin = state.akin(root)
        names = {name + facet for name in akin for facet in FACETS[1:]}
        state = self.with_doubles(root, akin, covers, state)

        if root.endswith("[]"):
            # The other elements stay where they are
            covers = {facet: value | state.covers.get(root + facet, frozenset({unknown("another element")})) for facet, value in covers.items()}

        state = state.with_covers({name + facet: value for name in akin for facet, value in covers.items()})
        return replace(
            state, placed=state.placed | akin, also={**state.also, **{name + facet: value for name in akin for facet, value in (second or {}).items() if facet in FACETS}},
            twins={name: value for name, value in state.twins.items() if value not in names},
            learned={name: value for name, value in state.learned.items() if not any(item in side for side in value for item in names)},
        )

    def with_doubles(self, root: str, akin: set[str], covers: Mapping[str, frozenset[Cover]], state: State) -> State:
        """Another variable may name the same entity without anybody knowing: what covered it through the old holder is gone for it too."""

        left = frozenset(item for item in state.covers.get(root, frozenset()) if item.kind != "new")
        return self.with_strays(self.lineage_of(split(root)[0]), {**covers, "": left}, state, akin) if left else state

    def with_strays(self, lineage: tuple[str, ...], covers: Mapping[str, frozenset[Cover]], state: State, akin: Iterable[str] = ()) -> State:
        """An entity of a class has got another holder, and any other name may stand for it, here and in whoever calls this function."""

        change = {}

        for name, known in state.covers.items():
            if split(name)[0] != name or name in akin or self._kind_of_variable(name) not in ("entity", "list") or not self.may_be(name, lineage) or state.is_fixed(name) or is_new(known):
                continue

            # A lock of its own covers an entity whoever holds it
            is_held = not any(item.kind in ("covered", "through", "entry") for item in known)
            change.update({name + facet: state.covers[name + facet] | value for facet, value in covers.items() if name + facet in state.covers and (facet or not is_held)})

        if not self._slots.keys() & akin:
            stray = STRAY + STRAY.join(lineage)
            change.update({stray + facet: state.covers.get(stray + facet, frozenset()) | value for facet, value in covers.items()})

        return state.with_covers(change)

    def kept(self, field: tuple, value, before: State, state: State | None) -> State | None:
        """An object that an entity has taken into a field is covered like the rest of the entity from now on."""

        root = self.object_root(value)

        if state is None or root is None or self._kind_of_variable(root) != "storage":
            return state

        return self.adopted_by(root, through(self.covers_now(field[2], before)) or frozenset({FREE}), state)

    def adopted_by(self, root: str, covers: frozenset[Cover], state: State) -> State:
        known = state.covers.get(root, frozenset())

        if is_new(known):
            left = known if root.endswith("[]") else known - MADE
            return (state if is_new(covers) else state.found(covers)).with_covers({root: left | covers})

        # Before that a parameter was what the caller gave, so what has changed for a new one is for the caller to know
        return replace(state, adopted={**state.adopted, root: covers}) if any(item.kind == "entry" for item in known) else state

    def parameter_index(self, node) -> int | None:
        node = unwrap(node)
        name = node[1] if isinstance(node, tuple) and node[0] == "var" else ""
        return next((index for index, (param, _kind) in enumerate(self.function["params"]) if param == name), None)

    def keep_promise(self, values: Iterable, line: int, state: State | None) -> None:
        """A callback that was promised a locked world is called, or goes where nobody knows about the promise."""

        for value in values if state is not None and not state.world and self.function["world"] else ():
            if self.parameter_index(value) in self.function["world"]:
                self.gaps.append(Gap(line, "the world", describe(value), "is not locked as a whole here, as the callback was promised"))

    def hand_over(self, target, arguments: list, line: int, state: State) -> None:
        """A callback gets entities as they are covered here, and may read them at once."""

        if is_open_callback(unwrap(target)):
            return

        index = self.parameter_index(target)

        for position, argument in enumerate(arguments):
            if self.kind_of(argument) not in KINDS:
                continue

            covers = self.covers_of(argument, state)

            if index is None or is_new(covers):
                # Nobody tells here whom the callback shows it to
                self.demand(argument, state, USE | SHARED, line, f"the callback {describe(target)}")
            if index is None:
                self.show_caller(covers, f"the callback {describe(target)}", line)
                continue

            handed = self.handed.setdefault((index, position), {facet: set() for facet in FACETS})

            for facet, known in handed.items():
                known |= self.exported(self.covers_of(argument, state, facet))

    def hand_on(self, node: tuple, state: State) -> None:
        """A callback parameter that goes on to a callee gets there what that one gives it."""

        for body in self.proof.bodies(node[1]):
            for (index, position), covers in self.proof.hands.get(body, {}).items():
                argument = node[5][index] if index < len(node[5]) else None
                own, passed = self.parameter_index(argument), self.passed(covers, node, state)
                is_unknown = own is None and not self.argument_keys(argument) and not self.program.is_nothing(argument) and not is_open_callback(unwrap(argument))

                if is_unknown or (own is not None and is_new(passed[""])):
                    self.demand_covers(passed[""], state, f"what {node[2]} passes", USE | SHARED, node[6], f"the callback {describe(argument)}")
                if is_unknown:
                    self.show_caller(passed[""], f"the callback {describe(argument)}", node[6])
                if own is not None:
                    known = self.handed.setdefault((own, position), {facet: set() for facet in FACETS})

                    for facet, value in passed.items():
                        known[facet] |= self.exported(value)

    def passed(self, covers: Mapping[str, frozenset[Cover]], node: tuple, state: State) -> dict[str, frozenset[Cover]]:
        """What a callee gives to a callback, in terms of this function."""

        return {facet: self.translate(value, node, state, f"what {node[2]} passes") for facet, value in covers.items()}

    def _is_access_check(self, usr: str, name: str, parent: str) -> bool:
        return parent in ("Entity", "ServerEntity") if name == "ValidateAccess" else True

    def check_access(self, node: tuple, state: State) -> State:
        """``ValidateEntityAccess`` answers at run time what only scripts know; where the proof knows it anyway, it is redundant."""

        value = node[5][0] if node[2] == "ValidateEntityAccess" else node[4]

        known = self.covers_of(value, state)

        if any(self.is_open(item) for item in known):
            self.useful_checks.add(node[6])
        elif known and not is_nobody(known) and not self.boundary:
            self.checks[node[6]] = self.name_of(value)

        state = self.probed(value, state)

        if node[2] != "ValidateEntityAccess":
            return state

        # An entity method asks only about the locks, and the function for arguments also about the end of life
        alive = state.living(self.one_life(value))
        self.useful_checks |= {node[6]} if alive is not state else set()
        return alive

    @staticmethod
    def is_open(item: Cover) -> bool:
        """Whether a run-time answer tells more than the proof: nothing is known, or it is up to the caller."""

        return item.kind in ("lost", "unknown", "entry", "through", "game")

    def probed(self, node, state: State) -> State:
        """A run-time answer proves cover for a moment; a stronger proof stays."""

        root = self.single(node)

        if root is None:
            root = self.name_of_holder(node)
        if self.kind_of(node) == ENGINE:
            return replace(state, game=max(state.game, 1))

        return self.confirmed(root, state, self.left_by_cast(node, state).get(root, frozenset()), self.cast_of(node)) if root is not None else state

    def confirmed(self, root: str, state: State, left: frozenset[Cover] = frozenset(), cast: str | None = None) -> State:
        known = state.covers.get(root, frozenset({unknown("")}))
        reading = READING if self.may_be_engine(root, cast) else ""

        def checked(item: Cover) -> Cover:
            if item.kind == "through" or item.part:
                # The lock that covers this one may be the Game lock that is held here for a while
                return Cover("covered", depth=self.depth, game=EXCLUSIVE if state.game or state.eased else "", part=True, given=item.slot)

            return Cover("covered", depth=self.depth, game=item.game or reading, given=item.slot)

        proof = frozenset(checked(item) if self.is_open(item) else item for item in known) | left
        return state.proved({root: proof, **({root + "[]": proof} if self.unit.kinds.get(root) == "list" else {})})

    def same(self, value, other, state: State | None) -> State | None:
        """Two names of one entity: a proof for either is a proof for both."""

        root = self.single(value)

        # Two that are null are equal as well
        if state is None or root is None or self._kind_of_variable(root) != "entity" or not (self.is_there(value, state) or self.is_there(other, state)):
            return state

        return state.proved({root + facet: self.covers_now(other, state, facet) for facet in FACETS})

    def related(self, value, other, state: State | None) -> State | None:
        """A comparison that tells who holds an entity."""

        if state is None:
            return None

        left, right = unwrap(value, SAME), unwrap(other, SAME)

        if not isinstance(left, tuple) or left[0] != "call" or not self.program.callees.get(left[1], {}).get("holder_cover"):
            return state

        held = self.single(left[4]) if self.kind_of(left[4]) in KINDS else None

        if held is None:
            return state

        known = {held + HOLDER + facet: self.covers_now(right, state, facet) for facet in FACETS[:-1]}

        # Two that are null are equal as well
        if not self.is_there(other, state):
            return state.proved({name: value - {NONE} | {ALONE} for name, value in known.items()}) if self.is_whole_answer(value) else state

        # A destroyed entity has no holder, so this one is alive
        return state.proved({**known, held: through(known[held + HOLDER])}).living(held)

    # Locks

    @contextmanager
    def in_scope(self, context, name: str, line: int, *, is_added: bool = False) -> Iterator[None]:
        """Act on the lock scope that an expression names; *is_added* tells that this gives it a lock and takes none away."""

        depth = self.depth_of(context)

        if depth is None or (depth == OUTERMOST and not is_added):
            self.gaps.append(Gap(line, "the lock scope", name, "may be any of those that are open; name it by the variable that opens it or by a parameter"))

        saved, self.depth = self.depth, max(depth or 0, 0)
        yield
        self.depth = saved

    def is_context(self, node) -> bool:
        """Whether an expression names a lock scope."""

        return self.kind_of(node) == "scope"

    def depth_of(self, context) -> int | None:
        """The depth of the lock scope that an expression names, 0 for one that the caller has opened; nothing if no proof can tell which one it is."""

        node = unwrap(context, PASS_THROUGH)

        while isinstance(node, tuple) and node and node[0] == "call" and node[2] == "GetContext":
            node = unwrap(node[4], PASS_THROUGH)

        if node is None:
            return self.depth
        if node[0] == "var":
            return self._scopes.get(node[1]) if node[1] not in self.unit.assigned else None
        if node[0] != "call":
            return None
        if node[2] in (THIS_CONTEXT, OUTER_CONTEXT):
            return self.depth if node[2] == THIS_CONTEXT else OUTERMOST

        # Until this function opens a scope of its own, the one that another function finds belongs to the caller
        return 0 if self.depth == 0 and self.proof.bodies(node[1]) else None

    def take(self, node: tuple, state: State) -> State:
        """A request for locks replaces or widens the set, and other threads run while this one waits."""

        name, target, arguments, line = node[2], node[4], node[5], node[6]

        with self.in_scope(target, name, line):
            state = (
                self.widen(state, name, line) if name == WIDEN else self.waited(state, name, line).weakened(name, line) if name in TAKE_MORE
                else self.drop(state, name, line, is_wait=name != "Release")
            )

            if name == TAKE_HOLDER:
                # It ends when the holder is covered, by this scope or by one around it, or when there is none
                root = self.object_root(arguments[0]) if arguments else None
                return state.with_covers({root + HOLDER: locked("covered", self.depth, state.covers.get(root + HOLDER, ())) | {ALONE}}) if root is not None else state
            if name == "Release":
                # The scope gives back the lock of the engine as well, if it is the one that has taken it
                state = replace(state, game=min(state.game, self._games[self.depth])) if self.depth else self.freed_game(state, None, name, line)

            return self.hold(state, {root for argument in arguments for root in self.named_values(argument)}, left=self.left_by_cast(arguments, state))

    def freed_game(self, state: State, root: str | None, name: str, line: int) -> State:
        """The Game lock is free from here on; one that this function has not taken was the lock of its caller."""

        if not state.game and root not in state.eased:
            self.free_for_caller(name, line)

        # Whatever was checked meanwhile, a part of the engine too, may have relied on that lock
        left = state.eased - {root}
        covers, also, adopted = ({name: value if name in left else released(value) for name, value in known.items()} for known in (state.covers, state.also, state.adopted))
        return replace(state, game=0 if root is None else state.game, eased=left, covers=covers, also=also, adopted=adopted)

    def lend(self, node: tuple, state: State | None) -> State | None:
        """The lock of an entity for its properties is taken, and only this function can give it back."""

        name, target, line = node[2], node[4], node[6]

        if state is None or name not in GIVES_BACK or self._is_half_of_pair():
            return state

        taken = self.object_root(target) or "", name, line, id(node)

        # Another pass of a loop takes it once more
        if taken in state.borrowed:
            self.keep_back([taken])

        self._fresh = replace(state, borrowed={**state.borrowed, taken: True})
        return self._fresh

    def gave_back(self, node: tuple, state: State | None) -> State | None:
        """The lock is given back that was taken last; whoever has not taken one would give back what another function relies on."""

        root, name, line = self.object_root(node[4]) or "", node[2], node[6]

        if state is None or name not in GIVES_BACK.values() or self._is_half_of_pair():
            return state

        taken = max((item for item in state.borrowed if item[0] == root and GIVES_BACK[item[1]] == name), key=lambda item: item[2], default=None)

        if taken is None or not state.borrowed[taken]:
            entity = f"the lock of {root.split('@')[0] or 'the engine'}"
            self.gaps.append(Gap(line, entity, name, "is not taken on every way to here, or given back already; take it and give it back in the same block"))

        return replace(state, borrowed={item: is_sure for item, is_sure in state.borrowed.items() if item != taken})

    def _is_half_of_pair(self) -> bool:
        """Whether the function itself is one of those that take or give back such a lock."""

        return self.function["name"].rsplit("::", 1)[-1] in {*GIVES_BACK, *GIVES_BACK.values()}

    def keep_back(self, borrowed: Iterable[tuple[str, str, int, int]]) -> None:
        """A way out that leaves the lock taken: every other thread will wait for it for ever."""

        for root, name, line, _call in borrowed:
            entity = f"the lock of {root.split('@')[0] or 'the engine'}"
            self.gaps.append(Gap(line, entity, name, f"is still held on some way out of the block; call {GIVES_BACK[name]} in a scope_exit right after it"))

    def free_for_caller(self, name: str, line: int) -> None:
        self.freed = self.freed or (name, line)

        if self._callee_scope is not None:
            self.gaps.append(Gap(line, "the Game lock", name, "may be held by the function that runs this callback"))

    def retain(self, value, name: str, line: int, state: State) -> State:
        root = self.object_root(value)

        if name != CAPTURE_FRESH:
            self.demand(value, state, NOW, line, name)

        # What is held of one element says nothing about the others
        if root is None or (root.endswith("[]") and self.single(value) is None):
            return state

        left = self.left_by_cast(value, state)

        # The engine has no lock that covers it for longer, so for the engine this neither asks nor takes anything
        if name == RETAIN_OWN and self.may_be_engine(root, self.cast_of(value)):
            left[root] = left.get(root, frozenset()) | self.for_engine(self.covers_now(value, state) or {unknown("")})

        return self.hold(state, {root}, holder=self.holder_of(value, state), left=left)

    @staticmethod
    def for_engine(covers: Iterable[Cover]) -> frozenset[Cover]:
        """What the covers say in case the entity turns out to be the engine, which no lock of an entity covers."""

        return frozenset(
            item._replace(engine=True, line=0, cause="") if item.kind in ("entry", "through", "game") else GAME._replace(engine=True, game=item.game)
            for item in covers if item.kind in ("entry", "through", "game", "unknown", "lost") or (item.kind == "covered" and item.game)
        )

    def left_by_cast(self, value, state: State) -> dict[str, frozenset[Cover]]:
        """What a lock or a check through a checked cast leaves open: a cast that failed has locked nothing."""

        result = {}

        for item in self.named_nodes(value):
            cast, name, root = self.cast_of(item), unwrap(item, SAME)[1], self.root(item)

            if cast is not None and name not in state.proper and root is not None:
                known = state.covers.get(root, frozenset())
                result[root] = self.for_engine(known) if cast == "ServerEntity" else known

        return result

    def hold(self, state: State, roots: Iterable[str], holder: frozenset[Cover] | None = None, left: Mapping[str, frozenset[Cover]] | None = None) -> State:
        held = frozenset({Cover("held", depth=self.depth)})
        change: dict[str, frozenset[Cover]] = {}

        for root in roots:
            open_cast = (left or {}).get(root, frozenset())
            change.update({name: self.held_here(name, state) | open_cast for name in {root, *state.for_twins({root: held})}})

            if holder is not None and root + HOLDER not in state.covers:
                change[root + HOLDER] = holder
            if self._kind_of_variable(root) == "list":
                change.update({name: self.held_here(name, state) for name in (root + "[]", *state.for_twins(dict.fromkeys(state.members.get(root, ()), held)))})

        if any(is_new(state.covers.get(name, ())) for name in change):
            state = state.found(through(held))

        return state.with_covers(change)

    def held_here(self, name: str, state: State) -> frozenset[Cover]:
        """Covers of an entity that a lock scope takes: what a scope around it holds already stays held when this one ends."""

        known = state.covers.get(name, frozenset())
        outer = {item for item in known if item.kind == "held" and item.depth < self.depth}
        return frozenset(outer if outer and outer == known else outer | locked("held", self.depth, known))

    def waited(self, state: State, cause: str, line: int, *, is_wait: bool = True) -> State:
        """Other threads had a turn, so every entity that no lock kept meanwhile may be gone.

        A wait gives the locks of all scopes of the thread away and takes them back at its end.  Only what nobody else can find is safe then;
        a mere release leaves the scopes around this one alone.
        """

        if is_wait:
            self.turned = self.turned or (cause, line)

            for root, _name, taken, _call in sorted(state.borrowed):
                entity = f"the lock of {root.split('@')[0] or 'the engine'}"
                self.gaps.append(Gap(line, entity, cause, f"is held since line {taken}, and whoever has the entities that this waits for may wait for it; take the locks of entities first"))

        def kept(root: str) -> bool:
            covers = state.covers.get(root, frozenset())
            return bool(covers) and all(
                item.kind in ("new", "free", "none") or (item.kind == "game" and state.game)
                or (not is_wait and item.depth < self.depth and item.kind in ("held", "covered", "entry", "through")) for item in covers
            )

        return state.suspected([root for root in self.current_roots() if not kept(root)], Launch(line, cause, ""))

    def leave_empty(self, cause: str, line: int) -> None:
        """The scope at hand gives its locks away while it waits, and has none at all if that fails."""

        for calls in self._emptied:
            calls[cause, line] = min(self.depth, calls.get((cause, line), self.depth))

    def widen(self, state: State, cause: str, line: int) -> State:
        """The current scope has its locks and more of them after a wait."""

        self.leave_empty(cause, line)

        if self.depth == 0:
            self.widened = self.widened or (cause, line)

        self.judge_foreign_scope(cause, line)
        return self.waited(state, cause, line).weakened(cause, line)

    def judge_foreign_scope(self, cause: str, line: int) -> None:
        """Whoever runs a callback goes on with its own locks, also when it swallows the failure of a wait in there."""

        if self._callee_scope is not None and self.depth <= self._callee_scope:
            self.gaps.append(Gap(line, "the lock scope", cause, "belongs to the function that runs this callback"))

    def drop(self, state: State, cause: str, line: int, *, is_wait: bool = True) -> State:
        """The locks of the current scope are released; those of the scopes around it stay."""

        self.leave_empty(cause, line)
        state = self.waited(state, cause, line, is_wait=is_wait)

        if self.depth == 0:
            self.replaced = self.replaced or (cause, line)

        self.judge_foreign_scope(cause, line)

        def dropped(covers: frozenset[Cover]) -> frozenset[Cover]:
            result = set()

            for item in covers:
                gone = item.lost(cause, line)

                if item.engine:
                    result.add(item)
                elif item.kind == "held":
                    result.add(item if item.depth < self.depth else gone)
                elif item.kind == "entry" and self.depth > 0:
                    result.add(item if item.line else item._replace(line=line, cause=cause))
                else:
                    result.add(item if item.kind in FIXED else gone)

            return frozenset(result)

        def left_of(name: str, value: frozenset[Cover]) -> frozenset[Cover]:
            above = split(name)[1]

            if not above:
                return dropped(value)
            if state.is_private(name):
                return value

            # The holder that an entity keeps for life goes on under the locks of the scopes around this one
            return settled_for_life(dropped(value), cause, line) if above == HOLDER and state.is_fixed(name) else moved(value, cause, line)

        covers = {name: left_of(name, value) for name, value in state.covers.items()}
        adopted = {name: dropped(value) for name, value in state.adopted.items()}
        twins = {name: value for name, value in state.twins.items() if state.is_fixed(value)}
        return replace(state, covers=covers, also={}, learned={}, twins=twins, adopted=adopted, world=state.world if 0 < state.world <= self.depth else 0)

    def leave_callee(self, node: tuple, before: State, state: State | None, answer: int) -> State | None:
        """What a call did to the locks and to the values of its reference parameters, and what its answer proves."""

        _kind, usr, name, parent, target, arguments, line, returns = node
        bodies = self.proof.bodies(usr)

        if state is None or not bodies:
            return state
        if target is None and name == parent and not returns and self.function["owns_this"] and (left := self.made_by(node)) != {NEW}:
            # The constructor of a base works on the object at hand
            state = state.with_covers({THIS: left})
        if self.lambdas_inside(node):
            before = state  # A callee that leaves everything as it was undoes nothing that the callbacks have done

        replaced = any(body in self.proof.replaces for body in bodies)
        state = self.changed_by(node, state)
        placed = {slot[0] for body in bodies for slot in self.proof.places.get(body, {}) if slot[1] == HOLDER}
        change: dict[str, frozenset[Cover]] = {}
        same: set[str] = set()
        function = self.program.functions[bodies[0]]

        for slot in dict.fromkeys(slot for body in bodies for slot in self.proof.exits.get(body, ())):
            value = target if slot[0] == THIS else arguments[slot[0]] if slot[0] < len(arguments) else None
            root = self.object_root(value) if value is not None else None
            # A body that gives its parameter another value says nothing about the one of the caller
            ends = [self.proof.exits[body].get(slot, "silent") if body in self.proof.exits else "held" for body in bodies]
            others = state.covers.get(root, frozenset()) if root is not None and root.endswith("[]") and self.single(value) is None else None

            # Whatever a callee holds of one element says nothing about the others
            if root is None or (others is not None and all(isinstance(end, str) for end in ends)):
                continue
            if all(end in ("held", "guarded") for end in ends):
                left = self.for_engine(before.covers.get(root, frozenset())) if "guarded" in ends else frozenset()
                change[root] = self.held_here(root, state) | left
                state = state.found(frozenset({Cover("covered", depth=self.depth)})) if is_new(state.covers.get(root, ())) else state
            elif all(end in ("held", "guarded", "same") for end in ends):
                same.add(root)
            elif all(isinstance(end, str) for end in ends):
                if replaced and "silent" not in ends:
                    change[root] = launched(before.covers.get(root, frozenset()), name, line)
            elif slot[0] in function["outputs"]:
                # The variable of the caller may name another entity now, and a list may have others
                values = frozenset().union(*(end if not isinstance(end, str) else {Cover("entry", slot)} for end in ends))
                change[root] = self.translate(values, node, before, f"a value that {name} assigned")
                known = before.unchecked.get(root + "[]", before.unchecked.get(root))
                doubt = Launch(0, f"what {name} assigned", "", is_place=True) if any((body, slot[0]) in self.program.spoils for body in bodies) else known
                state = self.suspect(root, doubt, state.forgotten(root) if others is None else state)
            elif slot[0] in placed:
                # Its cover through the old holder went with that one
                untouched = state.covers.get(root, frozenset()) if "silent" in ends else frozenset()
                change[root] = untouched | self.translate(frozenset().union(*(end for end in ends if not isinstance(end, str))), node, before, f"what {name} has left of its cover")
            elif replaced:
                change[root] = frozenset(item.lost(name, line) for item in state.covers.get(root) or {NONE})

            if root in change and others is not None:
                change[root] |= others
            if root in change and self._kind_of_variable(root) == "list":
                change[root + "[]"] = change[root]

                if all(end == "held" for end in ends):
                    # The list is as it was, so the callee has locked everything that is known to be in it
                    change.update({name: self.held_here(name, state) for name in state.for_twins(dict.fromkeys(state.members.get(root, ()), change[root]))})

        state = state.with_covers({**{name: value for root, value in change.items() for name in state.names_of(root)}, **change})

        if same:
            same |= {name for root in same for name in state.names_of(root)}
            state = replace(
                state,
                covers={**state.covers, **{name: before.covers[name] for name in same if name in before.covers}},
                also={**state.also, **{name: before.also[name] for name in same if name in before.also}},
            )
        for body in bodies:
            for slot, covers in self.proof.adopts.get(body, {}).items():
                value = target if slot[0] == THIS else arguments[slot[0]] if slot[0] < len(arguments) else None
                root = self.object_root(value) if value is not None else None

                if root is not None:
                    state = self.adopted_by(root, self.translate(covers, node, before, name), state)

        state = self.leave_placed(node, before, state, bodies)

        for slot, item in self.proof.need(usr).items():
            # What had to be locked for that is not new
            if not item.level & GIVEN or item.level & SHARED:
                continue

            roots = {root for root in (*self.entities_in(self.value_of_slot(slot, node), state), self.name_of_slot(slot, node)) if root in state.covers}

            if item.level & GIVEN == LENT:
                # On some way the scope at hand has their locks now
                held = {root: state.covers[root] | self.held_here(root, state) for root in roots}
                state = (state.found(frozenset({Cover("covered", depth=self.depth)})) if any(map(is_new, held.values())) else state).with_covers(held)
            else:
                state = self.found_by_others(roots, item.what, line, state)

        if len(bodies) > 1:
            return state

        proofs = {
            self.name_of_slot(slot, node): self.translate(covers, node, state, name) for slot, covers in self.proof.learns.get(bodies[0], ({}, {}))[answer].items()
            if self.single(target if slot[0] == THIS else arguments[slot[0]] if slot[0] < len(arguments) else None) is not None
        }
        return state.proved({key: self.with_own_lock(key, covers, state) for key, covers in proofs.items() if key is not None})

    @staticmethod
    def with_own_lock(root: str, proof: frozenset[Cover], state: LockState) -> frozenset[Cover]:
        """What a callee has checked cannot tell that the Game lock is held here, and exclusively, in case the entity is the engine."""

        known = [item for item in state.covers.get(root, ()) if item.kind not in SAFE]

        if not known or any(item.game != EXCLUSIVE for item in known):
            return proof

        return frozenset(item._replace(game=EXCLUSIVE) if item.kind == "covered" and item.game == READING else item for item in proof)

    def changed_by(self, node: tuple, state: State) -> State:
        """What a call has done to the locks of this function when it is over."""

        bodies, name, line = self.proof.bodies(node[1]) if node[1] else [], node[2], node[6]

        def any_of(table: dict) -> bool:
            return any(body in table for body in bodies)

        if any_of(self.proof.replaces) or any_of(self.proof.widens):
            # The callee may act on every scope that it gets and on the present one
            for context in [None, *(item for item in (node[4], *node[5]) if self.is_context(item))]:
                with self.in_scope(context, name, line):
                    state = self.drop(state, name, line) if any_of(self.proof.replaces) else self.widen(state, name, line)
        elif any_of(self.proof.waits):
            state = self.waited(state, name, line).weakened(name, line)
        if any_of(self.proof.cuts):
            state = self.part(state, name, line)
        if any_of(self.proof.frees):
            if not state.game:
                self.free_for_caller(name, line)

            state = replace(
                state, game=0, eased=frozenset(), covers={name: released(value) for name, value in state.covers.items()}, also={name: released(value) for name, value in state.also.items()},
                adopted={name: released(value) for name, value in state.adopted.items()},
            )

        return state

    def leave_placed(self, node: tuple, before: State, state: State, bodies: list[str]) -> State:
        """The new holders that a callee gave to entities of this function."""

        name = node[2]
        moves: dict[str, dict[str, frozenset[Cover]]] = defaultdict(dict)

        for slot in {slot for body in bodies for slot in self.proof.places.get(body, {})}:
            root = self.name_of_slot((slot[0], split(slot[1])[0]), node)

            if root is None:
                continue

            covers = frozenset().union(*(self.proof.places.get(body, {}).get(slot, frozenset({Cover("entry", slot)})) for body in bodies))
            moves[root][split(slot[1])[1]] = self.translate(covers, node, before, name)

        for root, covers in moves.items():
            state = self.placed_by(root, covers, state)

        for body in bodies:
            for lineage, covers in self.proof.strays.get(body, {}).items():
                state = self.with_strays(lineage, {facet: self.translate(value, node, before, f"what {name} has left of others") for facet, value in covers.items()}, state)

        return state

    # Statements

    def _statement_seq(self, node: tuple, state: State | None) -> State | None:
        state = super()._statement_seq(node, state)
        self._blocks.pop()
        return state

    def open_block(self, state: State | None) -> None:
        super().open_block(state)
        self._blocks.append((self.depth, state.game, state.eased, state.mutexes, state.borrowed) if state is not None else (self.depth, 0, frozenset(), frozenset(), {}))

    def close_block(self, index: int, state: State | None, *, failed: bool = False) -> State | None:
        """With a block end the lock scopes, the mutexes and the use of the Game lock that began in it."""

        state = super().close_block(index, state, failed=failed)
        depth, game, eased, mutexes, borrowed = self._blocks[index]

        if state is not None:
            state = self.closed(depth, mutexes, state)

            if state.borrowed.keys() - borrowed.keys():
                self.keep_back(sorted(state.borrowed.keys() - borrowed.keys()))
                state = replace(state, borrowed={item: is_sure for item, is_sure in state.borrowed.items() if item in borrowed})

            if state.game > game or state.eased - eased:
                left = state.eased & eased
                state = replace(state, game=min(state.game, game), eased=left, covers={
                    name: value if name in left else released(value) for name, value in state.covers.items()
                }, also={}, adopted={name: released(value) for name, value in state.adopted.items()})

        self.depth = depth
        return state

    def closed(self, depth: int, mutexes: frozenset[str], state: LockState) -> LockState:
        """The lock scopes below a depth have ended, and with them what they covered; a mutex taken by hand or by a field stays taken."""

        if state.mutexes - mutexes:
            state = replace(state, mutexes=frozenset(item for item in state.mutexes if item in mutexes or not item.guard or is_below(item.guard, THIS)))
        if self.depth <= depth:
            return state

        end = "the end of the nested lock scope"
        covers, adopted = (
            {name: frozenset(item.lost(end) if item.kind in ("held", "covered") and item.depth > depth else item for item in value) for name, value in known.items()}
            for known in (state.covers, state.adopted)
        )
        return replace(state, covers=covers, adopted=adopted, also={}, world=state.world if state.world <= depth + 1 else 0)

    def here(self, state: State) -> object:
        return self.depth, state.mutexes

    def back_to(self, place: object, state: State) -> State:
        depth, mutexes = place
        state = self.closed(depth, mutexes, state)
        self.depth = depth
        return state

    def leave(self, state: State | None, depth: int) -> State | None:
        saved = self.depth
        state = super().leave(state, depth)
        self.depth = saved
        return state

    def fail(self, state: State | None, thrown: tuple[str, ...] | None = None) -> State | None:
        # Only the lock itself is excused, not what follows it
        if state is not None and state is self._fresh:
            self._fresh = None
            return None

        saved = self.depth
        left = super().fail(state, thrown)
        self.depth = saved

        if left is not None and left.borrowed:
            self.keep_back(sorted(left.borrowed))

        return left

    def _statement_decl(self, node: tuple, state: State) -> State | None:
        _kind, name, _kind_of_it, value, _line = node
        source = unwrap(value)

        if isinstance(source, tuple) and source[0] == "call" and source[2] == "ScopedSyncContext":
            self.depth += 1
            self._scopes[name], self._games[self.depth] = self.depth, state.game
            return self.visit(value, state)
        if self._kind_of_variable(name) == "scope":
            self._scopes[name] = self.depth_of(source)
        if self.is_engine_lock(source) and name not in self.unit.assigned:
            self._engine_locks.add(name)

        taken = self.taken_by(value, name)

        if taken and self.is_plain_guard(name):
            state = self.visit(value, state)
            self._mutexes[name] = taken
            return replace(state, mutexes=state.mutexes | taken) if state is not None else None

        return super()._statement_decl(node, state)

    def is_plain_guard(self, name: str) -> bool:
        """Whether only the code around a guard does something to it: whoever gets it by a reference may free its mutex at any time."""

        guard = ("var", name)

        for tree in self.trees():
            nodes = list(walk(tree))
            is_home = any(node[0] == "decl" and node[1] == name for node in nodes)
            calls = [node for node in nodes if node[0] == "call" and (is_home or node[2].startswith("~"))]
            known = sum(node[4] == guard or (node[2] in WAITS and self.program.is_of_library(node) and guard in node[5]) for node in calls)

            if sum(node == guard for node in nodes) != known:
                return False

        return True

    def _statement_loop(self, node: tuple, state: State) -> State | None:
        """What the head of a loop declares ends with the loop."""

        left = super()._statement_loop(node, state)
        return replace(left, mutexes=left.mutexes & state.mutexes) if left is not None else None

    def _statement_range(self, node: tuple, state: State) -> State | None:
        _kind, names, _element, source, body, line = node
        state = super()._statement_range(node, state)
        root = self.root(source[1][0]) if source[1] else None

        if state is None or root is None or not self._checks_first(names, body, root) or self.interrupted(body, state, "the loop", line) is not state or self.program.tree_launches(self.unit, body):
            return state

        # Every element was asked before anything else could happen
        return self.confirmed(root, state).living(root).living(root + "[]")

    def _checks_first(self, names: list, body, root: str) -> bool:
        """Whether a loop asks at run time about every entity of each element: the checks come first, nothing goes on behind the loop early, and the list stays as it is."""

        asked, first = set(), body

        while isinstance(first, tuple) and first[0] == "seq" and first[1] and isinstance(first[1][0], tuple) and first[1][0][0] == "seq":
            first = first[1][0]

        for statement in first[1] if isinstance(first, tuple) and first[0] == "seq" else [first]:
            call = statement[1] if isinstance(statement, tuple) and statement[0] == "expr" else None

            if not isinstance(call, tuple) or call[0] != "call" or call[2] != "ValidateEntityAccess" or not call[5]:
                break

            asked.add(self.root(call[5][0]))

        if not asked & {*names} or any(name not in asked and self.leads_to_entity(name) for name in names):
            return False

        return not any(
            item[0] in ("break", "lambda") or (item[0] == "call" and item[2] == "operator()") or
            any(variable_of(self.root(place) or THIS) == variable_of(root) for place in self.program.changed_by(self.unit, item)) for item in walk(body)
        )

    def enter_range(self, origin: str, names: list, source, state: State) -> State:
        covers = {facet: self.covers_of(source, state, facet) for facet in FACETS}
        state = super().enter_range(origin, names, source, state).with_covers({origin + facet: cover for facet, cover in covers.items()})
        return replace(state, fixed=state.fixed | {origin}) if any(name in self.unit.fixed for name in names) else state

    def enter_element(self, name: str, element: str, source, state: State) -> State:
        covers = {facet: state.covers.get(element + facet, self.covers_of(source, state, facet)) for facet in FACETS}
        also = {facet: state.also[element + facet] for facet in FACETS if element + facet in state.also}
        state = self.outdate(name, super().enter_element(name, element, source, state))

        if self._kind_of_variable(name) not in KINDS:
            # A pair belongs to its container, and a prototype to nobody
            return state.with_covers({item + facet: cover for facet, cover in covers.items() if cover - NOTHING for item in (name, name + "[]")}) if self.leads_to_entity(name) else state

        names = (name, name + "[]") if self.unit.kinds[name] == "list" else (name,)
        covers = {facet: cover or frozenset({unknown(f"an element of {self.name_of(source)}")}) for facet, cover in covers.items()}
        state = state.with_covers({item + facet: cover for facet, cover in covers.items() for item in names})
        return replace(state, also={**state.also, **{item + facet: cover for facet, cover in also.items() for item in names}}) if also else state

    def enter_parameter(self, name: str, kind: str, argument, state: State) -> State:
        again, before = self._again_covers.get(name, {}), state
        state = self.outdate(name, super().enter_parameter(name, kind, argument, state))

        if kind == "scope":
            self._scopes[name] = self.depth_of(argument) if argument is not None else None

        promised = {item for item in self._promised if is_below(item.place, name)}
        state = replace(state, mutexes=state.mutexes | promised) if promised else state

        if name in self._aliases:
            return state
        if (self.unit.path, name) in self.proof.open_params:
            covers = {facet: frozenset({unknown("an argument of a callback that is called without locks")}) for facet in FACETS}
        elif argument is not None and not again:
            return state
        else:
            covers = {facet: self.covers_of(argument, before, facet) for facet in FACETS} if argument is not None else self._lambda_values.get(name, self._lambda_source)

        covers = {facet: cover | again.get(facet, frozenset()) for facet, cover in covers.items()}

        if kind in KINDS:
            covers = {facet: cover or frozenset({unknown("an argument of a callback")}) for facet, cover in covers.items()}

        elif not self.leads_to_entity(name):
            return state

        return state.with_covers({item + facet: cover for facet, cover in covers.items() if kind in KINDS or cover - NOTHING for item in (name, name + "[]")})

    def known_again(self) -> object:
        return super().known_again(), {name: dict(covers) for name, covers in self._again_covers.items()}

    def run_again(self, entry: dict, arguments: list | None, state: State) -> State:
        for index, (name, kind) in enumerate(entry["params"]):
            if kind in KINDS and arguments is not None and index < len(arguments):
                known = self._again_covers.setdefault(name, {})
                second = self.second_proofs("", arguments[index], state)

                for facet in FACETS:
                    known[facet] = known.get(facet, frozenset()) | self.cheaper(self.covers_of(arguments[index], state, facet), second.get(facet), state)

        dropped = self.interrupted(entry["body"], state, "a recursive call", 0)
        return super().run_again(entry, arguments, dropped)

    def run_lambda(self, key: str, arguments: list | None, state: State | None) -> tuple[State | None, State | None]:
        depth, site = self.depth, self._site

        if state is not None and key in state.outdated:
            name = next(name for name, keys in sorted(self.unit.copiers.items()) if key in keys)
            self.gaps.append(Gap(self.unit.lambdas[key]["line"], name.split("@")[0], "a lambda", "has got another value since the lambda has made its copy of it"))

        self._lambda_results.append({facet: set() for facet in FACETS})

        mutexes = self.mutexes_for(key, arguments, state) if state is not None else frozenset()
        state = replace(state, mutexes=state.mutexes | mutexes) if mutexes else state
        around, self._promised = self._promised, mutexes

        if state is not None and self._world_keys & {key, self.unit.lambdas[key]["pattern"]}:
            # Some callees run their callback while they hold the whole world, but only that one
            sides = super().run_lambda(key, arguments, replace(state, world=self.depth + 1))
            result = tuple(replace(side, world=state.world) if side is not None else None for side in sides)
        else:
            result = super().run_lambda(key, arguments, state)

        if mutexes:
            result = tuple(replace(side, mutexes=side.mutexes - mutexes) if side is not None else None for side in result)

        self._promised = around
        self._closure_results[key, site] = {facet: frozenset(item) for facet, item in self._lambda_results.pop().items()}
        self.depth = depth
        return result

    @staticmethod
    def promised_mutexes(entry: dict) -> frozenset[Mutex]:
        """What whoever calls a function or a lambda holds for it."""

        return frozenset(Mutex(way, is_shared, CALLER) for way, is_shared in entry["mutexes"])

    def mutexes_for(self, key: str, arguments: list | None, state: State) -> frozenset[Mutex]:
        """The same for a lambda, after a look whether they are held where it runs: nobody asks a function object for them."""

        entry = self.unit.lambdas[key]
        params = [name for name, _kind in entry["params"]]

        for way, is_shared in sorted(entry["mutexes"]):
            root, dot, rest = way.partition(".")
            given = arguments[params.index(root)] if root in params and arguments is not None and params.index(root) < len(arguments) else None
            base = self.place(given) if root in params else self.resolve(root)
            how = self.held_as(base + dot + rest if base is not None else None, state)

            if how != EXCLUSIVE and not (how and is_shared):
                self.gaps.append(Gap(entry["line"], shown(way), "a lambda", "is held only for reading where the lambda runs" if how else "is not held where the lambda runs"))

        return self.promised_mutexes(entry) - state.mutexes

    def give_elements(self, node: tuple, state: State | None) -> None:
        super().give_elements(node, state)
        self._lambda_source = dict.fromkeys(FACETS, frozenset())

        if state is not None and self.program.callees.get(node[1], {}).get("owner") != "audited":
            given = [item for item in (node[4], *node[5]) if self.kind_of(item) in KINDS or (isinstance(item, tuple) and not self.argument_keys(item))]
            self._lambda_source = {facet: self.covers_of(given, state, facet) for facet in FACETS}

    def run_argument_lambdas(self, node: tuple, state: State, launch: Launch | None) -> State | None:
        saved = self._lambda_source, self._lambda_values

        if self.lambdas_inside(node):
            # A callback may get the new entities of the call under names of its own, and whatever it does to one of them is done to all
            state = state.entangled(self.entities_in([node[4], *node[5]], state))

        self._lambda_values = {**self._lambda_values, **self.values_of_callbacks(node, state)}

        scope, callee, keys = self._callee_scope, self.program.callees.get(node[1], {}), self._world_keys
        self._world_keys = {key for index in callee.get("world", ()) if index < len(node[5]) for key in self.argument_keys(node[5][index])}
        is_engine_code = callee.get("owner") == "audited" and bool(self.lambdas_inside(node))

        if is_engine_code:
            # What the callee does to the locks it may do before it runs the callback
            self._callee_scope, state = self.depth, join(state, self.changed_by(node, state))

        result = super().run_argument_lambdas(node, state, launch)
        self._lambda_source, self._lambda_values = saved
        self._callee_scope, self._world_keys = scope, keys

        if is_engine_code and result is not None and (result.game < state.game or state.eased - result.eased):
            self.gaps.append(Gap(node[6], "the Game lock", node[2], "is given away by the callback that it runs"))

        return result

    def values_of_callbacks(self, node: tuple, state: State) -> dict[str, dict[str, frozenset[Cover]]]:
        """Covers of the parameters of the callbacks in a call, as the callee passes them."""

        result: dict[str, dict[str, set[Cover]]] = {}
        arguments = node[5]

        for body in self.proof.bodies(node[1]) if node[1] else ():
            for (index, position), covers in self.proof.hands.get(body, {}).items():
                for key in self.argument_keys(arguments[index]) if index < len(arguments) else ():
                    params = self.unit.lambdas[key]["params"]

                    if position >= len(params):
                        continue

                    known = result.setdefault(params[position][0], {facet: set() for facet in FACETS})

                    for facet, value in self.passed(covers, node, state).items():
                        known[facet] |= value

        return {param: {facet: frozenset(value) for facet, value in covers.items()} for param, covers in result.items()}

    def returned(self, value, state: State | None, line: int) -> None:
        if state is None:
            return

        self.demand_one_name(value, "return", line)

        if self.is_context(value) and self.depth_of(value) in (None, OUTERMOST):
            self.gaps.append(Gap(line, "the lock scope", "return", "may be any of those that are open; a function gives back only the present one or one that it got"))
        if self.function["export"] and not self._lambda_results and self.kind_of(value) == "storage" and any(item.kind not in ("new", "free", "none") for item in self.covers_of(value, state)):
            # A script keeps what it gets for as long as it wants, while the locks may be gone by the next statement
            self.gaps.append(Gap(line, self.name_of(value), "the script", "is a live part of an entity"))

    def with_result(self, value, launch: Launch | None, state: State) -> State:
        covers = {}

        for facet in FACETS:
            covers[RESULT + facet] = self.covers_of(value, state, facet) if value is not None else frozenset()

        if any(item.link for item in covers[RESULT]) and not self.is_borrowed(value):
            covers[RESULT] = linked(covers[RESULT], "")
        if value is not None and self.cast_of(value) is not None:
            # The result may be null although there is an entity
            covers[RESULT] |= NOTHING

        return super().with_result(value, launch, state).with_covers(covers)

    def finished(self, _value, state: State | None) -> None:
        if state is None:
            return

        for facet in FACETS:
            covers = state.covers.get(RESULT + facet, frozenset())

            if self._lambda_results:
                self._lambda_results[-1][facet] |= covers
            else:
                self.result[facet] |= self.exported(covers)

        if not self._lambda_results:
            self._ends.append(state.forgotten(RESULT))

    def attempt(self, follow: Callable[[], State | None], tree, state: State, block: Protected, line: int) -> tuple[State | None, State | None]:
        self._emptied.append({})
        left = super().attempt(follow, tree, state, block, line)
        self._emptied.pop()
        return left

    def interrupted(self, tree, state: State | None, name: str, line: int) -> State | None:
        if state is None:
            return None

        calls = list(self.program.immediate_calls(self.unit, tree, banned_too=True))
        emptied = self._emptied[-1] if self._emptied else {}
        requests = [call for call in calls if self.calls_one_of(call, TAKE_ONLY | {WIDEN}, self.proof.replaces, self.proof.widens)]

        # A wait that fails leaves the scope empty that it was to fill, and gives every other one its locks back. A scope of the block itself is over
        if any(emptied.get((call[2], call[6]), 0) <= self.depth for call in requests):
            return self.drop(state, name, line)
        if requests or any(self.calls_one_of(call, TAKE_MORE, self.proof.waits) for call in calls):
            return self.waited(state, name, line).weakened(name, line)

        return state


def way_into(value) -> tuple | None:
    """The use of a field with a mutex that leads to a value by the accessors of a library alone."""

    while isinstance(value, tuple) and value:
        if value[0] == "member" and value[5].startswith(UNWATCHED):
            return value
        if value[0] == "member":
            value = value[2]
        elif value[0] == "call" and value[2] == "operator[]" and value[3] in MAPS:
            return None
        elif value[0] == "call" and value[2] not in TAKING and (value[2] in LOOKERS or (value[2] == value[3] and len(value[5]) == 1)):
            value = value[4] if value[4] is not None else value[5][0] if value[5] else None
        elif value[0] == "other" and len(value[1]) == 1:
            value = value[1][0]
        else:
            return None

    return None


def _open_callbacks(program: Program, unit, node: tuple) -> list[str]:
    """Lambdas that a statement puts into such a field."""

    if node[0] == "assign":
        target, value = node[1], node[2]
    elif node[0] == "call" and node[2] == "operator=" and node[5]:
        target, value = node[4], node[5][0]
    else:
        return []

    value = unwrap(value)
    return [value[1]] if is_open_callback(target) and isinstance(value, tuple) and value[0] == "lambda" else []
