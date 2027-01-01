"""Proof that nobody goes on along a way into the data of an entity after the data may have changed.

The lock proof asks for a lock where the code names a field.  A reference, a pointer, an iterator, a span or a loop keeps the
way that has been found there and goes it again later, with nothing that names the field.  Such a *view* is good only until
the next script, which may take the list apart that it leads into, and until the next wait for a lock or the release of one,
after which other threads may be changing the data at this very moment.  Whoever goes on after that has to read the field
again, or has to make a copy before.

What a view *leads into* is known by the fields on the way there: ``Class::field`` for data that the lock of an entity
protects, or a parameter of the function, for which its callers answer.  A view of something that the function itself owns
leads nowhere.  Entities, engines and objects of the whole session are no views: the other proofs follow them.

Types tell what a view may lead into: a reference to a string is no way into a list of numbers, and a copy is no way at all.
The data of an object that nobody else can change, such as a prototype or one that the function has made for itself, is
never out of date.  Whether that is so for the object of a parameter, only the callers know.

A ban on changes of the world makes scripts leave every entity where it is and every lock with its owner, which is all that
the other proofs ask for.  Scripts below it may still write properties and stop movement, so for a view they are like any others,
and what a callback runs that promises to run none counts as well (``entity_lifetime_stirring.py``).

A view that a function puts somewhere belongs to whoever owns the place: to the function, to its caller when a parameter
leads there, and otherwise to somebody who may use it at any time, which no copy made later can help.  So does one in an
object with a counted handle, which others may have as well; the handle itself leads nowhere, because it keeps its object.

A variable of the function may have more than one name.  A reference, a pointer or an iterator to it leads to the variable,
and whoever goes along that finds all views that the variable has by then.  A lambda that captures it by value has a copy, which
leads where the variable did when the lambda was written.

What a function gives to a callback from elsewhere, and what such a callback returns, only its callers can tell.  So it says for
its parameters where both lead, as it does for its result.

The compiler calls some functions where no tree shows it: the steps of an iterator, initial values, default arguments and
whatever copies a part of an object.  Nobody could tell what is out of date after one of them, so none may ask scripts below a ban.
A destructor may: the flow knows where a variable ends, and types tell what ends with a handle or a container.
"""

from __future__ import annotations

from dataclasses import dataclass, field, replace
from typing import Callable, Iterable, Iterator, Mapping, NamedTuple

from native_source_audit.common import Finding
from native_source_audit.entity_lifetime_ast import ALGORITHM, ANYTHING, BORROWING_HANDLES, FACTORIES, FUNCTION_OBJECTS, HANDLE_WRITES, KEEPING_HANDLES, LOOKERS, OWN_NAME, PASS_THROUGH, SYNCHRONIZED_TYPES, TWOFOLD, UNWATCHED
from native_source_audit.entity_lifetime_flow import (
    ASSIGNMENT, EVENT_CLASS, OBJECTS, ONCE, RESULT, THIS, Flow, Launch, Program, State, describe, library_name, operands_of, walk,
)
from native_source_audit.entity_lifetime_locks import FREE_GAME, Cover, LockFlow, LockState, is_followed_path, is_good, split
from native_source_audit.entity_lifetime_stirring import DESTRUCTOR, Stirring
from native_source_audit.entity_lifetime_unfollowed import _is_special


STALE_VIEW = "StaleEntityView"
NOWHERE: frozenset = frozenset()
EVERYTHING = frozenset({ANYTHING})  # The types of a place that nothing is known about
LASTING = "the static variable"  # Before the name of one, in place of the name of a field
KEPT = "a place that others may read at any time"
LATER = "a callback that runs later"
HIDDEN = "bytes that become an object of another type"
END_OF_SCOPE = "the end of the nested lock scope"
NEW_HOLDER = "the new holder of the entity"
OTHER_SIDE = "the other side of the assignment"
COUNTED_FACTORIES = FACTORIES - {"make_unique", "make_unique_arr"}  # They give an object to a handle that others may copy
READS_BEFORE = ONCE | {"call_once", "run_process_capturing_output"}  # Library functions that have read all their arguments when they run a callback
# How far a change goes from the thing that an expression names
ITSELF = 0  # That very thing gets another value
BEHIND = 1  # The one that it leads to does
INSIDE = 2  # A part of the thing, or of the one that it leads to
ALONG = 3  # The same, or whatever the ways in it lead to


@dataclass(frozen=True)
class Held:
    """Data of the object that a parameter names, or of one that this object belongs to."""

    field: str
    slot: tuple


@dataclass(frozen=True)
class Own:
    """A variable of the function at hand: whoever goes there finds what it has by then."""

    name: str


ELSEWHERE = Own("")  # Something that is none of these variables, so nobody would know who else goes along what is put there
SHOWN = Own("*")  # In a variable: somebody else has a way to it


class View(NamedTuple):
    # ``Class::field`` or ``Held`` for data of an entity, ``Own``, or a tuple with the number of a parameter or ``this``, and ``RESULT`` for what a callback there returns
    leads: frozenset
    stale: Mapping = {}  # What may have changed the data since, for every lead found before that
    depth: int = 0  # Number of lock scopes around the place where it was found


@dataclass(frozen=True)
class ViewState(LockState):
    views: Mapping[str, View] = field(default_factory=dict)

    def with_view(self, name: str, view: View) -> ViewState:
        return replace(self, views={**self.views, name: view}) if view.leads or name in self.views else self

    def with_more(self, name: str, leads: frozenset, depth: int) -> ViewState:
        """A variable leads somewhere else as well."""

        known = self.views.get(name, View(NOWHERE, depth=depth))
        return self.with_view(name, known._replace(leads=known.leads | leads, depth=max(known.depth, depth)))

    def without_view(self, name: str) -> ViewState:
        return replace(self, views={key: value for key, value in self.views.items() if key != name}) if name in self.views else self

    def aged(self, launch: Launch, depth: int = 0, is_hit: Callable[[object], bool] | None = None) -> ViewState:
        """The data behind every view found below this many lock scopes may have changed, or only what some leads name."""

        if all(len(view.stale) == len(view.leads) or view.depth < depth for view in self.views.values()):
            return self

        return replace(self, views={
            name: view._replace(stale={**{lead: launch for lead in view.leads if is_hit is None or is_hit(lead)}, **view.stale}) if view.depth >= depth else view
            for name, view in self.views.items()
        })

    def deepened(self, depth: int, is_hit: Callable[[object], bool]) -> ViewState:
        """What these leads name is protected only as long as this many lock scopes are there."""

        return replace(self, views={name: view._replace(depth=max(view.depth, depth)) if any(map(is_hit, view.leads)) else view for name, view in self.views.items()})

    def after_launch(self, roots: Iterable[str], launch: Launch) -> State:
        return super().after_launch(roots, launch).aged(launch)

    def merged(self, other: State) -> State:
        views = dict(other.views)

        for name, view in self.views.items():
            known = views.get(name, view)
            views[name] = View(view.leads | known.leads, {**known.stale, **view.stale}, max(view.depth, known.depth))

        return replace(super().merged(other), views=views)


