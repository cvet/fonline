"""Proof that nothing new is given to an entity whose destruction has already begun, and that whoever begins one ends it.

An entity is marked as being destroyed before its scripts hear about it, and only then its contents, players and views
are taken from it.  Its data can still be read, but what is added now may stay on a destroyed entity.  A method that gives
its entity something new carries ``FO_LTA_BEFORE_DESTRUCTION``, and so does a parameter whose argument gets it; ``SetParent``
asks the same of the new holder.

Unlike a destroyed entity, one that is being destroyed is still found by every lookup, so a value is *sound* only after
``IsDestroying()`` has answered no, or while nobody but the function that created the entity knows it.  Scripts and
waits for locks take that knowledge away.  A function that relies on ``this`` or on a parameter passes the question to
its callers as a *need*; script methods have no analyzed callers and have to ask themselves.

Everybody else leaves such an entity to the function that has begun to destroy it, and the life proof lets that function use
it after scripts.  So a destruction begins only after the same question, and the function that has begun it ends it on every
normal way out, by itself or through a parameter with ``FO_LTA_OWNS_DESTRUCTION``, which takes nothing but an entity whose
destruction the caller has begun.  Nothing that it throws itself leaves it meanwhile; what its callees throw is judged only
where the function goes on after that.  The registry counts everybody whom it names, so whoever has ended an entity also takes
it out of there.
"""

from __future__ import annotations

from dataclasses import dataclass, replace
from typing import Iterable, Iterator

from native_source_audit.common import Finding
from native_source_audit.entity_lifetime_flow import END_OF_LIFE, RESULT, THIS, Launch, Program, State, Use, join, library_name, unwrap, walk
from native_source_audit.entity_lifetime_holders import ADDS, END_OF_WORLD, HOLDER_CLASS, LINKS, NEIGHBOURS, SETS, is_null, may_be_of, name_of_field, without_brackets
from native_source_audit.entity_lifetime_locks import ENGINE, KEEP_MEMBERS, SAME, TAKE_HOLDER, LockFlow, LockState


ENDING_ENTITY = "EntityDuringDestruction"
ENTRY = "the caller"
BEGUN = "its own destruction"
FORMER = "former "  # Before the name of a variable that has got another value, for the entity that it had before
STARTS_DESTRUCTION = {"MarkAsDestroying", "MarkAsUnloading"}
OWN_STEPS = {*STARTS_DESTRUCTION, END_OF_LIFE}
REGISTRY, LEAVES_REGISTRY = "EntityManager", "Unregister"  # The class that finds entities by their ids, and how its methods begin that forget one
GET_ID = "GetId"  # Nobody registers an entity without an id
LIVING = ("entity", "list")  # Kinds of values whose classes have an end
NOT_ENDING = ("new", "free", "none")  # Covers of an entity that nobody else knows yet, that lives for ever or that is none


@dataclass(frozen=True)
class EndingState(LockState):
    """What one path knows about destructions; ``owned`` are the entities that this function, or its caller, surely destroys."""

    sound: frozenset[str] = frozenset()  # Entities whose destruction has not begun
    unfinished: frozenset[tuple[str, int]] = frozenset()  # What the function has begun to destroy and not ended on some path, with the line
    asked: frozenset[str] = frozenset()  # What an entity holds, by the getter, when a loop has just found all of it sound
    still: frozenset[str] = frozenset()  # What the function destroys, as long as nobody has had a chance to give it another holder since that began
    followed: frozenset[str] = frozenset()  # The same for what the function has followed to its holder of the moment, from where it only leaves
    listed: frozenset[tuple[str, int]] = frozenset()  # What has ended on some path while the registry still names it, with the line, or without one for the arguments of the function

    def is_checked(self, root: str) -> bool:
        return root in self.sound or root.removesuffix("[]") in self.absent

    def checked(self, root: str | None) -> State:
        state = super().checked(root)
        return state if root is None or self.alive_with(root) <= self.sound else replace(state, sound=state.sound | self.alive_with(root))

    def living(self, root: str | None) -> State:
        """An entity that has not ended may still be in the middle of its destruction."""

        return self

    def forgotten(self, root: str) -> State:
        """A name gets another value, and what the function has begun to destroy under it goes on without a name."""

        state = super().forgotten(root)
        known = *state.sound, *state.owned, *state.asked, *state.still, *state.followed, *dict(state.unfinished), *dict(state.listed)
        gone = {name for name in known if name == root or name.startswith((f"{root}.", f"{root}[]"))}
        return replace(state.parted(gone), sound=state.sound - gone, asked=state.asked - gone, still=state.still - gone, followed=state.followed - gone) if gone else state

    def parted(self, names: set[str]) -> State:
        """What the function has begun to destroy is no longer behind these names."""

        if names.isdisjoint((*self.owned, *dict(self.unfinished), *dict(self.listed))):
            return self

        unfinished, listed = (frozenset((FORMER + name if name in names else name, line) for name, line in found) for found in (self.unfinished, self.listed))
        return replace(self, owned=self.owned - names, unfinished=unfinished, listed=listed)

    def is_begun(self, root: str | None) -> bool:
        """Whether this function, or its caller, is surely destroying the entity."""

        return root is not None and not self.owned.isdisjoint(self.akin(root))

    def may_be_begun(self, root: str | None) -> bool:
        return root is not None and not self.akin(root).isdisjoint(dict(self.unfinished))

    def with_unchecked(self, root: str, launch: Launch) -> State:
        state = super().with_unchecked(root, launch)
        return replace(state, sound=state.sound - {root})

    def with_owned(self, root: str) -> State:
        return replace(self, owned=self.owned | self.akin(root))

    def weakened(self, cause: str, line: int) -> LockState:
        return replace(super().weakened(cause, line), still=frozenset())

    def suspected(self, roots: Iterable[str], launch: Launch) -> State:
        roots = set(roots)
        state = super().suspected(roots, launch)
        return replace(state, sound=state.sound - roots, asked=frozenset())

    def with_absent(self, root: str) -> State:
        """Where there is no entity there is nothing to end, but what this name may stand for is another matter."""

        names = self.names_of(root)
        unfinished, listed = (frozenset(item for item in found if item[0] not in names) for found in (self.unfinished, self.listed))
        return replace(super().with_absent(root), unfinished=unfinished, listed=listed)

    def finished(self, root: str | None) -> State:
        """The destruction of an entity is over, whatever the entity is called."""

        names = self.akin(root) if root is not None and self.unfinished else ()
        return replace(self, unfinished=frozenset(item for item in self.unfinished if item[0] not in names)) if names else self

    def unlisted(self, root: str | None) -> State:
        """The registry has forgotten an entity, whatever that is called."""

        names = self.akin(root) if root is not None and self.listed else ()
        return replace(self, listed=frozenset(item for item in self.listed if item[0] not in names)) if names else self

    def merged(self, other: State) -> State:
        sound = self._or_null(self.sound) & other._or_null(other.sound)
        owned = self._or_null(self.owned) & other._or_null(other.owned) & (self.owned | other.owned)
        return replace(
            super().merged(other), sound=sound, owned=owned, unfinished=self.unfinished | other.unfinished, asked=self.asked & other.asked,
            still=(self.still | self.followed) & (other.still | other.followed), followed=self.followed & other.followed, listed=self.listed | other.listed,
        )

    def _or_null(self, names: frozenset[str]) -> frozenset[str]:
        return names | self.absent | {item + "[]" for item in self.absent}