def cause_of(call: tuple) -> Launch:
    return Launch(call[6], describe(call[4]) if call[2] == "operator()" else call[2], call[1])


def field_of(lead: str | Held) -> str:
    return lead.field if isinstance(lead, Held) else lead


class Stale(NamedTuple):
    line: int
    name: str  # The view, or the place that gets it, as the source calls it
    lead: str
    launch: Launch
    callee: str = ""  # The function that goes on along the view, when it is not the one at hand


class ViewProof:
    """Which views functions give away with their results and parameters, and which parameters they use when the data may have changed."""

    def __init__(self, program: Program) -> None:
        self.program = program
        self.locks = program.locks
        self.gives: dict[str, dict[object, frozenset]] = {}
        self.late: dict[str, dict[tuple, Launch]] = {}
        self.passes: dict[str, frozenset] = {}  # What functions give to their callbacks
        self.members: set[str] = set()
        self.insides: dict[str, frozenset[str]] = {}  # Types of all that is inside the fields of one name

        for (name, _key), types in program.insides.items():
            self.insides[name] = self.insides.get(name, NOWHERE) | types

        lineages = [function["lineage"] for function in program.functions.values()] + [lineage for unit in program.units.values() for lineage in unit.lineages.values()]
        self.families = {lineage[0]: lineage for lineage in lineages if lineage}

        self._called = {usr: {node[1] for node in walk(program.trees_of(program.functions[usr])) if node[0] == "call" and node[1]} for usr in self.locks.needs}
        self.stirring = Stirring(program)
        program.settle(self.locks.needs, self._learn, "Which views functions give away or use too late")

    def _matters(self, usr: str) -> bool:
        """Whether a function may give a view away, or changes what a view leads into, by itself or with what it calls."""

        function = self.program.functions[usr]
        unit, trees = self.program.units[function["unit"]], self.program.trees_of(function)

        if function["view"] or any(self.gives.get(body) or self.late.get(body) or self.passes.get(body) for callee in self._called[usr] for body in self.bodies(callee)):
            return True

        return any(self._keeps(unit, node) or self.asks_stranger(unit, node) for node in walk(trees)) or any(self.moves(unit, call) for tree in trees for call in self.program.immediate_calls(unit, tree, banned_too=True))

    @staticmethod
    def _keeps(unit, node: tuple) -> bool:
        """Whether somebody else may get a view here: through a variable, a field that is a view, a callback, or an object that others may read as soon as it is there."""

        if node[0] == "var":
            return node[1] in unit.outlets or f"{node[1]}[]" in unit.targets or node[1] in unit.lasting
        if node[0] == "call":
            return len(node[5]) > 0 and (node[2] in COUNTED_FACTORIES or node[3] in SYNCHRONIZED_TYPES or (node[3] in KEEPING_HANDLES and len(node[5]) > 1))

        return node[1] in unit.view_fields if node[0] == "member" else node[0] == "lambda" and (node[1] in unit.kept or unit.lambdas.get(node[1], {}).get("deferred", False))

    def asks_stranger(self, unit, node: tuple) -> bool:
        """Whether this calls a function object, or a pointer, that the function has from somewhere else."""

        if node[0] != "call" or node[2] != "operator()" or node[1] in self.program.functions or self.program.called_closures(unit, node):
            return False

        return node[3] in FUNCTION_OBJECTS or not self.program.is_of_library(node)

    def moves(self, unit, call: tuple) -> bool:
        return self.stirring.runs(unit, call) or self.unlocks(call)

    def unlocks(self, call: tuple) -> bool:
        """Whether a call waits, or takes the protection away from data in another way than by scripts."""

        return call[2] in FREE_GAME or self.locks.disturbance(call) != ""

    def is_part_of(self, lead, lineage: tuple[str, ...]) -> bool:
        """Whether a view may lead into an entity of this class: only another class of entities tells that it does not."""

        own = self.families.get(field_of(lead).rpartition("::")[0]) if isinstance(lead, (str, Held)) else None
        return own is None or not lineage or own[0] in lineage or lineage[0] in own

    def bodies(self, usr: str) -> list[str]:
        return self.locks.bodies(usr) if usr else []

    def given(self, usr: str) -> dict[object, frozenset]:
        """What a call leaves in its result and in the objects behind its arguments."""

        found: dict[object, frozenset] = {}

        for body in self.bodies(usr):
            for slot, leads in self.gives.get(body, {}).items():
                found[slot] = found.get(slot, NOWHERE) | leads

        return found

    def passed(self, usr: str) -> frozenset:
        """What a call gives to its callbacks."""

        return NOWHERE.union(*(self.passes.get(body, NOWHERE) for body in self.bodies(usr)))

    def late_slots(self, usr: str) -> dict[tuple, Launch]:
        found: dict[tuple, Launch] = {}

        for body in self.bodies(usr):
            found.update(self.late.get(body, {}))

        return found

    def _learn(self, usr: str) -> bool:
        if usr not in self.members and not self._matters(usr):
            return False

        self.members.add(usr)
        flows = self.flows(self.program.functions[usr])
        known, late, passes = self.gives.get(usr, {}), self.late.get(usr, {}), self.passes.get(usr, NOWHERE)
        given = {**known, **{slot: leads | known.get(slot, NOWHERE) for slot, leads in flows[0].given().items()}}
        self.gives[usr] = given
        self.late[usr] = {**{slot: launch for flow in reversed(flows) for slot, launch in flow.late.items()}, **late}
        self.passes[usr] = passes.union(*(flow.callback_leads for flow in flows))
        return given != known or self.late[usr].keys() != late.keys() or self.passes[usr] != passes

    def flows(self, function: dict) -> list[ViewFlow]:
        unit = self.program.units[function["unit"]]
        flow = ViewFlow(self, function).run()
        result, visited = [flow], flow.visited_lambdas

        for key in unit.later(function, visited):
            kept = ViewFlow(self, function).run_deferred(key)
            result.append(kept)
            visited |= kept.visited_lambdas | {key}

        return result