class DestructionProof:
    """What every function needs of its arguments and what it says about its result, over the whole program."""

    def __init__(self, program: Program) -> None:
        self.program = program
        self.locks = program.locks
        self.needs: dict[str, dict[tuple, str]] = {}  # Slots that must be sound, with the place that asks for it
        self.results: dict[str, frozenset[tuple] | None] = {}  # Arguments that a sound result depends on; nothing for one that may be ending
        self.summaries: dict[str, tuple] = {}
        self.ends: dict[str, list[tuple[tuple[str, ...], bool]]] = {}  # The classes of what functions end by themselves, and whether each such entity has been followed to its last holder
        self.unlists: dict[str, frozenset[int | str]] = {}  # Arguments that functions take out of the registry on every way
        self.stopped: set[str] = set()  # Functions that never return
        self._marks: dict[str, tuple[set, set]] = {}
        self.has_registry = any(place["name"].startswith(f"{REGISTRY}::{LEAVES_REGISTRY}") for places in program.declarations.values() for place in places.values())
        program.settle(self.locks.needs, self._learn, "What functions say about entities being destroyed")
        program.settle(self.locks.needs, self._ask, "What functions need of entities being destroyed")

    def marks(self, usr: str) -> tuple[set[int | str], set[int]]:
        """The entities that a function gives something new, its own one or arguments, and the arguments that it takes in the middle of their destruction.

        A mark counts for all that override the method, for a call through a method that they override, and for the instances of a template.
        """

        if usr not in self._marks:
            program = self.program
            behind = {usr, program.callees.get(usr, {}).get("template"), *program.ancestors(program.resolve(usr)), *self.locks.bodies(usr)}
            given = {slot for item in behind for entry in program.declarations.get(item, {}).values() for slot in entry["before_destruction"]}
            self._marks[usr] = given, {index for item in behind for index in (*program.parameter_marks(item, "owns"), *program.functions.get(item, {}).get("owns", ()))}

        return self._marks[usr]

    ANSWERS = ("results", "summaries", "ends", "unlists", "stopped")  # What the callers of a function go by

    def save(self) -> dict[str, dict | set]:
        return {name: getattr(self, name).copy() for name in self.ANSWERS}

    def restore(self, saved: dict[str, dict | set]) -> None:
        for name, answers in saved.items():
            setattr(self, name, answers)

    def misled_after(self, usr: str) -> set[str]:
        """Whoever has another answer from a function whose body has changed, or from one behind it."""

        return self.program.relearn(self.locks.needs, self._learn, "What functions say about entities being destroyed", usr)

    def need(self, usr: str) -> dict[tuple, str]:
        result: dict[tuple, str] = {}

        for body in self.locks.bodies(usr):
            result.update(self.needs.get(body, {}))

        return result

    def result(self, usr: str) -> frozenset[tuple] | None:
        """Slots whose soundness makes the result sound, or nothing when it may be ending anyway."""

        found = [self.results.get(body) for body in self.locks.bodies(usr)]
        return frozenset().union(*found) if found and None not in found else None

    def may_move(self, lineage: tuple[str, ...]) -> bool:
        """Whether an entity of this class may get another holder until its end, because everybody who destroys one asks at last who holds it by then."""

        found = [is_followed for ends in self.ends.values() for other, is_followed in ends if may_be_of(lineage, [other])]
        return bool(found) and all(found)

    def left_behind(self, lineage: tuple[str, ...]) -> str:
        """Functions that destroy an entity of this class without following it to its last holder, although others do, for a message."""

        found = [(is_followed, self.program.functions[usr]["name"]) for usr, ends in self.ends.items() for other, is_followed in ends if may_be_of(lineage, [other])]
        names = sorted({name for is_followed, name in found if not is_followed}) if any(is_followed for is_followed, _name in found) else []
        return f"{' and '.join(names)} {'do' if len(names) > 1 else 'does'} not follow it to another holder" if names else ""

    def unlisted_by(self, node: tuple) -> list:
        """The arguments that a call takes out of the registry."""

        if node[3] == REGISTRY and node[2].startswith(LEAVES_REGISTRY):
            return node[5]

        found = [self.unlists.get(body, frozenset()) for body in self.locks.bodies(node[1])] if node[1] else []
        slots = frozenset.intersection(*found) if found else ()
        return [node[4] if slot == THIS else node[5][slot] for slot in sorted(slots, key=str) if slot == THIS or slot < len(node[5])]

    def only_throws(self, usr: str) -> bool:
        """Whether a call never returns, although it does not end the program."""

        bodies = self.locks.bodies(usr) if usr else []
        return bool(bodies) and self.stopped.issuperset(bodies) and self.program.callees.get(usr, {}).get("throws", True)

    def is_open(self, usr: str) -> bool:
        """Whether callers that the analysis does not see may pass anything."""

        return self.program.functions[usr]["export"] or usr in self.program.taken or self.locks.is_foreign(usr)

    def flows(self, usr: str) -> list[DestructionFlow]:
        """The passes over a function and its stored callbacks whose uses have no excuse in a caller."""

        function = self.program.functions[usr]
        unit = self.program.units[function["unit"]]
        flow = DestructionFlow(self, function, trusting=not self.is_open(usr)).run()
        result, visited = [flow], flow.visited_lambdas

        for key in unit.later(function, visited):
            kept = DestructionFlow(self, function, trusting=False).run_deferred(key)
            result.append(kept)
            visited |= kept.visited_lambdas | {key}

        return result

    def doubts(self, function: dict) -> set[tuple]:
        """What one body leaves unproved or asks of its callers."""

        flows = [DestructionFlow(self, function, trusting=trusting).run() for trusting in (False, True)] if function["usr"] in self.locks.needs else []
        return {item for flow in flows for item in (*((use.root, use.what, use.launch.name) for use in flow.uses), *flow.faults, *flow.unended())}

    def _learn(self, usr: str) -> bool:
        function = self.program.functions[usr]
        stale = DestructionFlow(self, function, trusting=False).run()
        fresh = DestructionFlow(self, function, trusting=True).run() if self.program.slots(function) else stale
        summary = self.program.summary(function, fresh, stale)
        before = self.results.get(usr), self.summaries.get(usr), self.unlists.get(usr), usr in self.stopped
        self.results[usr], self.summaries[usr], self.unlists[usr] = stale.soundness(), summary, stale.unlisted()
        self.stopped = self.stopped - {usr} if stale.returns() else self.stopped | {usr}
        self.ends[usr] = [(stale.lineage_of(stale.root(node[4]) or ""), stale.followed.get(id(node), False)) for node in self._own_ends(function)]
        return before != (self.results[usr], summary, self.unlists[usr], usr in self.stopped)

    def _own_ends(self, function: dict) -> list[tuple]:
        """The calls in a function and its lambdas that end an entity."""

        if "_own_ends" not in function:
            function["_own_ends"] = [node for node in walk(self.program.trees_of(function)) if node[0] == "call" and node[2] == END_OF_LIFE] if self.program.reaches_end(function["usr"]) else []

        return function["_own_ends"]

    def _ask(self, usr: str) -> bool:
        flow = DestructionFlow(self, self.program.functions[usr], trusting=False).run()
        needs: dict[tuple, str] = {}

        for use in flow.uses:
            if use.launch.name == ENTRY:
                needs.setdefault(use.launch.usr, use.origin or f"{use.what} in {self.program.functions[usr]['name']} at {self.program.functions[usr]['path'].rsplit('/', 1)[-1]}:{use.line}")

        before = self.needs.get(usr, {})
        self.needs[usr] = needs
        return before.keys() != needs.keys()


class DestructionFlow(LockFlow):
    """One pass over one body; ``uses`` lists the entities that may be in the middle of their destruction."""

    state_type = EndingState

    def __init__(self, proof: DestructionProof, function: dict, *, trusting: bool) -> None:
        super().__init__(proof.locks, function)
        self.ending = proof
        self.summaries = proof.summaries
        self.faults: set[tuple[int, str]] = set()  # What else is wrong with a destruction, with the line
        self.followed: dict[int, bool] = {}  # Whether each entity that ends here has been followed to its last holder, by the call that ends it
        self._values: dict[str, object] = {}  # What variables were made from
        self._pass: list[State | None] = []  # How the last pass of the last loop has ended: without a jump, and with each break
        self._last: State | None = None  # After the last statement
        self._lists: dict[str, str] = {}  # What a list without a name is called in a message, by the name of its elements
        self._doubts: list[Launch | None] = []  # About each result
        slots = dict((root, slot) for slot, root in self.program.slots(function) if not isinstance(slot, tuple))
        roots = {root: (slot, "") for root, slot in slots.items()}
        roots.update({root: slot for slot, root in function.get("_fields", ())})

        for index, (name, kind) in enumerate(function["params"]):
            if kind == "list":
                roots.update({name: (index, ""), name + "[]": (index, "")})

        finishes = proof.marks(function["usr"])[1]
        accepted = {name for index, (name, _kind) in enumerate(function["params"]) if index in function["accepts"]}
        owned = {name for index, (name, _kind) in enumerate(function["params"]) if index in finishes}
        sound = {root for root in roots if trusting and root not in accepted | owned}
        self._arguments = {name + "[]" if kind == "list" else name: index for index, (name, kind) in enumerate(function["params"]) if kind in LIVING}
        self._arguments |= {THIS: THIS} if function["entity_this"] else {}

        if function["owns_this"]:
            sound.add(THIS)

        unchecked = {root: Launch(0, "FO_LTA_ACCEPTS_DESTROYED" if root in accepted else ENTRY, slot) for root, slot in roots.items() if root not in sound}
        unchecked.update(dict.fromkeys(owned, Launch(0, BEGUN, "", is_end=True)))
        unfinished, listed = (frozenset((name, 0) for name in names) for names in (owned, self._arguments if proof.has_registry else ()))
        self._entry = replace(self._entry, sound=frozenset(sound), owned=frozenset(owned), unfinished=unfinished, listed=listed, unchecked=unchecked)

    def run_deferred(self, key: str, *, world: bool = False) -> DestructionFlow:
        super().run_deferred(key, world=world)
        self._ends.extend([self._last] if self._last is not None else [])
        return self

    def statement(self, node, state: State | None) -> State | None:
        self._last = super().statement(node, state)
        return self._last

    def unended(self) -> Iterator[tuple[int, str]]:
        """Destructions that do not end on every normal way out."""

        left = {(root.removeprefix(FORMER), line) for state in self._ends for root, line in state.unfinished}

        # An entity may have got other names since the line that has begun its destruction
        for root, line in {line or root: (root, line) for root, line in sorted(left)}.values():
            name = self._called(root)

            if line:
                yield line, f"begins the destruction of {name}, but may return without ending it; end it on every way out with MarkAsDestroyed"
            elif root in self.ended:
                yield self.function["line"], f"ends {name} only on some ways out, so no caller can tell; end it on all of them, or on none"

        for root, line in sorted({(root.removeprefix(FORMER), line) for state in self._ends for root, line in state.listed if line}):
            yield line, f"ends {self._called(root)}, but may return while the registry still names it; after that take it out there with {LEAVES_REGISTRY}... on every way out"

    def unlisted(self) -> frozenset[int | str]:
        """The arguments that the registry does not name any more when the function returns."""

        left = {root.removeprefix(FORMER) for state in self._ends for root, line in state.listed if not line}
        return frozenset(slot for root, slot in self._arguments.items() if root not in left) if self.ending.has_registry else frozenset()

    def returns(self) -> bool:
        return self.on_true is not None or self.on_false is not None

    def _called(self, root: str) -> str:
        """What a message calls an entity."""

        root = root.removeprefix(FORMER)
        return f"an element of {self._lists.get(root, root.split('@')[0])}" if root.endswith("[]") else root.split("@")[0]

    def fault(self, line: int, message: str) -> None:
        self.faults.add((line, message))

    def soundness(self) -> frozenset[tuple] | None:
        """Arguments that the soundness of the returned entity depends on."""

        doubts = [item for item in self._doubts if item is not None]

        if not self._doubts or any(item.name != ENTRY for item in doubts):
            return None

        return frozenset(item.usr for item in doubts)

    # What is known about a value

    def doubt(self, value, state: State | None) -> Launch | None:
        """Why the entity that an expression gives may be in the middle of its destruction."""

        if state is None:
            return None

        given, value = value, unwrap(value, SAME)

        if isinstance(value, list):
            return next((item for item in (self.doubt(child, state) for child in value) if item is not None), None)
        if not isinstance(value, tuple) or not value or self.kind_of(value) == ENGINE:
            return None

        root = self.root(given) or self.root(value)
        known = (state.unchecked.get(f"{root}[]") or state.unchecked.get(root)) if root is not None else None

        # Not even one that nobody else knows gets anything once its destruction has begun
        if known is not None and known.is_end:
            return known
        if (root is not None and state.is_checked(root)) or self._is_new(value, state):
            return None
        if value[0] == "cond":
            return self.doubt(value[2], state) or self.doubt(value[3], state)
        if value[0] == "other":
            return self.doubt(value[1], state)
        if value[0] == "member" and value[7] == "plain":
            return None
        if root is not None:
            return known or Launch(0, "a lookup", "")
        if value[0] == "call":
            return self._doubt_result(value, state)

        return Launch(0, f"{self.name_of(value)}, which nothing has asked", "")

    def _is_new(self, value, state: State) -> bool:
        return all(item.kind in NOT_ENDING for item in self.covers_of(value, state))

    def _doubt_result(self, call: tuple, state: State) -> Launch | None:
        keys = self.closure_keys(call[4], call[1]) if call[2] == "operator()" else []

        if keys:
            return next(filter(None, (self._closure_found.get((key, id(call))) for key in keys)), None)
        if state.asked and self.contents_of(call)[1] in state.asked:
            return None

        sound = self.ending.result(call[1]) if call[1] else None

        if sound is None:
            return Launch(call[6], self.name_of(call), call[1])

        return next((item for item in (self._doubt_slot(slot, call, state) for slot in sorted(sound, key=str)) if item is not None), None)

    def _doubt_slot(self, slot: tuple, call: tuple, state: State) -> Launch | None:
        value = call[4] if slot[0] == THIS else call[5][slot[0]] if slot[0] < len(call[5]) else None

        if not slot[1]:
            return self.doubt(value, state)

        name = self.name_of_slot(slot if slot[1].startswith(".") else (slot[0], "." + slot[1]), call)
        return None if name is None or state.is_checked(name) else state.unchecked.get(name, Launch(0, "a lookup", ""))

    def settled(self, name: str, launch: Launch | None, state: State) -> State:
        kind = self._kind_of_variable(name)

        for item in (name, name + "[]") if kind == "list" else (name,) if kind == "entity" else ():
            state = state.checked(item) if launch is None else state.with_unchecked(item, launch)

        return state

    # Demands

    def use(self, state: State | None, root: str | None, line: int, what: str) -> None:
        """What needs an entity that is not destroyed yet is another question."""

    def ask(self, value, state: State, line: int, what: str) -> None:
        launch = self.doubt(value, state)

        if launch is not None:
            self.blame(self.name_of(value), launch, line, what)

    def blame(self, entity: str, launch: Launch, line: int, what: str, origin: str = "") -> None:
        item = Use(entity, launch, line, what, origin)

        if item not in self.uses:
            self.uses.append(item)

    def check_arguments(self, node: tuple, state: State) -> None:
        _kind, usr, name, parent, target, arguments, line, _returns = node
        label = f"{parent}::{name}" if parent else name
        values = {THIS: target, **dict(enumerate(arguments))}
        given, finishes = self.ending.marks(usr) if usr else (set(), set())
        unmarked: set[int | str] = set()  # What somebody else ends although this function has begun that

        for slot in given:
            self.ask(values.get(slot), state, line, label)

        self.check_gifts(node, state)

        for index in finishes:
            if not state.is_begun(self.single(values.get(index))):
                what = self.name_of(values.get(index))
                self.fault(line, f"gives {what} to {label}, which goes on with a destruction that this function has not begun; call MarkAsDestroying before")

        for slot, value in [(THIS, target)] if name in STARTS_DESTRUCTION else self.ended_by(node):
            root, what = self.single(value), self.name_of(value)

            if name == END_OF_LIFE:
                # Whoever has asked just now, and begins nothing, leaves no time for another holder either
                is_followed = root is not None and (not state.is_begun(root) or not state.akin(root).isdisjoint(state.still | state.followed))
                self.followed[id(node)] = self.followed.get(id(node), True) and is_followed

            if self.kind_of(value) not in LIVING:
                self.fault(line, f"destroys {what} with {label}, although its class says with FO_LTA_NEVER_DESTROYED that it never ends")
            elif name == END_OF_LIFE and state.may_be_begun(root) and not state.is_begun(root):
                self.fault(line, f"ends {what}, although it has begun that only on some ways, so somebody else may be destroying it; begin it on all of them")
            elif name == END_OF_LIFE and not state.is_begun(root) and self.function["name"] != END_OF_WORLD:
                # Whoever has begun the destruction of an entity counts on ending it alone
                self.ask(value, state, line, label)
            elif name not in OWN_STEPS and slot not in finishes and state.may_be_begun(root):
                unmarked.add(slot)
                self.fault(line, f"lets {label} end {what}, whose destruction this function has begun; end it here, or mark the parameter with FO_LTA_OWNS_DESTRUCTION")

        for slot, origin in self.ending.need(usr).items() if usr else ():
            launch = self._doubt_slot(slot, node, state) if slot[0] not in unmarked else None

            if launch is not None:
                self.blame(self.name_of(values[slot[0]]) + (slot[1] if slot[1].startswith(".") else f".{slot[1]}" if slot[1] else ""), launch, line, label, origin)

    def check_gifts(self, node: tuple, state: State) -> None:
        """Whoever gets a holder, a neighbour or a link must not be ending, and neither must the one that it gets."""

        _kind, _usr, name, parent, target, arguments, line, _returns = node
        moving, others, what, field = [], [], f"{parent}::{name}", None

        if name == "SetParent" and parent == HOLDER_CLASS and arguments and not is_null(arguments[0]):
            moving, others = [target], arguments[:1]
        elif name in ADDS | SETS:
            place, *values = arguments if target is None else (target, *arguments)
            field = self.field_behind(place)
            given = [value for value in (values[:1] if name in SETS else values) if self.kind_of(value) in LIVING and not is_null(value)]

            if field is not None and given:
                sides, what = [field[2], *given], name_of_field(field)
                moving, others = (sides, []) if field[7] == NEIGHBOURS else ([], sides)

        # Neighbours part when one of them loses its holder, so they go with it
        for value in (*(value for value in moving if not self.ending.may_move(self.lineage_of(self.root(value) or ""))), *others):
            hint = self.ending.left_behind(self.lineage_of(self.root(value) or "")) if value in moving else ""
            self.ask(value, state, line or field[6], f"{what} ({hint})" if hint else what)

    def field_behind(self, place) -> tuple | None:
        """The list of neighbours, or the link, that a place is, or that it is an element or another name of."""

        seen: set[str] = set()

        while True:
            place = unwrap(without_brackets(place))

            if not isinstance(place, tuple) or not place:
                return None
            if place[0] == "member" and place[7] in (NEIGHBOURS, LINKS):
                return place

            if place[0] == "var" and place[1] in self.unit.borrowed - seen:
                seen.add(place[1])
                place = self._values.get(place[1])
            else:
                # The list that an entity comes from has nothing to do with what this entity has itself
                source = place[2] if place[0] == "member" else place[4] if place[0] == "call" else None
                place = source if self.kind_of(source) not in ("entity", ENGINE) else None

    def ended_by(self, node: tuple) -> list[tuple[int | str, object]]:
        """What a call ends, by itself or somewhere below it."""

        _kind, usr, name, _parent, target, arguments, _line, _returns = node
        slots = {THIS} if name == END_OF_LIFE else self.program.ends_of(usr)[0] if usr else ()
        return [(slot, target if slot == THIS else arguments[slot]) for slot in sorted(slots, key=str) if slot == THIS or slot < len(arguments)]

    # Expressions

    def thrown(self, line: int, state: State | None) -> None:
        for root, _line in sorted(state.unfinished) if state is not None else ():
            self.fault(line, f"throws while {self._called(root)} is being destroyed, which then never ends, and nobody else may end it; throw before that begins, or go on")

        for root, _line in sorted(item for item in state.listed if item[1]) if state is not None else ():
            self.fault(line, f"throws after it has ended {self._called(root)}, while the registry still names it; take it out there with {LEAVES_REGISTRY}... before")

    def call(self, node: tuple, state: State) -> tuple[State | None, State | None]:
        # Nothing but a broken registry stops this, and then nobody can count on it anyway
        for value in self.ending.unlisted_by(node) if state.listed else ():
            state = state.unlisted(self.single(value))

        return super().call(node, state)

    def condition(self, node, state: State | None) -> tuple[State | None, State | None]:
        yes, no = super().condition(node, state)
        asked = unwrap(node) if no is not None and no.listed else None
        return yes, no.unlisted(self.single(asked[4])) if isinstance(asked, tuple) and asked[:1] == ("call",) and asked[2] == GET_ID else no

    def known_call(self, node: tuple, state: State) -> tuple[State | None, State | None] | None:
        if node[2] == "IsDestroyed" and self.root(node[4]) is not None:
            state, root = self.visit(node[4], state), self.single(node[4])
            state = state.with_present(root) if state is not None else None
            return state.finished(root) if state is not None else None, state

        return super().known_call(node, state)

    def called(self, node: tuple, state: State) -> tuple[State | None, State | None]:
        begins, root = node[2] in STARTS_DESTRUCTION, self.single(node[4])
        is_first = begins and root is not None and not state.is_begun(root)

        if self.ending.only_throws(node[1]):
            self.thrown(node[6], self.fail(state, ()))
            return None, None

        # Whoever destroys an entity counts on being the only one
        if is_first:
            self.ask(node[4], state, node[6], f"{node[3]}::{node[2]}")

        # Any call but the getter that a loop has asked may add to what an entity holds
        if state.asked and not begins and self.contents_of(node)[1] not in state.asked:
            state = replace(state, asked=frozenset())

        yes, no = super().called(node, state)

        for _slot, value in self.ended_by(node):
            yes, no = (side.finished(self.single(value)) if side is not None else None for side in (yes, no))

        # The registry has never named an entity that nobody but this function knows
        is_named = node[2] == END_OF_LIFE and root is not None and self.kind_of(node[4]) in LIVING and not self._is_new(node[4], state)

        if is_named and self.ending.has_registry and self.function["name"] != END_OF_WORLD:
            yes, no = (replace(side, listed=side.listed | {(root, node[6])}) if side is not None else None for side in (yes, no))

        if begins:
            state = self.begin(node, join(yes, no))
            yes = no = replace(state, still=state.still | state.akin(root)) if is_first and state is not None else state

        return yes, no

    def take(self, node: tuple, state: State) -> State:
        state = super().take(node, state)
        root = self.single(node[5][0]) if node[2] == TAKE_HOLDER and node[5] else None
        return replace(state, followed=state.followed | state.akin(root)) if state.is_begun(root) else state

    def begin(self, node: tuple, state: State | None) -> State | None:
        """This function destroys an entity from here on, so nobody else ends it and nobody gives it anything."""

        _kind, _usr, name, _parent, target, _arguments, line, _returns = node
        root = self.single(target)

        if state is None or self.kind_of(target) not in LIVING:
            return state
        if root is None:
            self.fault(line, f"calls {name} for {self.name_of(target)}, so nothing tells later which entity that was; keep it in a variable")
            return state

        # An entity that somebody else knows is none of the new ones
        launch = Launch(line, BEGUN, "", is_end=self._is_new(target, state))
        other = launch._replace(name=f"the destruction of {self.name_of(target)}")
        asked = frozenset(item for item in state.asked if item.startswith(f"{root}."))
        state = state.suspected([item for item in self.current_roots() if self.may_name(item, root)], other)
        state = self.end(state, root, launch).with_owned(root)
        return replace(state, unfinished=state.unfinished | {(root, line)}, asked=asked)

    def identified(self, value, other, state: State) -> State:
        """Two names of one entity know the same about it."""

        root = self.single(value)
        return state.checked(root) if root is not None and self.root(other) is not None and self.doubt(other, state) is None else state

    def remember(self, name: str, known: State, yes: State | None, no: State | None) -> State:
        state = super().remember(name, known, yes, no)
        proofs = tuple(side.sound - known.sound if side is not None else frozenset() for side in (yes, no))
        return replace(state, facts={**state.facts, name: proofs}) if any(proofs) else state

    # Names

    def assign(self, target, value, state: State | None) -> State | None:
        state = super().assign(target, value, state)

        # A variable that is no reference only gets another value of its own
        if state is not None and isinstance(target, tuple) and (target[0] != "var" or target[1] in self.unit.references):
            self.check_gifts(("call", "", "operator=", "", target, [value], 0, ""), state)

        return state

    def _statement_decl(self, node: tuple, state: State) -> State | None:
        self._values[node[1]] = node[3]
        return super()._statement_decl(node, state)

    def bind(self, name: str, value, state: State) -> State:
        launch = self.doubt(value, state)
        return self.settled(name, launch, super().bind(name, value, state))

    def put(self, name: str, values: list, state: State, node: tuple | None = None) -> State:
        """Nobody has begun to destroy what a list takes in."""

        state = super().put(name, values, state, node)
        return replace(state, owned=state.owned - {name + "[]"}) if state is not None and name + "[]" in state.owned else state

    def rewritten(self, node: tuple, state: State | None) -> State | None:
        """What a call takes out of a list does not end with the rest of it."""

        state = super().rewritten(node, state)
        return state.parted({f"{self.root(place)}[]" for place in self.program.changed_by(self.unit, node)}) if state is not None and library_name(node) not in KEEP_MEMBERS else state

    # Loops

    def _loop_body(self, body, state: State | None) -> tuple[State | None, list]:
        end, breaks = super()._loop_body(body, state)
        self._pass = [end, *breaks]
        return end, breaks

    def _statement_range(self, node: tuple, state: State) -> State | None:
        """What every pass has asked, begun or ended for its element is so for the whole list; a break leaves the rest as it was."""

        state = super()._statement_range(node, state)
        sides, is_broken = [side for side in self._pass if side is not None], len(self._pass) > 1
        names = [name for name in node[1] if name in self._elements] if state is not None and sides else []

        for name in names:
            place = self.place_of(name, node[3], state)
            left = {
                key: frozenset((place, line) for side in sides for root, line in getattr(side, key) if root == name or (is_broken and root == place))
                | {item for item in getattr(state, key) if item[0] not in (name, place)} for key in ("unfinished", "listed")
            }
            state = replace(state, **left)

        contents = self.contents_of(next(iter(node[3][1]), None))[1] if names and not is_broken else ""

        # A script or a wait in one pass takes away the answers of those before
        if contents and sides[0].sound.issuperset(names) and not self.moves_locks(node[4]):
            state = replace(state, asked=state.asked | {contents})

        return state

    def place_of(self, name: str, source, state: State) -> str:
        place = super().place_of(name, source, state)
        self._lists[place] = self.name_of(next(iter(source[1]), None))
        return place

    def enter_range(self, origin: str, names: list, source, state: State) -> State:
        launch = self.doubt(source, state)
        state = super().enter_range(origin, names, source, state)
        return state.checked(origin) if launch is None else state.with_unchecked(origin, launch)

    def enter_element(self, name: str, element: str, source, state: State) -> State:
        self._values[name] = source
        launch = state.unchecked.get(self._elements.get(name)) or (None if state.is_checked(element) else state.unchecked.get(element, Launch(0, "a lookup", "")))
        launch = launch if launch is None or launch.loop != name else None
        place = self.place_of(name, source, state) if name in self._elements else ""
        begun, ended = ({(name, line) for root, line in known if root == place} for known in (state.unfinished, state.listed))

        # A pass that leaves the function answers for the elements of all passes before it
        unfinished, listed = (frozenset((place if root == name else root, line) for root, line in known) for known in (state.unfinished, state.listed))
        state = self.settled(name, launch, super().enter_element(name, element, source, replace(state, unfinished=unfinished, listed=listed)))
        return replace(state, unfinished=state.unfinished | begun, listed=state.listed | ended)

    # Parameters of lambdas

    def enter_parameter(self, name: str, kind: str, argument, state: State) -> State:
        launch = self.doubt(argument, state) if argument is not None else Launch(0, "whoever calls this callback", "")
        state = super().enter_parameter(name, kind, argument, state)

        if name in self._again:
            launch = launch or self._again[name] or Launch(0, "a recursive call", "")

        return state if name in self._aliases else self.settled(name, launch, state)

    def finished(self, value, state: State | None) -> None:
        super().finished(value, state)

        if state is not None and value is not None and self._inline_returns is None:
            self._doubts.append(state.unchecked.get(RESULT))