class ViewFlow(LockFlow):
    """One pass over one body; ``blamed`` lists the views of data that it uses too late or gives away for good."""

    state_type = ViewState

    def __init__(self, proof: ViewProof, function: dict) -> None:
        super().__init__(proof.locks, function)
        self.ways = proof
        self.blamed: list[Stale] = []
        self.late: dict[tuple, Launch] = {}
        self.callback_leads: frozenset = NOWHERE  # What callbacks from elsewhere get, as far as it is there without this function
        self._line = function["line"]
        self._new: set[str] = set()  # Variables whose declaration is at hand
        self._along: str | None = None  # The variable that leads to what an assignment at hand changes
        self._result_types: frozenset[str] = function["view"]
        self._strangers: frozenset[str] = frozenset()  # Variables of the function that has created the callback at hand
        self._given_leads: frozenset = NOWHERE  # What an algorithm gives to its callback
        self._returned: list[frozenset] = []  # What the lambdas that are being read return
        self._closure_leads: dict[tuple[str, int], frozenset] = {}  # The same by the lambda and the call that has run it
        self._answered: dict[str, tuple] = {name: (index,) for index, (name, _kind) in enumerate(function["params"]) if name in self.unit.views}

        if function["parent"] and not any(function[f"{kind}_this"] for kind in OBJECTS):
            self._answered[THIS] = (THIS,)

        self._places = {slot: name for name, slot in self._answered.items()}
        self._entry = replace(self._entry, views={name: View(frozenset({slot})) for name, slot in self._answered.items()})

    def run_deferred(self, key: str, *, world: bool = False) -> Flow:
        self._strangers, self._answered, self._places, self._result_types = self.unit.captured(key), {}, {}, EVERYTHING
        return super().run_deferred(key, world=world)

    def given(self) -> dict[object, frozenset]:
        """What the result leads into when the function is over, and what has been put into the objects behind its parameters."""

        result: dict[object, frozenset] = {}
        places = {name: slot for name, slot in self._answered.items() if name == THIS or name in self.unit.outlets}

        for state in self._ends:
            for name, slot in {**places, **({RESULT: RESULT} if self.function["view"] else {})}.items():
                view = state.views.get(name, View(NOWHERE))
                # The variables are gone, but an object from elsewhere is still there
                leads = frozenset(item for item in view.leads if item != slot and (not isinstance(item, Own) or (item == ELSEWHERE and (name != RESULT or self.function["outlet"]))))

                # The caller goes on along what it finds there; a result is judged where it is returned
                for lead in leads & view.stale.keys() if name != RESULT else ():
                    self._line = view.stale[lead].line or self._line
                    self.blame([lead], view.stale[lead], name.split("@")[0])
                if leads:
                    result[slot] = result.get(slot, NOWHERE) | leads

        return result

    # Where an expression leads

    def fitting(self, leads: frozenset, types: frozenset[str]) -> frozenset:
        """The leads that a value can have which leads only to these types."""

        return leads if ANYTHING in types else frozenset(lead for lead in leads if self._may_have(lead, types)) if types else NOWHERE

    def _may_have(self, lead, types: frozenset[str]) -> bool:
        """Whether something of these types can be inside whatever a lead stands for."""

        if isinstance(lead, tuple):
            inside = EVERYTHING if RESULT in lead else self.function["reach_this"] if lead[0] == THIS else self.function["reach"].get(lead[0], EVERYTHING)
        elif isinstance(lead, Own):
            inside = self.unit.contents.get(lead.name, EVERYTHING)
        else:
            inside = self.ways.insides.get(field_of(lead), EVERYTHING)

        return ANYTHING in inside or not types.isdisjoint(inside)

    def _data_of(self, name: str, value, covers: frozenset[Cover]) -> frozenset:
        """A way into a field of an object with these covers: into none when nobody else can change the object."""

        # An object that the lock proof knows for no entity at all, such as a prototype or shared content, is there for good as it is
        if not covers:
            is_copy = isinstance(value, tuple) and value[:1] == ("var",) and value[1] in self.unit.snapshots
            return frozenset({name}) if is_copy or self.kind_of(value) in OBJECTS else NOWHERE
        if any(item.kind not in ("free", "entry", "through") for item in covers):
            return frozenset({name})

        return frozenset(Held(name, item.name) for item in covers if item.kind != "free")

    def leads(self, node, state: ViewState) -> frozenset:
        """What somebody leads into who keeps the way to the value of an expression."""

        if isinstance(node, list):
            return NOWHERE.union(*(self.leads(item, state) for item in node))
        if not isinstance(node, tuple) or not node:
            return NOWHERE
        if node[0] == "var":
            return self._leads_of_variable(node[1], state)
        if node[0] == "member":
            return self._leads_of_member(node, state)
        if node[0] == "call":
            return self._leads_of_call(node, state)
        if node[0] in ("cond", "and", "or", "assign"):
            sides = [self.leads(item, state) for item in node[-2:]]
            return sides[0] | sides[1] | (NOWHERE if all(sides) else {ELSEWHERE})
        if node[0] == "record":
            return self.leads([value for _name, value in node[1]], state)

        return self.leads(node[1], state) if node[0] == "other" else NOWHERE

    def _views_along(self, name: str, state: ViewState) -> Iterator[View]:
        """The view of a variable, and those of all variables that it leads to."""

        pending, seen = [name], set()

        while pending:
            item = pending.pop()
            view = state.views.get(item)

            if item in seen or view is None:
                continue

            seen.add(item)
            pending.extend(lead.name if isinstance(lead, Own) else self._places.get(lead, "") for lead in view.leads if not isinstance(lead, (str, Held)))
            yield view

    def _leads_of_variable(self, name: str, state: ViewState) -> frozenset:
        found = NOWHERE.union(*(view.leads for view in self._views_along(name, state)), {Own(name)} if name in self.unit.contents else ()) - {SHOWN}

        # Scripts may come into the same function again, and it finds the same list there
        if name in self.unit.kept_lists:
            found |= {f"{LASTING} {name.split('@')[0]}"}

        return found or ({ELSEWHERE} if name in self.unit.outlets else NOWHERE)

    def _leads_of_member(self, node: tuple, state: ViewState) -> frozenset:
        base, guarded, source = node[2], node[5], node[7]

        # A field may have a mutex as well as the lock of its entity, and scripts change it under both
        if guarded and (not guarded.startswith(UNWATCHED) or TWOFOLD in guarded) and not self._is_own_copy(base):
            return self._data_of(guarded.rsplit(" ", 1)[-1], base, self.covers_now(base, state))
        if source == "shared" and base == ("other", []) and node[1] in self.unit.kept_lists:
            return frozenset({f"{LASTING} {node[1]}"})

        # Whatever an object has without its lock never changes, or has a lock of its own
        if source == "shared" or self.kind_of(base) in OBJECTS:
            return frozenset({ELSEWHERE})

        # A record does not tell which of its ways leads where
        return self.leads(base, state) | ({ELSEWHERE} if node[1] in self.unit.outlets else NOWHERE)

    def _is_own_copy(self, value) -> bool:
        """Whether a storage object is a variable of the function, which keeps what it has until the end."""

        name, unit = value[1] if isinstance(value, tuple) and value and value[0] == "var" else THIS, self.unit

        if name == THIS or self._kind_of_variable(name) != "" or any(name in names for names in (unit.borrowed, unit.references, unit.handles, unit.lent)):
            return False

        # A way into a list leads along when the list goes over to another object
        calls = (node for node in walk(self.program.trees_of(self.function)) if node[0] == "call" and node[2] in ("move", "forward", "swap"))
        return not any(("var", name) in walk([node[4], *node[5]]) for node in calls)

    def _leads_of_call(self, node: tuple, state: ViewState) -> frozenset:
        _kind, usr, name, parent, target, arguments, _line, _returns = node

        if name == "operator[]" and parent == "array":
            return self.leads(target, state)

        callee = self.program.callees.get(usr)

        if callee is None:
            return self._leads_of_result(node, None, state)

        found = self.fitting(self._leads_of_result(node, callee, state), callee["view"]) if callee["view"] else NOWHERE
        is_known = bool(found) and (name in LOOKERS or bool(self.ways.bodies(usr)))
        return found | ({ELSEWHERE} if callee["outlet"] and not is_known else NOWHERE)

    def _leads_of_result(self, node: tuple, callee: dict | None, state: ViewState) -> frozenset:
        _kind, usr, name, parent, target, arguments, _line, _returns = node
        closures = self.closure_keys(target, usr) if name == "operator()" else []

        if closures:
            return NOWHERE.union(*(self._closure_leads.get((key, id(node)), NOWHERE) for key in closures))
        if callee is not None and self.ways.bodies(usr) and not callee["hidden"]:
            return self._translated(self.ways.given(usr).get((THIS,) if self._builds(node) or name in FACTORIES else RESULT, NOWHERE), node, state)
        if self.ways.asks_stranger(self.unit, node):
            return self.leads([target, *arguments], state) | self._result_of(target)
        if callee is None or name == "operator()":
            given = [target, *arguments]
        elif ALGORITHM.match(parent):
            given = arguments[:1]
        elif name == "extract" and self._is_in_place(target):
            return NOWHERE  # The element belongs to whoever has taken it out
        else:
            # A method of the library leads into its object, and any other function may lead into all that it gets
            given = [target] if target is not None else self._views_of(node)

        return self.leads(given, state).union(*(self._closure_leads.get((key, id(node)), NOWHERE) for key in self.givers(node)))

    def _builds(self, node: tuple) -> bool:
        """Whether a call is that of a constructor, also of one that the class has from its base."""

        return node[4] is None and (node[2].removesuffix(OWN_NAME) == node[3] or bool(self.program.callees.get(node[1], {}).get("inherits")))

    def _views_of(self, node: tuple) -> list:
        """The arguments that a function gets as views; one that the compiler has written copies whatever the object has."""

        callee = self.program.callees.get(node[1])

        if callee is None or callee["hidden"]:
            return node[5]

        return [node[5][index] for index in sorted(callee["views"]) if index < len(node[5])]

    @staticmethod
    def _value_at(slot: tuple, node: tuple):
        """The value that a call gives to a parameter."""

        return node[4] if slot[0] == THIS else node[5][slot[0]] if slot[0] < len(node[5]) else None

    def _result_of(self, callback) -> frozenset:
        """What a callback returns that a parameter has brought: only the callers know where that leads."""

        while isinstance(callback, tuple) and callback and callback[0] == "member":
            callback = callback[2]

        name = callback[1] if isinstance(callback, tuple) and callback and callback[0] == "var" else ""
        slots = {THIS: THIS, **{item: index for index, (item, _kind) in enumerate(self.function["params"])}}
        return frozenset({(slots[name], RESULT)}) if name in slots else NOWHERE

    def _leads_at(self, slot: tuple, node: tuple, state: ViewState) -> frozenset:
        """What a call gives to a parameter leads into, or what the callback there has returned."""

        value = self._value_at(slot, node)

        if RESULT not in slot:
            return self.leads(value, state)

        return self._result_of(value).union(*(self._closure_leads.get((key, id(node)), NOWHERE) for key in self.argument_keys(value)))

    def _translated(self, leads: frozenset, node: tuple, state: ViewState) -> frozenset:
        """What a function tells about its parameters, said of the values that a call gives to them."""

        values = [self._leads_at(slot, node, state) for slot in leads if isinstance(slot, tuple)]
        held = [self._data_of(item.field, self._value_at(item.slot, node), self.covers_of_slot(item.slot, node, state, now=True)) for item in leads if isinstance(item, Held)]
        return NOWHERE.union(*values, *held, (item for item in leads if isinstance(item, (str, Own))))

    # Uses

    def look(self, name: str, state: ViewState) -> None:
        """Somebody goes along a view, and along those that a variable has to which it leads."""

        for view in self._views_along(name, state):
            self.blame_view(view, name.split("@")[0])

    def blame_view(self, view: View, name: str, callee: str = "", types: frozenset[str] = EVERYTHING) -> None:
        """Somebody goes along a view to something of these types, which may be out of date."""

        for lead, launch in view.stale.items():
            self.blame(self.fitting(frozenset({lead}), types), launch, name, callee)

    def blame(self, leads: Iterable, launch: Launch, name: str, callee: str = "") -> None:
        for lead in leads:
            if isinstance(lead, Own):
                continue
            if isinstance(lead, tuple):
                self.late.setdefault(lead, launch)
            elif not any(item[:3] == (self._line, name, field_of(lead)) for item in self.blamed):
                self.blamed.append(Stale(self._line, name, field_of(lead), launch, callee))

    def visit(self, node, state: State | None) -> State | None:
        if state is not None and isinstance(node, tuple) and node and node[0] == "var":
            self.look(node[1], state)
        if state is not None and isinstance(node, tuple) and node and node[0] == "assign" and self.program.is_nothing(node[2]):
            state = self._emptied_view(node[1], state)

        state = super().visit(node, state)

        if state is not None and isinstance(node, tuple) and node and node[0] == "lambda" and node[1] in self.unit.lambdas:
            self._check_callback(node[1], state)
            state = self._with_copies(node[1], state)

            for name in sorted(self.unit.captured(node[1]) & self.unit.views.keys()):
                if self.unit.captures.get(name):
                    self._check_parts(("other", self.unit.values_of(node)), name, self.unit.views[name], state)
        if state is not None and isinstance(node, tuple) and len(node) > 2 and node[0] == "other":
            # The type of such an object fits nothing that the owner of the bytes has, so nobody would know any more where it leads
            self.blame(self.leads(node[1], state), Launch(self._line, HIDDEN, ""), node[2])

        return state

    def condition(self, node, state: State | None) -> tuple[State | None, State | None]:
        """The question whether a handle is null goes along nothing, unless its variable is a name for something else."""

        if state is None or not isinstance(node, tuple) or not node:
            return super().condition(node, state)

        if node[0] == "call" and node[2] == "operator bool" and node[3] in BORROWING_HANDLES and node[4]:
            place = node[4][2] if node[4][:2] == ("member", "operator bool") else node[4]

            if place[0] == "var" and place[1] not in self.unit.renames:
                return self.with_value(state, node[4]), self.without_value(state, node[4])
        elif node[0] == "var":
            # A raw pointer looks the same as the number that it leads to
            self.look(node[1], state)

        return super().condition(node, state)

    def _check_callback(self, key: str, state: ViewState) -> None:
        """A callback that runs later goes along the views that it has captured, whatever has happened until then."""

        entry = self.unit.lambdas[key]

        if not entry["deferred"] and key not in self.unit.kept:
            return

        # Handles of the object itself, as long as nobody has made them lead to another one
        is_kept, copies = bool(entry["keepers"] - self.unit.changed), self._copied_by(key)

        for name in sorted(self.unit.captured(key) - ({THIS} if is_kept else set())):
            leads = self._leads_of_copy(name, state) if name in copies else self.leads(("var", name), state)
            self.blame(leads, Launch(entry["line"], LATER, ""), name.split("@")[0])

    def _copied_by(self, key: str) -> list[str]:
        """The views that a lambda has copies of, except those with a value and a name of their own."""

        entry = self.unit.lambdas[key]
        is_rest, named = entry["copied"]
        names = NOWHERE.union(*(self.unit.captured(item) for item in (key, *entry["instances"].values()))) & self.unit.views.keys()
        return sorted(name for name in names - self.unit.lasting - {THIS} if not self.unit.captures.get(name) and (name.split("@")[0] in named) != is_rest)

    def _leads_of_copy(self, name: str, state: ViewState) -> frozenset:
        """The copy of a reference is a copy of the thing itself, so it leads only where that one does."""

        leads = self.leads(("var", name), state)
        return self.fitting(leads, self.unit.outlets.get(name, NOWHERE)) if name in self.unit.renames else leads

    def _with_copies(self, key: str, state: ViewState) -> ViewState:
        """A lambda is written here, so its copies of variables lead where these do now."""

        for name in self._copied_by(key):
            view = state.views.get(name, View(NOWHERE))

            if name in self.unit.renames:
                self.look(name, state)
                view = View(self._leads_of_copy(name, state), depth=self.depth)

            state = replace(state, views={**state.views, f"{name}@{key}": view})

        return state

    def _with_own_copies(self, key: str, state: ViewState | None) -> ViewState | None:
        """The body of a lambda means its copies when it names the variables; the same again gives these back to whoever runs it."""

        home, views = self.unit.lambdas[key]["pattern"] or key, dict(state.views) if state is not None else {}

        for name in self._copied_by(key):
            copy = f"{name}@{home}"

            if copy in views:
                views[name], views[copy] = views[copy], views.get(name, View(NOWHERE))

        return replace(state, views=views) if state is not None else None

    # What changes the data

    def waited(self, state: State, cause: str, line: int, *, is_wait: bool = True) -> State:
        return super().waited(state, cause, line, is_wait=is_wait).aged(Launch(line, cause, ""), 0 if is_wait else self.depth)

    def freed_game(self, state: State, root: str | None, name: str, line: int) -> State:
        return super().freed_game(state, root, name, line).aged(Launch(line, name, ""))

    def closed(self, depth: int, mutexes: frozenset, state: LockState) -> LockState:
        is_scope = self.depth > depth
        state = super().closed(depth, mutexes, state)
        return state.aged(Launch(self._line, END_OF_SCOPE, ""), depth + 1) if is_scope else state

    def changed_by(self, node: tuple, state: State) -> State:
        state = super().changed_by(node, state)
        return state.aged(cause_of(node)) if any(body in self.proof.frees for body in self.ways.bodies(node[1])) else state

    def placed_by(self, root: str, covers: Mapping[str, frozenset[Cover]], state: State | None, second: Mapping[str, frozenset[Cover]] | None = None) -> State | None:
        state = super().placed_by(root, covers, state, second)
        return self.left_alone(self.lineage_of(split(root)[0]), state.covers.get(root, NOWHERE), state) if state is not None else None

    def with_strays(self, lineage: tuple[str, ...], covers: Mapping[str, frozenset[Cover]], state: State, akin: Iterable[str] = ()) -> State:
        return self.left_alone(lineage, covers.get("", NOWHERE), super().with_strays(lineage, covers, state, akin))

    def left_alone(self, lineage: tuple[str, ...], covers: frozenset[Cover], state: ViewState) -> ViewState:
        """An entity has got another holder, so nothing but a lock of its own protects its data now."""

        if is_good(covers):
            return state.deepened(max(item.depth for item in covers), lambda lead: self.ways.is_part_of(lead, lineage))

        return state.aged(Launch(self._line, NEW_HOLDER, ""), is_hit=lambda lead: self.ways.is_part_of(lead, lineage))

    def part(self, state: State, cause: str, line: int) -> State:
        state = super().part(state, cause, line)

        for lineage in self.program.links.values():
            covers = [value for name, value in state.covers.items() if split(name)[0] == name and self._kind_of_variable(name) == "entity" and self.may_be(name, lineage)]

            # Whoever goes on after the change of a link has to hold the entity behind it under some name
            if not covers or not all(map(is_good, covers)):
                state = state.aged(Launch(line, cause, ""), is_hit=lambda lead, lineage=lineage: self.ways.is_part_of(lead, lineage))

        return state

    def outlived(self, over: list[str], classes: Iterable[tuple[str, ...]], launch: Launch, state: State) -> State:
        state = super().outlived(over, classes, launch, state)

        for lineage in {*classes, *map(self.lineage_of, over)}:
            state = state.aged(launch, is_hit=lambda lead, lineage=lineage: self.ways.is_part_of(lead, lineage))

        return state

    def disturbs(self, node) -> bool:
        return super().disturbs(node) or any(self.ways.moves(self.unit, call) for call in self.unit.calls_in(self.program, node))

    # Variables and other places

    def found_at(self, value, state: ViewState, name: str = "") -> View:
        """What a value leads into, as far as the variable can keep it that gets the value."""

        leads = self.leads(value, state)
        return self._view_of(name, leads) if name else View(leads, depth=self.depth)

    def _view_of(self, name: str, leads: frozenset) -> View:
        return View(self._kept_by(name, self.fitting(leads, self.unit.views.get(name, NOWHERE))), depth=self.depth)

    def _kept_by(self, name: str, leads: frozenset) -> frozenset:
        """That a variable leads to nobody knows what matters only if something can be put there along it."""

        return leads if name in self.unit.outlets else leads - {ELSEWHERE}

    def bind(self, name: str, value, state: State) -> State:
        leads = self.leads(value, state) if name in self.unit.views else NOWHERE
        state = super().bind(name, value, state)

        if name not in self.unit.views or value is None or name == self._along:
            return state
        if name in self.unit.lasting or SHOWN in state.views.get(name, View(NOWHERE)).leads:
            return self.keep(("var", name), leads, state, self.unit.views[name], level=ITSELF)

        # What a reference leads to gets a new value, and the way there stays as it is
        if name in self.unit.renames and name not in self._new:
            return self.keep(("var", name), leads, state, level=ITSELF)

        return state.with_view(name, self._view_of(name, leads))

    def named(self, name: str, value, state: State) -> State:
        leads = self.leads(value, state) if name in self.unit.views else NOWHERE
        self._new.add(name)
        state = super().named(name, value, state)
        self._new.discard(name)

        if name not in self.unit.views:
            return state
        if name in self.unit.lasting:
            return self.keep(("var", name), leads, state, self.unit.views[name], level=ITSELF)

        return state.with_view(name, self._view_of(name, leads))

    def captured_values(self, key: str, state: State | None) -> State | None:
        # Such a variable is new here, so a reference among them leads where its value is
        saved = self._new
        self._new = saved | {name for name in self.unit.captured(key) if self.unit.captures.get(name)} if key in self.unit.lambdas else saved
        state = super().captured_values(key, state)
        self._new = saved
        return state

    def _statement_decl(self, node: tuple, state: State) -> State | None:
        name = node[1]
        self._new.add(name)
        state = super()._statement_decl(node, state)
        self._new.discard(name)

        if state is not None:
            self._check_parts(node[3], name, self.unit.views.get(name, NOWHERE), state)
        if state is None or name not in self.unit.views or name in self.unit.lasting:
            return state

        return state.with_view(name, self.found_at(node[3], state, name))

    def _statement_expr(self, node: tuple, state: State) -> State | None:
        state = super()._statement_expr(node, state)
        call = node[1]

        # What a constructor makes for a base class is a part of its own object
        if state is not None and self.function["owns_this"] and isinstance(call, tuple) and call[0] == "call" and self._builds(call):
            state = self.keep(("var", THIS), self.leads(call, state), state, EVERYTHING)

        return state

    def assign(self, target, value, state: State | None) -> State | None:
        # A handle leads to the same place as before, whatever is put there
        saved, self._along = self._along, None if isinstance(target, tuple) and target and target[0] == "var" else self.root(target)
        state = super().assign(target, value, state)
        self._along = saved

        if state is None or not isinstance(target, tuple) or not target:
            return state

        self._check_parts(value, describe(target), self.unit.views.get(target[1], NOWHERE) if target[0] == "var" else self._holds(target), state)

        # The value has been found before the place was
        if target[0] != "var" and self.disturbs(target):
            self.blame(self.fitting(self.leads(value, state), self._holds(target)), Launch(self._line, OTHER_SIDE, ""), self.name_of(value))

        if target[0] == "var":
            view = state.views.get(target[1]) if target[1] in self.unit.renames else None

            # The new value goes along the reference; what has been there until now does not matter
            if view is not None:
                self.blame_view(view, target[1].split("@")[0], types=self.unit.targets.get(target[1], self.unit.views[target[1]]))

            return state

        return self.keep(target, self.leads(value, state), state, level=ITSELF)

    def _holds(self, place) -> frozenset[str]:
        """Types that the ways lead to which a place is made for; none for a place that gets a copy of what is there."""

        while isinstance(place, tuple) and place:
            if place[0] == "var":
                return (self.unit.views if place[1] in self.unit.contents else self.unit.outlets).get(place[1], NOWHERE)
            if place[0] == "member":
                return self.unit.view_fields.get(place[1], NOWHERE)
            if place[0] == "cond":
                return self._holds(place[2]) | self._holds(place[3])
            if place[0] == "call" and place[1] in self.program.callees:
                return self.program.callees[place[1]]["outlet"]
            if place[0] == "call" and place[2] == "operator*" and place[4][0] in ("var", "member"):
                # What a raw pointer leads to
                return self.unit.outlets.get(place[4][1], NOWHERE)
            if place[0] == "call":
                place = place[4] if place[2] in LOOKERS else None
            else:
                place = place[1][0] if place[0] == "other" and len(place[1]) == 1 else None

        return EVERYTHING

    def _owners_of(self, place, state: ViewState, level: int) -> set[str] | None:
        """The variables that have what is put into a place, or a parameter, for which the callers answer; nothing if somebody else may find it too."""

        while isinstance(place, tuple) and place:
            if place[0] == "var":
                return self._owners(place[1], state, level)
            if place[0] == "member":
                is_way = place[1] in self.unit.targets or (level == ALONG and f"{place[1]}[]" in self.unit.targets)

                if place[5] or self.kind_of(place[2]) in OBJECTS or (level != ITSELF and (place[7] == "shared" or is_way)):
                    return None

                place, level = place[2], INSIDE
            elif place[0] == "call" and place[2] in LOOKERS and not self.ways.bodies(place[1]):
                inner = place[4] if place[4] is not None else place[5][0] if place[5] else None

                if place[4] is not None and place[3] in BORROWING_HANDLES | KEEPING_HANDLES:
                    level = max(level, BEHIND if inner[0] == "var" else INSIDE)
                elif place[4] is not None or place[2] not in PASS_THROUGH:
                    level = INSIDE if level <= BEHIND else ALONG

                place = inner
            elif place[0] == "other" and len(place[1]) == 1:
                place = place[1][0]
                level = max(level, BEHIND if isinstance(place, tuple) and place[0] == "var" else INSIDE)
            else:
                return None

        return None

    def _owners(self, name: str, state: ViewState, level: int) -> set[str] | None:
        pending, seen, found = [(name, level)], set(), set()

        while pending:
            item = pending.pop()

            if item in seen:
                continue

            seen.add(item)
            name, level = item
            leads = state.views.get(name, View(NOWHERE)).leads

            if not name or name in self.unit.lasting or name in self._strangers or SHOWN in leads or (name == THIS and THIS not in self._answered):
                return None

            ways = self.unit.targets.get(name) if level != ITSELF or name in self.unit.renames else None
            elements = self.unit.targets.get(f"{name}[]") if level == ALONG else None

            if ways is None:
                found.add(name)
            if ways is None and elements is None:
                continue

            leads = self.fitting(leads, ways or elements)

            if (ways is not None and not leads) or any(isinstance(lead, (str, Held)) or (isinstance(lead, tuple) and RESULT in lead) for lead in leads):
                return None

            # What a parameter leads to is known by its name
            found.update(self._places[lead] for lead in leads if isinstance(lead, tuple))
            pending.extend((lead.name, level if level > BEHIND else ITSELF) for lead in leads if isinstance(lead, Own))

        return found

    def keep(self, place, leads: frozenset, state: ViewState, types: frozenset[str] | None = None, *, level: int = INSIDE) -> ViewState:
        """A place gets a view: its owner leads there as well from now on."""

        leads = self.fitting(leads, self._holds(place) if types is None else types) if leads else leads

        if not leads:
            return state

        owners = self._owners_of(place, state, level)

        if owners is None:
            return self._given_away(leads, describe(place), state)

        for owner in sorted(owners):
            state = state.with_more(owner, self._kept_by(owner, leads), self.depth)

        return state

    def _given_away(self, leads: frozenset, name: str, state: ViewState) -> ViewState:
        """Somebody else has the views now, and a way to the variables among them for as long as those are there."""

        self.blame(leads, Launch(self._line, KEPT, ""), name)
        return self._shown(leads, state)

    def _shown(self, leads: frozenset, state: ViewState) -> ViewState:
        for name in sorted(lead.name for lead in leads if isinstance(lead, Own) and lead.name):
            state = state.with_more(name, frozenset({SHOWN}), self.depth)

        return state

    # Calls

    def statement(self, node, state: State | None) -> State | None:
        if isinstance(node, tuple) and node and type(node[-1]) is int:
            self._line = node[-1]

        return super().statement(node, state)

    def call(self, node: tuple, state: State) -> tuple[State | None, State | None]:
        self._line = node[6] or self._line
        name, target, callee = node[2], node[4], self.program.callees.get(node[1], {})
        is_written = callee.get("owner", "audited") == "audited" and not callee.get("hidden", False)

        if is_written and name == "operator=" and isinstance(target, tuple) and target[0] == "var":
            # An assignment that the project has written may go along the ways that the object has had until now
            self.look(target[1], state)
        elif not is_written and (name == "clear" or (name == "operator=" and all(map(self.program.is_nothing, node[5])))) and not any(self.ways.stirring.ended_by(node)):
            state = self._emptied_view(target, state)

        return super().call(node, state)

    def _emptied_view(self, place, state: ViewState) -> ViewState:
        """An own variable loses all that it has, and so all of its ways."""

        name = place[1] if isinstance(place, tuple) and place and place[0] == "var" else ""

        if name not in self.unit.contents or name in self.unit.lasting or SHOWN in state.views.get(name, View(NOWHERE)).leads:
            return state

        return state.with_view(name, View(NOWHERE, depth=self.depth))

    def known_call(self, node: tuple, state: State) -> tuple[State | None, State | None] | None:
        sides = super().known_call(node, state)

        # One that the project has written is a call like any other
        if sides is not None and sides[0] is not None and node[2] == "operator=" and not self.program.overriders(node[1]):
            self._check_order(node, sides[0])

        return sides

    def called(self, node: tuple, state: State) -> tuple[State | None, State | None]:
        _kind, usr, name, parent, target, arguments, line, _returns = node
        self._line = line

        for item in self._views_of(node):
            self._check_parts(item, self.name_of(item), EVERYTHING, state)

        self._check_order(node, state)

        # The end of a scope does not name the variable whose life ends there
        if name.startswith("~") and isinstance(target, tuple) and target[0] == "var":
            self.look(target[1], state)

        late, label = self.ways.late_slots(usr), f"{parent}::{name}" if parent else name

        for slot, launch in late.items():
            leads = self._leads_at(slot, node, state) if RESULT not in slot else NOWHERE
            self.blame(leads, launch, self.name_of(self._value_at(slot, node)), label)
            state = self._shown(leads, state) if launch.name in (KEPT, LATER) else state

        # A function that nobody has read may go along all that it gets while it runs a callback; an event has only a copy of its own list for that
        is_read = bool(self.ways.bodies(usr)) or (library_name(node) in READS_BEFORE and self.program.is_of_library(node)) or (name == "operator()" and bool(self.closure_keys(target, usr)))
        hidden, what = f"call@{id(node)}", "an argument" if parent == EVENT_CLASS else "the range"
        places = [target if parent != EVENT_CLASS else None, *self._views_of(node)]
        given = NOWHERE if is_read else frozenset(lead for lead in self.leads(places, state) if not isinstance(lead, Own))
        passed = self._translated(self.ways.passed(usr), node, state) | (self.leads(arguments, state) if self.ways.asks_stranger(self.unit, node) else NOWHERE)
        self.callback_leads |= frozenset(lead for lead in passed if not isinstance(lead, Own))
        saved, self._given_leads = self._given_leads, self.leads([target, *arguments], state) | passed
        sides = super().called(node, state.with_view(hidden, View(given, depth=self.depth)))
        self._given_leads, self._line = saved, line

        # Its callbacks have run by now
        for slot, launch in late.items():
            self.blame(self._leads_at(slot, node, state) if RESULT in slot else (), launch, "what a callback returns", label)

        is_loud, result = self.ways.stirring.runs(self.unit, node), []

        for side in sides if sides[0] is not sides[1] else sides[:1]:
            if side is not None:
                side = side.aged(cause_of(node)) if is_loud else side
                view = side.views.get(hidden)

                if view is not None:
                    self.blame_view(view, what, library_name(node))

                side = self._filled(node, side.without_view(hidden))

            result.append(side)

        return result[0], result[-1]

    def _check_order(self, node: tuple, state: ViewState) -> None:
        """What a call has found for one of its parameters may change while a later one is computed."""

        # A callback runs later than that
        operands = [(turn, item) for turn, item in operands_of(node) if not self.program.is_lambda(item)]
        moving = [(turn, item) for turn, item in operands if self.disturbs(item)] if len(operands) > 1 else []
        views = {id(item) for item in (node[4], *self._views_of(node))}
        other_side = OTHER_SIDE if ASSIGNMENT.match(node[2]) else "another argument of the same call"

        for turn, item in operands if moving else ():
            # Scripts below a ban change what a field of an entity has, but not where it is
            is_fixed = self._is_in_place(item)

            if id(item) in views and any(other is not item and later >= turn and not (is_fixed and self._only_stirs(other)) for later, other in moving):
                self.blame(self.leads(item, state), Launch(node[6], other_side, ""), self.name_of(item))

    def _is_in_place(self, value) -> bool:
        """Whether a value is a field of an entity itself, or a part of one, and nothing that such a field leads to."""

        while isinstance(value, tuple) and value and value[0] == "member" and value[1] not in self.unit.view_fields:
            if self.kind_of(value[2]) in ("entity", "engine"):
                return True

            value = value[2]

        return False

    def _only_stirs(self, value) -> bool:
        return not super().disturbs(value) and not any(self.ways.unlocks(call) for call in self.unit.calls_in(self.program, value))

    def _check_parts(self, value, name: str, types: frozenset[str], state: ViewState) -> None:
        """The same for the parts of one value: braces go from left to right, and nothing else tells an order."""

        leads = self.fitting(self.leads(value, state), types) if types and self.disturbs(value) else NOWHERE

        for node in walk(value) if leads else ():
            parts = [item for _name, item in node[1]] if node[0] == "record" else node[1] if node[0] == "other" else []
            is_ordered = node[0] == "record" or parts[-1:] != [("other", [])]

            # Whoever gets a sum by reference has no way to what was added
            for index, part in enumerate(parts if is_ordered or ANYTHING not in types else ()):
                if any(self.disturbs(other) for other in (parts[index + 1:] if is_ordered else [*parts[:index], *parts[index + 1:]])):
                    self.blame(leads & self.leads(part, state), Launch(self._line, "another part of the same value", ""), name.split("@")[0])

    def _filled(self, node: tuple, state: ViewState) -> ViewState:
        """Whatever a call may change gets the views that the function puts there."""

        _kind, usr, name, parent, target, _arguments, _line, _returns = node
        callee = self.program.callees.get(usr, {})

        if self.ways.bodies(usr):
            for slot, leads in self.ways.given(usr).items():
                place = self._value_at(slot, node) if slot != RESULT else None

                # The object that a constructor builds is its result
                if place is not None:
                    state = self.keep(place, self._translated(leads, node, state), state, self._holds(place) or EVERYTHING, level=ALONG)
                elif slot == (THIS,) and name in COUNTED_FACTORIES:
                    state = self._given_away(self._translated(leads, node, state), "the new object", state)

            return state

        views = self._views_of(node)

        if name in COUNTED_FACTORIES:
            return self._given_away(self.fitting(self.leads(views, state), callee.get("outlet", EVERYTHING)), "the new object", state)
        if parent in SYNCHRONIZED_TYPES or (parent in KEEPING_HANDLES and self._builds(node) and len(node[5]) > 1):
            # Whoever knows an atomic may read it, and a handle with an end of its own goes along the way whenever that comes
            return self._given_away(self.leads(views, state), f"the {parent}", state)
        if name == "swap" and "@exchange<" not in usr:
            # Each place gets the value of the other one, and no field of an entity has a way into data
            views = [item for item in [target, *views] if item is not None and not (item[0] == "member" and item[5])]

        # Only of the library it is known that it makes nothing up
        is_library = callee.get("owner", "audited") != "audited"

        for place in self.program.changed_by(self.unit, node) if views or not is_library else ():
            leads = self.leads([item for item in views if item is not place], state)
            level = ALONG if not is_library else ITSELF if place is not target or (name in HANDLE_WRITES and parent in BORROWING_HANDLES | KEEPING_HANDLES) else BEHIND
            state = self.keep(place, leads if is_library else leads | {ELSEWHERE}, state, level=level)

        return state

    # Loops, lambdas and returns

    def enter_loop(self, node: tuple, state: State) -> State:
        state = super().enter_loop(node, state)
        return state.with_view(f"range@{id(node[3])}", self.found_at(node[3], state))

    def enter_element(self, name: str, element: str, source, state: State) -> State:
        view = state.views.get(f"range@{id(source)}")

        # For the next element the loop goes along the way that it found before the first one
        if view is not None:
            self.blame_view(view, "the loop")

        state = super().enter_element(name, element, source, state)
        return state.with_view(name, self.found_at(source, state, name)) if name in self.unit.views else state

    def enter_parameter(self, name: str, kind: str, argument, state: State) -> State:
        leads = self.leads(argument, state) if argument is not None else self._given_leads
        state = super().enter_parameter(name, kind, argument, state)
        return state.with_view(name, self._view_of(name, leads)) if name in self.unit.views else state

    def run_argument_lambdas(self, node: tuple, state: State, launch: Launch | None) -> State | None:
        if self.ways.stirring.runs(self.unit, node) and self.lambdas_inside(node):
            # Nothing tells whether the callback runs before the scripts or after them
            state = state.merged(state.aged(cause_of(node)))

        return super().run_argument_lambdas(node, state, launch)

    def run_lambda(self, key: str, arguments: list | None, state: State | None) -> tuple[State | None, State | None]:
        site, line = self._site, self._line
        # A lambda that calls itself has them already
        has_copies = key in self.unit.lambdas and key not in self._inline_stack
        self._returned.append(NOWHERE)
        yes, no = super().run_lambda(key, arguments, self._with_own_copies(key, state) if has_copies else state)
        self._closure_leads[key, site] = self._closure_leads.get((key, site), NOWHERE) | self._returned.pop()
        self._line = line

        if not has_copies:
            return yes, no

        given = self._with_own_copies(key, yes)
        return given, given if yes is no else self._with_own_copies(key, no)

    def with_result(self, value, launch: Launch | None, state: State) -> State:
        leads = self.leads(value, state) if value is not None else NOWHERE
        view = View(leads if self._returned else self.fitting(leads, self._result_types), depth=self.depth)
        # Nothing tells whether a lambda returns a way or a copy
        self._check_parts(value, "the result", self._result_types if not self._returned else NOWHERE, state)
        return super().with_result(value, launch, state).with_view(RESULT, view)

    def finished(self, value, state: State | None) -> None:
        super().finished(value, state)
        view = state.views.get(RESULT) if state is not None else None

        if view is None:
            return
        if self._returned or self._result_types:
            self.blame_view(view, "the result")
        if self._returned:
            self._returned[-1] |= view.leads