def destruction_findings(proof: DestructionProof) -> list[Finding]:
    program = proof.program
    findings = {}

    def tell(function: dict, line: int, message: str) -> None:
        findings[function["path"], line, message] = Finding(function["path"], line, "error", ENDING_ENTITY, f"{function['name']}{message}")

    for usr in proof.locks.needs:
        function = program.functions[usr]

        # A caller has to know the one body that runs, and the body all of its callers
        if proof.marks(usr)[1] and (proof.is_open(usr) or program.bases.get(usr) or program.derived.get(usr)):
            tell(function, function["line"], " has a parameter with FO_LTA_OWNS_DESTRUCTION, so it must not be a script method, an override, overridden or used as a value; take the mark away")

        for flow in proof.flows(usr):
            for line, message in (*flow.faults, *flow.unended()):
                tell(function, line, f" {message}")

            for use in flow.uses:
                # What a caller has to answer for is reported there
                if use.launch.name != ENTRY or proof.is_open(usr):
                    findings[function["path"], use.line, use.root] = Finding(function["path"], use.line, "error", ENDING_ENTITY, describe_ending(function, use))

    for usr in sorted(item for item in program.taken if proof.marks(item)[0]):
        name = next((item["name"] for item in (program.functions.get(usr), *program.declarations.get(usr, {}).values()) if item), "a method with FO_LTA_BEFORE_DESTRUCTION")

        for function, line in _users(program, usr):
            tell(function, line, f" uses {name} as a value, so nobody sees for which entity it is called; call it by name after IsDestroying()")

    return list(findings.values())


def _users(program: Program, usr: str) -> Iterator[tuple[dict, int]]:
    """Functions that use another one as a value, with the lines."""

    for function in program.functions.values():
        lines = [
            node[6] if node[0] in ("call", "member") else node[-1] for node in walk(program.trees_of(function))
            if (node[0] in ("call", "member") or type(node[-1]) is int) and ("function", usr) in walk(node)
        ]

        if lines:
            yield function, max(lines)


def describe_ending(function: dict, use: Use) -> str:
    launch = use.launch
    since = f"{launch.name} at line {launch.line}" if launch.line else launch.name
    cure = "do that before its destruction begins" if launch.name == BEGUN else "ask IsDestroying() first"
    origin = f"; the use is {use.origin}" if use.origin else ""
    return f"{function['name']}: {use.root.split('@')[0]} may be in the middle of its destruction ({since}) and is used by {use.what}; {cure}{origin}"