def view_findings(program: Program) -> list[Finding]:
    proof = ViewProof(program)
    findings = {}

    for usr in sorted(proof.members):
        function, flows = program.functions[usr], proof.flows(program.functions[usr])
        flows[0].given()  # It blames what the function leaves behind its parameters
        found = [(item, item.line) for flow in flows for item in flow.blamed]

        # Nobody follows what a script, or whoever calls the function through a pointer, does with what it gets
        if function["export"] or usr in program.taken:
            names = {RESULT: "the result", (THIS,): THIS, **{(index,): name.split("@")[0] for index, (name, _kind) in enumerate(function["params"])}}
            found += [
                (Stale(function["line"], names[slot], field_of(lead), Launch(0, KEPT, "")), function["line"])
                for slot, leads in proof.gives[usr].items() for lead in leads if isinstance(lead, (str, Held))
            ]

        for item, line in found:
            findings.setdefault((function["path"], line, item.name, item.lead), Finding(function["path"], line, "error", STALE_VIEW, describe_view(function, item), function["name"]))

    return [*findings.values(), *_unseen_findings(proof)]


def _unseen_findings(proof: ViewProof) -> Iterator[Finding]:
    """Scripts that run below a ban where no tree shows a call: nobody could tell which views are out of date after them."""

    program = proof.program
    places = [(path, line, usr, "::".join(filter(None, (program.callees[usr]["parent"], program.callees[usr]["name"])))) for path, line, usr in program.outside]

    for usr, function in program.functions.items():
        # The trees show the ends of variables, handles and containers
        if (function["implicit"] or _is_special(function)) and DESTRUCTOR.search(usr) is None:
            places.append((function["path"], function["line"], usr, function["name"]))

    for path, line, usr, name in sorted(places):
        # Without a ban the other proofs have to know them as well, and have told so
        if is_followed_path(path) and not program.runs_scripts(usr) and not proof.stirring.found.isdisjoint((*program.reached(usr), *program.found_by_name(usr))):
            yield Finding(path, line, "error", STALE_VIEW, f"{name} runs scripts below a ban where nothing shows it, and they may change data that somebody has a way into; run them in a statement of their own", name)


def describe_view(function: dict, item: Stale) -> str:
    data = item.lead if item.lead.startswith(LASTING) else f"{item.lead}, data of an entity"
    way = f"{function['name']}: {item.name} leads into {data}"

    if item.launch.name in (KEPT, LATER) and item.callee:
        return f"{way}, and {item.callee} gives it to {item.launch.name}; give it a copy"
    if item.launch.name == KEPT:
        return f"{function['name']}: {item.name} gets a way into {data}, and is {KEPT}; give it a copy"
    if item.launch.name == HIDDEN:
        what = f"{item.callee} makes an object of another type of them" if item.callee else f"they become {item.name}"
        return f"{function['name']}: {data}, has the bytes, and {what}, so nothing tells where that leads; write it in another way"
    if item.launch.name == LATER:
        return f"{way}, and is given to {LATER}; give it a copy"

    cause = f"{item.launch.name} at line {item.launch.line}" if item.launch.line else item.launch.name

    if item.callee:
        return f"{way}, and {item.callee} goes on along it after {cause}, which may have changed the data; give it a copy"

    return f"{way}, which {cause} may have changed; read it again, or make a copy before"
