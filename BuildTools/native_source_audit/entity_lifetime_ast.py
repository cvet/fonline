"""libclang worker of the entity-lifetime audit: one translation unit in, compact statement trees out.

Every unit runs in its own process (``python entity_lifetime_ast.py <request.json> <response.pickle>``), so a crash
inside libclang names its file instead of taking the audit down.  The analysis itself lives in ``entity_lifetime.py``.

Expressions and statements are nested tuples whose first element is the node kind:

- ``('var', id)``, ``('bool', value)``, ``('function', usr)`` for the name of a function, ``('lambda', key)``, ``('other', [exprs])``;
  a lambda whose captures call something of the project when it is created has those expressions as a third item;
- ``('member', name, base, quiet, kind, guarded, line, source)``, where ``guarded`` names a field that only the lock of its
  entity protects, or after ``unwatched`` and the way to a mutex one that this mutex guards, with ``const``, ``mutable``,
  ``written``, ``lent`` or ``twofold`` before the name where that matters, and ``source`` tells whose cover the entities in the field have: ``'owner'`` and ``'link'`` that of the
  object itself, ``'holder'`` leads to what holds the object, ``'near'`` to others in the same holder, ``'plain'`` to no entity
  at all, ``'free' | 'shared' | ''``; a variable that outlives every call and leads to entities is a ``'shared'`` one of nobody;
- ``('record', [(field, expr)], [fields])`` for a braced record that holds entities or callbacks, with those of its fields at the
  end that have the mark ``FO_LTA_NO_SCRIPTS``;
- ``('call', usr, name, parent, object, [arguments], line, returns)`` with ``returns`` in ``'entity' | 'list' | ''``;
  a call that a template leaves open has no ``usr`` and the parent ``UNRESOLVED``;
- ``('and' | 'or', left, right)``, ``('not', expr)``, ``('cond', test, yes, no)``, ``('assign', target, value)``,
  ``('throw', [exprs], line, (classes))`` with the type of what is thrown and all that it derives from, or none for one thrown again;
- ``('seq', [stmts])``, ``('decls', [stmts])``, ``('expr', expr, line)``, ``('decl', id, kind, init, line)``, ``('ban',)``,
  ``('if', test, then, else, line)``, ``('range', [ids], kind, expr, body, line)``,
  ``('loop', [init], test, [step], body, line)``,
  ``('do', body, test, line)``, ``('ret', expr, line)``, ``('break',)``, ``('continue',)``,
  ``('try', body, [handlers], line, (types))`` with what each handler catches, or an empty string for everything,
  ``('switch', expr, body)``, ``('case', stmt)``.

A template says too little by itself, so every instance of it that a call reaches is read as a function or a lambda of its
own; names inside an instance end with its number.

What the trees cannot show is never dropped in silence: ``unread`` lists the places with the reason, and ``outside`` the
functions that Clang runs without showing the call.
"""

from __future__ import annotations

import ctypes
import json
import pickle
import re
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Iterator, NamedTuple


ANNOTATION_PREFIX = "fo::"
TRUSTED_PREFIX = "trusted:"  # An assumption of the proofs and a print of the text that arranges it follow
HANDED_OVER = "HandedReferencesComeBack"  # The assumption about the functions that give a counted reference to a script language and take it back
TRUSTED = ("Server/EntitySync.",)  # The implementation of the locks itself
OUTSIDE = ("Source/Client/", "Source/Tools/", "Source/Tests/", "Scripting/Client", "Scripting/Mapper")  # Code that runs in one thread, so the proofs do not follow it
SMART_POINTERS = {"ptr", "nptr", "refcount_ptr", "refcount_nptr", "propagate_const"}
CONTAINERS = {
    "vector", "small_vector", "span", "array", "map", "unordered_map", "multimap", "set", "unordered_set", "optional", "initializer_list",
    "pair", "tuple", "deque", "list", "subrange", "ref_view", "owning_view", "queue", "stack", "priority_queue", "variant",
    "table", "basic_deque",  # Clang names of the hash maps and sets and of the queue of the engine
}
PLAIN_CONTAINERS = {"array", "pair", "tuple", "optional", "variant"}  # Those that have no memory of their own
FUNCTION_OBJECTS = {"function", "copyable_function", "move_only_function", "function_ref", "fu2_function"}
# How Clang spells a type with a function object in it or behind it: the object itself, a lambda, a function and a pointer to one
FUNCTION_TYPE = re.compile(rf"\b(?:{'|'.join(sorted(FUNCTION_OBJECTS))})<|\(lambda|\([^()]*[*&]+[^()]*\)\s*\(|\)(?: noexcept)?$")
# Calls that return the same entity, or a list with the same entities, as their object or first argument
PASS_THROUGH = {
    "operator->", "operator*", "operator bool", "get", "hold_ref", "try_hold_ref", "as_ptr", "as_nptr", "cast", "dyn_cast", "from_addref",
    "forward", "make_nptr", "make_ptr", "move", "nptr", "ptr", "refcount_nptr", "refcount_ptr", "require_ptr", "require_refcount_ptr",
    "take_not_null", "release_ownership", "exchange", "value",
}
LIST_COPY = {"copy_hold_ref", "reverse"}
CONTAINER_WRITES = {"emplace_back", "push_back", "emplace_front", "push_front", "insert", "emplace", "insert_or_assign", "try_emplace", "emplace_hint"}
ELEMENT_ACCESS = {"operator[]", "front", "back", "at"}
SCOPE_GUARDS = {"scope_exit", "scope_fail", "scope_success"}
SELF_HANDLES = {"shared_from_this", "weak_from_this"}  # Methods that give a counted handle of the object itself
FACTORIES = {"make_refcounted", "make_unique", "make_shared", "make_unique_arr", "make_raw", "make_raw_arr"}  # Functions that create an object of their first template argument
# Non-const methods that change nothing by themselves: they only show the way to a part
ACCESSORS = PASS_THROUGH | ELEMENT_ACCESS | {"begin", "end", "rbegin", "rend", "find", "data", "lower_bound", "upper_bound", "equal_range", "as_ref"}
# The same for functions that get an object by a reference
LOOKERS = ACCESSORS | {"addressof", "as_const", "forward_like", "get_if", "size", "empty", "visit", "tie", "count", "contains", "operator|"}
KEYED = {"operator[]", "at", "find", "lower_bound", "upper_bound", "equal_range", "count", "contains"}  # Those of them that read what they look for
ALGORITHM = re.compile(r"^_+\w+_fn$")  # The function objects of std::ranges
RUN_AT_ONCE = {  # Functions without a parsed body that call what they get before they return
    "sort", "stable_sort", "find_if", "any_of", "all_of", "none_of", "count_if", "for_each", "transform", "remove_if", "erase_if", "unique", "visit", "invoke",
    "apply", "call_once", "parse", "safe_call", "vec_transform", "vec_filter", "vec_exists", "run_process_capturing_output", "lower_bound", "upper_bound",
    "wait", "wait_for", "wait_until",
    "accumulate", "adjacent_find", "binary_search", "clamp", "equal", "equal_range", "find_end", "find_first_of", "find_if_not", "includes", "inner_product", "is_heap",
    "is_heap_until", "is_partitioned", "is_permutation", "is_sorted", "is_sorted_until", "lexicographical_compare", "make_heap", "max", "max_element", "min", "min_element",
    "minmax", "minmax_element", "mismatch", "nth_element", "partial_sort", "partition", "partition_point", "pop_heap", "push_heap", "reduce", "search", "sort_heap",
    "stable_partition", "transform_reduce",
}
JOBS = {  # Functions without a parsed body that start work of its own with their callback
    "run_thread", "submit_async", "try_submit_async", "add_job", "set_exception_handler", "post", "async_read", "async_write", "async_accept", "async_wait", "thread", "jthread",
    "set_open_handler",
}
# What these make of a function runs where nobody can see it
ITERATOR_STEPS = {"next", "prev", "advance"}
ITERATOR = re.compile(r"iter", re.IGNORECASE)  # What libraries call the class of an iterator
# Library functions that put nothing new into the places between the iterators that they get
READING_ALGORITHMS = {
    "all_of", "any_of", "binary_search", "count", "count_if", "distance", "equal", "equal_range", "find", "find_if", "find_if_not", "for_each", "is_sorted", "lower_bound", "max_element",
    "min_element", "mismatch", "none_of", "reverse", "rotate", "search", "shuffle", "sort", "stable_sort", "upper_bound",
}
FUNCTION_ADAPTERS = {"invoke", "invoke_r", "bind", "bind_front", "bind_back", "mem_fn", "not_fn", "apply"}
# Names with a meaning of their own in the proofs, which a function of the project does not get by being called the same
KNOWN_NAMES = PASS_THROUGH | LIST_COPY | CONTAINER_WRITES | ELEMENT_ACCESS | SCOPE_GUARDS | FACTORIES | FUNCTION_OBJECTS | {"optional", "swap", "load", "store", "vec_transform"}
OWN_NAME = "()"  # After the name of such a function
LOCK_SCOPES = {"SyncContext", "ScopedSyncContext"}
EXPORT = re.compile(r"\bFO_SCRIPT_API\b")
EXPORT_FLAGS = re.compile(r"\s*///@\s*ExportMethod\b([^/]*)")
TAKES_DESTROYED = "AllowDestroyedEntityArgs"  # Flag of an export that gets destroyed arguments, which any other script call refuses
# Methods that count the references of an entity, and what gets at its counter around a handle
COUNTING_METHODS = {"AddRef", "TryAddRef", "Release"}
COUNTER_ACCESS = {"release_ownership", "from_adopted_ref", "get_pp", "call_addref", "call_try_addref", "call_release"}
GIVES_REFERENCE = "PassOwnership"  # And the one that tells it to take over a counted reference with the result
GUARDED_BY = re.compile(r"\bFO_TSA_GUARDED_BY\s*\(((?:[^()]|\([^()]*\))*)\)")
OBJECT_GUARDED_BY = re.compile(r"\bFO_TSA_PT_GUARDED_BY\b")  # The object behind a pointer and not the pointer itself
MUTABLE = "mutable "  # In the name of a field that a const function may write
READ_ONLY = "const "  # In the name of a field that is reached through a const object, so that it can only be read
WRITTEN = "written "  # In the name of a field that any thread reads without a lock or that has a mutex, where the code changes it
LENT_WAY = "lent "  # In the name of a field that has a mutex, where the code gets a way to it or into it that allows changes
UNWATCHED = "unwatched "  # Before the way to a mutex and the name of a field that this mutex guards, so that the lock of an entity does not
TWOFOLD = "twofold "  # After that mutex, when the lock of the entity protects the field as well: a change needs both, and either is enough to read it
WAY_TO_MUTEX = re.compile(r"\s*(?:this\s*->\s*)?(\w+)((?:\s*(?:\.|->)\s*\w+)*)\s*$")  # Names only: a call or an index may lead to another one the next time
HELD_BY_CALLER = re.compile(r"\bFO_TSA_REQUIRES(_SHARED)?\s*\(((?:[^()]|\([^()]*\))*)\)")  # The mutexes that whoever calls the function holds
HELD_ANYWAY = re.compile(r"\bFO_TSA_ASSERT(_SHARED)?_CAPABILITY\s*\(((?:[^()]|\([^()]*\))*)\)")  # Those that are held after a call, because the function checks that at run time
GUARD_CLASS = re.compile(r"\bFO_TSA_SCOPED_CAPABILITY\b")  # The objects of the class hold a mutex as long as they live
SCRIPT_REGISTRATION = {"asSMethodPtr"}  # Classes that turn the name of a method into bytes for a script engine; it counts as called by anybody then
DEFERRED = re.compile(r"\bFO_DEFERRED\b")
BAN_CLASS = "WorldChangeBan"
RAW_CAST = "raw cast"  # An entity made of a raw pointer or a number, so nothing is known about it
UNRESOLVED = "a template"  # Parent of a call, and source of a member, that only an instance of the template can name
ANY_FIELD = "*"  # A field of a record that its braces do not name
LAST_NAME = re.compile(rb"([A-Za-z_]\w*)\s*(?:<[^()]*>)?\s*$")
# Types that are safe to use from any thread by themselves
MUTEXES = {"mutex", "shared_mutex", "recursive_mutex", "atomic_mutex"}
COUNTED_LINK = "atomic_refcount_nptr"  # An atomic that holds a counted reference and gives another one to any thread
# Static items have no holder and no end, so the lists that name them and their maps are all that tells which ones there are
STATICS = re.compile(r"@S@Static(?:Item\w*|Map\b)")
ATOMICS = {"atomic", COUNTED_LINK}
SYNCHRONIZED_TYPES = MUTEXES | ATOMICS | {"EntityLock"}
ONCE_FOR_ALL = {"once_flag", "condition_variable", "condition_variable_any"}  # Threads meet at these by design
COPY, MOVE, ASSIGN_COPY, ASSIGN_MOVE = "copy", "move", "assign copy", "assign move"
MOTIONS = frozenset({COPY, MOVE, ASSIGN_COPY, ASSIGN_MOVE})  # The ways in which an object may go to another place, or get the parts of another one
EVENT_CLASS = "EntityEventWrapper"
GLOBAL_DATA = "global_data"  # The namespace of the objects that the engine makes before the first thread and frees after the last one
UNARY_NOT = 10
UNARY_STEPS = (1, 2, 3, 4)  # Both increments and both decrements
UNARY_ADDRESS = 5
UNARY_WRITES = (*UNARY_STEPS, UNARY_ADDRESS)  # And the address, through which anything may be written
UNARY_BEHIND = 6
HANDLES = SMART_POINTERS | {"shared_ptr", "weak_ptr"}
BORROWING_HANDLES = {"ptr", "nptr"}
KEEPING_HANDLES = {
    "refcount_ptr", "refcount_nptr", "shared_ptr", "weak_ptr", "unique_ptr", "unique_nptr", "unique_arr_ptr", "unique_del_ptr", "unique_del_nptr", "propagate_const",
}
OWNERS = KEEPING_HANDLES - {"weak_ptr", "propagate_const"}  # As long as one of them lives, so does the object behind it
EXCLUSIVE_HANDLES = {"unique_ptr", "unique_nptr", "unique_arr_ptr"}  # Nobody but the handle leads to the object behind it
SHARED_HANDLES = {"shared_ptr", "weak_ptr"}
COUNTED_HANDLES = SHARED_HANDLES | {"refcount_ptr", "refcount_nptr"}  # Others may keep the object behind them as well
VIEW_CLASSES = {"span", "basic_string_view", "subrange", "ref_view", "reference_wrapper", "initializer_list"}  # They only lead to what somebody else owns
# Classes that own what their pointers lead to, or whose pointers lead to what the whole session keeps
VALUE_CLASSES = {"basic_string", "hstring", "exception", "exception_ptr", "error_code", "thread", "future", "shared_future", "promise"}
THREADS = {"thread", "jthread"}  # A handle that goes, or gets another value, lets its thread run on, so somebody has to join it first
SINGLE_OWNERS = EXCLUSIVE_HANDLES | THREADS | {"unique_del_ptr", "unique_del_nptr", "future", "promise", "move_only_function"}  # They may be moved, but nobody can copy them
CONST_VIEWS = {"basic_string_view", "initializer_list"}  # Through which nobody can change anything
ENTITY_LOCK = "EntityLock"  # A part of its entity that has no mark, because it needs no lock
HOLDER_MARKS = {"provides_cover", "holder_cover"}  # Marks of fields that a destroyed entity has left, or that belong to the entity itself
NULLABLE = HANDLES - {"ptr", "refcount_ptr"} | {"optional", "unique_ptr", "unique_nptr"}
GIVEN_AWAY = {"release_ownership", "release"}  # Their results have the reference of the handle, whose end changes nothing any more
ONE_MORE = SELF_HANDLES | {"from_addref", "hold_ref", "try_hold_ref", "cast", "dyn_cast"}  # Functions of a library that give one more handle of an object that is there
WAYS = BORROWING_HANDLES | VIEW_CLASSES | {"hstring"}  # Classes that are nothing but a way to something, or a name for it
LOOKING = ACCESSORS - {"operator[]"} | {"erase", "extract"}  # Methods of a list that put nothing into it
HANDLE_WRITES = {"operator=", "reset", "swap", "exchange", "release_ownership", "get_pp"}  # All others leave the handle itself as it is
COPYING = {"emplace_back": "push_back", "emplace_front": "push_front", "emplace": "insert"}  # What building an element from another one comes to
BUILDING = {*COPYING, "try_emplace", "insert_or_assign", "emplace_hint"}  # Calls that give their arguments to a constructor of the element
BINARY_MEMBER_POINTERS = (1, 2)
BINARY_OFFSETS = (6, 7)
BINARY_EQUAL, BINARY_UNEQUAL, BINARY_AND, BINARY_OR, BINARY_ASSIGN, BINARY_COMMA = 15, 16, 20, 21, 22, 33
BASE_VISITOR = None  # Type of the function that Clang calls with each base of a class
VISIT_NEXT = 1
BRACKETS = re.compile(rb'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[(){}\[\],]')
SPEECH = re.compile(rb'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|(?<!\w)\'(?:\\.|[^\'\\\n])*\'', re.DOTALL)  # Comments and texts, which are no code
# How functions are called that a library finds by themselves for the classes that it gets: operators, and names in its own style
LIBRARY_STYLE = re.compile(r"(?:^|::)(?:operator\b.*|[a-z]\w*)$")
COROUTINE = re.compile(r"\bco_(?:await|yield|return)\b")
DECLTYPE = re.compile(rb"\bdecltype\s*\(")
WORD = re.compile(rb"\w+")
SEVERAL = "several"  # What a value stands for when that depends on the way that led there
ANYTHING = "?"  # Among the types that a value leads to, or that an object has inside: nothing tells which ones
PLAIN = "0"  # Among them: bytes, and values without pointers and memory of their own, which may be laid over bytes
HEIR = "^"  # Before the name of a class: an object of that class or of one that derives from it
# How far a lock has to reach for something that a field leads to: to a part of what has the field, to an object that only the handle in the field leads to, or
# to one that others may have as well. The lock of an entity reaches to its parts, a mutex also behind an only handle, and neither any further
INSIDE, ALONE, SHARED = 1, 2, 3
READ = 4  # In place of that for a const object: nobody changes it, but what it names has to stay in memory
NO_LOCK, SAME_OBJECT = 0, 0  # A field without a mutex of its own, and the step from an object to the class derived from the known one that it may be of
PLAIN_DATA = "="  # Before the name of a field: numbers, texts, lists and whatever else has no class of the project
LENT = "~"  # Before the name of a field that names an entity and does not keep it in memory; comes after all other names
HIDDEN = "?"  # In place of a class: nothing tells what is there
NO_FIELD = "?"  # Nobody knows what is in a class that no file defines
NO_TYPES: frozenset[str] = frozenset()


def load_clang(library: str | None):
    import clang.cindex as cindex

    global BASE_VISITOR
    BASE_VISITOR = ctypes.CFUNCTYPE(ctypes.c_int, cindex.Cursor, ctypes.c_void_p)

    if not cindex.Config.loaded:
        # The bindings may be newer than the library: only functions both of them have are used here
        cindex.Config.set_compatibility_check(False)

        if library:
            cindex.Config.set_library_file(library)

    lib = cindex.conf.lib
    cursor_kind = ctypes.c_int
    lib.clang_getCursorUnaryOperatorKind.argtypes = [cindex.Cursor]
    lib.clang_getCursorUnaryOperatorKind.restype = cursor_kind
    lib.clang_getCursorBinaryOperatorKind.argtypes = [cindex.Cursor]
    lib.clang_getCursorBinaryOperatorKind.restype = cursor_kind
    lib.clang_getOverriddenCursors.argtypes = [
        cindex.Cursor, ctypes.POINTER(ctypes.POINTER(cindex.Cursor)), ctypes.POINTER(ctypes.c_uint),
    ]
    lib.clang_getOverriddenCursors.restype = None
    lib.clang_disposeOverriddenCursors.argtypes = [ctypes.POINTER(cindex.Cursor)]
    lib.clang_disposeOverriddenCursors.restype = None
    # Older bindings have no method for this function
    lib.clang_visitCXXBaseClasses.argtypes = [cindex.Type, BASE_VISITOR, ctypes.c_void_p]
    lib.clang_visitCXXBaseClasses.restype = ctypes.c_uint
    return cindex


def is_nameless(spelling: str) -> bool:
    """Whether a class has no name of its own, as that of a lambda."""

    return not spelling or "(" in spelling


def is_empty_value(node) -> bool:
    """Whether a value is a null, empty braces or a handle or a container made of nothing else."""

    if node is None:
        return True
    if node[0] == "other":
        return all(map(is_empty_value, node[1]))
    if node[0] == "record":
        return all(is_empty_value(value) for _name, value in node[1])

    return node[0] == "call" and node[2] == node[3] and node[4] is None and all(map(is_empty_value, node[5]))


def add_types(table: dict[str, frozenset[str]], name: str, types: frozenset[str]) -> None:
    """Types of what a name leads to; fields of several classes may be called the same."""

    known = table.get(name, NO_TYPES)

    if not types <= known:
        table[name] = known | types


def open_fields(classes: dict[str, set[tuple[str, int, int]]], key: str, need: int, lock: int) -> set[str]:
    """The fields that nothing protects from whoever goes on from an object under a lock that reaches so far, and those with ``LENT``, which no lock helps; ``NO_FIELD`` stands for a class that no file defines."""

    found, pending, seen = set(), [(key, need, lock)], set()

    while pending:
        way = pending.pop()

        if way in seen:
            continue

        seen.add(way)
        key, need, lock = way
        lock = lock if lock >= need else NO_LOCK

        if key.startswith(LENT):
            found.add(key)
        elif key.startswith(PLAIN_DATA):
            found |= {key.removeprefix(PLAIN_DATA)} if lock == NO_LOCK and need != READ else set()
        elif key not in classes:
            found.add(NO_FIELD)
        else:
            # Only a handle may lead to an object of a class that derives from the known one
            pending.extend((other, need if need == READ else step or need, max(lock, own)) for other, step, own in classes[key] if step or need > INSIDE)

    return found


class Shape(NamedTuple):
    """One step into a type; other types stand there under their names."""

    names: frozenset[str]  # What a pointer to such an object may be looking for
    parts: tuple[str, ...] = ()  # What the object has inside, by value or through a handle that keeps it in memory
    ways: tuple[str, ...] = ()  # What it only leads to
    hints: tuple[str, ...] = ()  # What an iterator, or another class of a library, leads to if it leads anywhere
    is_apart: bool = False  # Data of an entity: whoever goes on from there has to ask for its lock
    is_plain: bool = False  # Nothing but its parts keeps it from being laid over bytes
    is_shared: bool = False  # A handle that counts: others may have the object behind it too, so nobody may put a way into data there
    owner: str = ""  # For a class with fields, whose code it is


@dataclass(frozen=True)
class Instance:
    """A template instance whose body is being read, with the range of the template in its file."""

    suffix: str
    file: str
    start: int
    end: int

    def contains(self, location) -> bool:
        return location.file is not None and location.file.name == self.file and self.start <= location.offset < self.end


class Extractor:
    """Walks the functions of one unit that live in the audited roots."""

    def __init__(self, cindex, request: dict) -> None:
        self.ci = cindex
        self.kinds = cindex.CursorKind
        self.request = request
        self.roots = [(self._key(root), display) for root, display in request["roots"]]
        self.neutral_roots = [self._key(root) for root in request["neutral_roots"]]
        self.functions: dict[str, dict] = {}
        self.lambdas: dict[str, dict] = {}
        self.closures: dict[str, set[str]] = {}  # Call operators of lambdas; all lambdas of one macro call share theirs
        self.overrides: set[tuple[str, str]] = set()
        self.called_by_libraries: set[str] = set()  # Methods that override one of a library, which may call them
        self.declarations: dict[str, list[dict]] = {}
        self.callees: dict[str, dict] = {}
        self.quiet_variables: set[str] = set()
        self.exposed: set[str] = set()  # Variables with function objects that somebody may change through a pointer or another name
        self.addressed: set[str] = set()  # Variables whose address something has, so that they may change without a word about them
        self.fixed: set[str] = set()  # Variables and fields of classes whose entities keep one holder for life
        self.snapshots: set[str] = set()  # Variables with a copy of data that concerns nobody else
        self.loners: set[str] = set()  # Handles of objects with such data, through which nobody learns of anybody else
        self.near: dict[str, tuple[str, ...]] = {}  # Variables with the lists in which their entity has others of the same holder
        self.lineages: dict[str, tuple[str, ...]] = {}  # Variables, and ``list[]`` for what a list has, with the class of the entity and all entity classes that it derives from
        self.taken: set[str] = set()  # Functions named outside a call, so that somebody may call them through a pointer
        self.bindings: dict[str, str] = {}  # Names of a structured binding and what each of them holds
        self.captures: dict[str, tuple] = {}
        self.borrowed: set[str] = set()  # Variables and fields that stand for an object from elsewhere: references, raw pointers and statics
        self.references: set[str] = set()  # Those of the variables that are another name of the object itself
        self.iterators: set[str] = set()  # Variables that are iterators or views of a library, or have some inside
        self.loose_variables: set[tuple[str, int, str]] = set()  # Variables that outlive every call and name entities with nothing to protect them
        self.handles: set[str] = set()  # Variables that lead to an object through a smart pointer
        self.nullable: set[str] = set()  # Variables whose type allows no object at all
        self.stray_lambdas: set[tuple[str, int]] = set()  # Lambdas outside every function, which nobody reads
        self.unread: set[tuple[str, int, str]] = set()  # Places that the trees do not show as they are, with what stands there
        self.opaque_fields: set[tuple[str, int, str]] = set()  # Fields of entities whose type does not tell, as far as this file knows it, which entities it leads to
        self.clear_fields: set[tuple[str, int, str]] = set()  # Those whose type tells it
        # Fields of entities, and entities with bases of other classes, with a class or a plain value that somebody finds there, how far a lock has to reach for it and how far one does
        self.open_ways: set[tuple[str, int, str, str, int, int]] = set()
        self.open_classes: dict[str, set[tuple[str, int, int]]] = {}  # The same for the classes that this file defines, by their keys; one with a rule of its own has no such ways
        self.outside: set[tuple[str, int, str]] = set()  # Functions that code outside every body calls, or that a loop calls in silence
        self.heirs: dict[str, tuple[str, ...]] = {}  # Classes whose objects are built by constructors of these base classes
        self.borrowers: set[str] = set()  # Variables that name an entity, or several, without a counted reference
        # Fields of kept objects that lead to an entity, or to a part of one, without a counter and without the mark of a holder rule. The first
        # flag tells that the field is one handle and the trees show all it gets, the second that its object can be neither copied nor moved
        self.unheld_fields: set[tuple[str, int, str, bool, bool]] = set()
        self.links: dict[str, tuple[str, ...]] = {}  # Fields that are links, with the class of the entity they name and all that it derives from
        self.homes: dict[str, set[tuple[str, ...]]] = {}  # Classes of the project with the objects that have theirs, each by the names of its class and bases
        self.trusted_classes: set[tuple[str, int, str, str, str]] = set()  # Those whose header and source arrange something for the proofs, with the assumption and the print
        self.static_lists: set[str] = set()  # Classes of the lists with static items that an object or a lasting variable keeps, by their Clang names
        self.loose_classes: set[str] = set()  # Those with an object that is copied and moved together with a variable, a field, a list or a lambda, or that no tree would show to be copied
        self.passing: set[tuple[str, int, str]] = set()  # Calls of methods, by place and method, on objects that no lock protects and that end nevertheless
        self.engine_classes: set[str] = set()  # Engines and the entity classes they derive from: a value of any other class is no engine
        self.views: dict[str, frozenset[str]] = {}  # Variables that lead to something which they neither own nor count, entities apart, with the types of that
        self.view_fields: dict[str, frozenset[str]] = {}  # Fields that do so
        self.contents: dict[str, frozenset[str]] = {}  # Those of the variables that are objects of their own, with the types of all that they have inside
        self.outlets: dict[str, frozenset[str]] = {}  # Variables and fields that lead to something that may be a view itself, with the types that this one leads to
        self.targets: dict[str, frozenset[str]] = {}  # What these lead to in one step; for a list of such ways the name ends with ``[]``
        self.renames: set[str] = set()  # Variables that are names of something else, so that a new value goes there
        self.lasting: set[str] = set()  # Views that outlive every call
        self.kept_lists: set[str] = set()  # Variables that do and have a list, a text or a handle inside which may let go of its content
        self.insides: dict[tuple[str, str], frozenset[str]] = {}  # Fields with data of entities, by name and key, and the types of all that they have inside
        self._written: set[int] = set()  # Members that the code changes, among those that any thread reads and those with a mutex
        self._lent: set[int] = set()  # Members with a mutex to which the code gets a way that allows changes
        self._behind: set[int] = set()  # Pointers of a const object that the code changes something behind
        self._referents: dict[str, str] = {}  # Local references with the variable that each of them is another name of
        self._copies: list[tuple[int, int, tuple[bool, frozenset[str]]]] = []  # The lambdas around the code at hand, with the variables that they have copies of
        self._parts: list[tuple[str, str]] = []  # Local references, pointers and iterators that are alive, with the variable that each of them leads to or into
        self._changed_later: set[str] = set()  # Variables into which a lambda puts entities
        self._naming_types: dict[str, bool] = {}
        self._bound: set[str] = set()  # Names of structured bindings that are parts of something else
        self._unevaluated: dict[str, list[tuple[int, int]]] = {}
        self._templates_at: dict[tuple[str, int], str] = {}  # Templates by their place: Clang gives no name to one inside an instance
        self._settled_fields: dict[str, str] = {}
        self._motions: dict[str, frozenset[str]] = {}
        self._borrowed_fields: dict[int, bool] = {}
        self._result = None  # Type of the result of the function at hand
        self._built = None  # Class whose constructor is at hand
        self._owner = None  # Class whose method is at hand
        self._instances: tuple[Instance, ...] = ()  # Template instances around the code at hand, the outermost first
        self._pending: list[tuple] = []  # Instances that a call reached and nobody has read yet
        self._open_calls = 0
        self._namesakes: dict[str, list[int]] = {}  # Variables, and lambdas, that have one place in the source
        self._bases: dict[str, list] = {}
        self._scope_allowed = False  # Whether the value at hand is the lock scope that a local variable opens
        self._declared: set[str] = set()  # Variables with a declaration of their own, which no capture is
        self._entity_classes: dict[str, bool] = {}
        self._engine_classes: dict[str, bool] = {}
        self._storage_classes: dict[str, bool] = {}
        self._storage_instances: list = []  # Instances of templates among them
        self._sharing_types: dict[str, bool] = {}  # Whether a value leads to data of entities through a handle that others may have as well
        self._storage_views: dict[str, bool] = {}
        self._typed: dict[str, object] = {}  # Types by their names
        self._shapes: dict[str, Shape] = {PLAIN: Shape(frozenset({ANYTHING}), is_plain=True)}  # A pointer to bytes may be looking for any object
        self._insides: dict[str, frozenset[str]] = {}
        self._ways: dict[str, tuple[frozenset[str], frozenset[str]]] = {}
        self._steps: dict[str, frozenset[str]] = {}
        self._far_steps: dict[frozenset[str], frozenset[str]] = {}
        self._freeing: dict[str, bool] = {}  # Types by whether they are classes with a destructor of their own
        self._endings: dict[str, frozenset[str]] = {}
        self._outlets: dict[str, frozenset[str]] = {}
        self._remembered: set[str] = set()  # Variables whose types have been looked at
        self._guarded_fields: dict[str, str] = {}
        self._open_data: dict[str, bool] = {}
        self._own_locks: dict[str, str] = {}  # Fields, and variables that outlive every call, with the way to the mutex that guards each of them
        self._outer_variables: dict[str, object] = {}  # Variables outside of every class by their names
        self._fixed_types: dict[str, bool] = {}
        self._fixed_classes: dict[str, bool] = {}
        self._keeping_types: dict[tuple[str, bool], bool] = {}
        self._roomy_types: dict[str, bool] = {}
        self._destructors: dict[str, tuple] = {}
        self._callable_classes: dict[str, bool] = {}
        self._own_copies: dict[str, bool] = {}  # Classes by whether the project has written their copying
        self._classes_inside: dict[str, frozenset[str]] = {}
        self._built_classes: dict[str, bool] = {}  # Classes by whether braces call a constructor of theirs
        self._conversions: dict[str, list] = {}  # Classes with the functions that turn their objects into something else
        self._near_types: dict[str, tuple[str, ...]] = {}
        self._lineage_types: dict[str, tuple[str, ...]] = {}
        self._element_types: dict[str, tuple[str, ...]] = {}
        self._borrowing_types: dict[str, bool] = {}
        self._lending_types: dict[str, dict[str, object]] = {}
        self._naming_fields: dict[str, tuple[tuple[str, ...], tuple[str, ...]]] = {}
        self._listing_types: dict[str, bool] = {}
        self._function_types: dict[str, bool] = {}  # Types by whether a function object may be in them or behind them
        self._kinds_of_types: dict[str, str] = {}
        self._paths: dict[str, tuple[str, str]] = {}
        self._texts: dict[str, list[str]] = {}
        self._bytes: dict[str, bytes] = {}
        self._code: dict[str, bytes] = {}  # The same without comments and texts
        self._function_kinds = {
            self.kinds.CXX_METHOD, self.kinds.FUNCTION_DECL, self.kinds.CONSTRUCTOR, self.kinds.DESTRUCTOR,
            self.kinds.FUNCTION_TEMPLATE, self.kinds.CONVERSION_FUNCTION,
        }
        self._method_kinds = (self.kinds.CXX_METHOD, self.kinds.CONVERSION_FUNCTION)
        self._class_kinds = {
            self.kinds.CLASS_DECL, self.kinds.STRUCT_DECL, self.kinds.CLASS_TEMPLATE,
            self.kinds.CLASS_TEMPLATE_PARTIAL_SPECIALIZATION,
        }
        self._arrays = (cindex.TypeKind.CONSTANTARRAY, cindex.TypeKind.INCOMPLETEARRAY)
        self._bodies = (self.kinds.COMPOUND_STMT, self.kinds.CXX_TRY_STMT)
        self._braces = (self.kinds.INIT_LIST_EXPR, self.kinds.CXX_PAREN_LIST_INIT_EXPR)
        self._casts = {
            self.kinds.CXX_REINTERPRET_CAST_EXPR, self.kinds.CXX_STATIC_CAST_EXPR, self.kinds.CSTYLE_CAST_EXPR, self.kinds.CXX_FUNCTIONAL_CAST_EXPR,
        }

    @staticmethod
    def _key(path: str) -> str:
        return Path(path).as_posix().lower() if sys.platform == "win32" else Path(path).as_posix()

    # Files and names

    def place(self, cursor) -> tuple[str, str]:
        """Display path and owner of a location: 'audited', 'neutral' (Essentials) or 'external'."""

        file = cursor.location.file
        name = file.name if file is not None else ""
        found = self._paths.get(name)

        if found is None:
            path = Path(name).resolve() if name else Path()
            key = self._key(str(path))
            found = ("", "external")

            for root, display in self.roots:
                if key == root or key.startswith(root + "/"):
                    relative = path.as_posix()[len(root):].lstrip("/")
                    neutral = any(key.startswith(item + "/") for item in self.neutral_roots)
                    found = (display + "/" + relative if relative else display, "neutral" if neutral else "audited")
                    break

            self._paths[name] = found

        return found

    def give_up(self, cursor, what: str) -> None:
        """Remember a place that the trees do not show as it is, so that no proof looks complete without it."""

        path, owner = self.place(cursor)

        if owner == "audited":
            self.unread.add((path, cursor.extent.start.line or cursor.location.line, what))

    def namesake(self, name: str, cursor) -> str:
        """The name with a number for all but the first of those that share one place: a macro call has one for all that is in it, a pack for all it stands for."""

        known = self._namesakes.setdefault(name, [])

        if cursor.hash not in known:
            known.append(cursor.hash)

        number = known.index(cursor.hash)
        return f"{name}#{number}" if number else name

    def variable(self, cursor) -> str:
        # A static member is declared in its class and defined outside of it, and has one name for both
        cursor = cursor.canonical if cursor.kind == self.kinds.VAR_DECL and cursor.canonical is not None else cursor
        location = cursor.location
        name = self.namesake(f"{cursor.spelling}@{location.line}:{location.column}{self.suffix_at(location)}", cursor)

        if "no_scripts" in self.annotations(cursor):
            self.quiet_variables.add(name)
        if self.has_fixed_holder(cursor.type):
            self.fixed.add(name)
        # The names of a structured binding have the types of the parts that they stand for
        if cursor.kind in (self.kinds.VAR_DECL, self.kinds.PARM_DECL) and self.is_snapshot(cursor.type):
            self.snapshots.add(name)
        elif cursor.kind in (self.kinds.VAR_DECL, self.kinds.PARM_DECL) and self.leads_to_loner(cursor.type):
            self.loners.add(name)
        if self.lists_behind(cursor.type):
            self.near[name] = self.lists_behind(cursor.type)
        if self.lineage_behind(cursor.type):
            self.lineages[name] = self.lineage_behind(cursor.type)
        elif self.lineage_of_elements(cursor.type):
            self.lineages[name + "[]"] = self.lineage_of_elements(cursor.type)
        if self.borrows_entity(cursor.type):
            self.borrowers.add(name)
        if name not in self._remembered:
            self._remembered.add(name)
            self.remember_ways(name, cursor.type, self.views)

            if cursor.type.get_canonical().kind in (self.ci.TypeKind.LVALUEREFERENCE, self.ci.TypeKind.RVALUEREFERENCE):
                self.renames.add(name)
            elif name in self.views:
                self.contents[name] = self.insides_of(cursor.type)
            if name in self.views and self.outlives_calls(cursor):
                self.lasting.add(name)
            if self.may_let_go(cursor):
                self.kept_lists.add(name)
            if not self.is_alias(cursor.type.get_canonical()) and self.has_iterator(cursor.type):
                self.iterators.add(name)

        return name

    def remember_ways(self, name: str, value_type, views: dict[str, frozenset[str]], *, is_name: bool = False) -> None:
        """What a variable or a field leads to, and what the things lead to that are there; a name for a part of something is a way to that part."""

        if self.is_object(value_type):
            return

        key = self.type_key(value_type)

        if is_name:
            key = f"{key} &"
            self._shapes.setdefault(key, Shape(frozenset({key}), ways=self._way_to(value_type)))

        add_types(views, name, self._led_to(key)[0])

        if self._outlet(key):
            add_types(self.outlets, name, self._outlet(key))
            add_types(self.targets, name if self._next(key) else f"{name}[]", self._targets(key))

    def suffix_at(self, location) -> str:
        """What sets a name inside a template instance apart from the same name in other instances."""

        return next((item.suffix for item in reversed(self._instances) if item.contains(location)), "")

    def has_fixed_holder(self, value_type) -> bool:
        """Whether a handle, or a list of handles, leads to a class whose entities keep one holder for life."""

        value_type = value_type.get_canonical()
        key = value_type.spelling

        if key not in self._fixed_types:
            type_kinds = self.ci.TypeKind

            while value_type.kind in (type_kinds.LVALUEREFERENCE, type_kinds.RVALUEREFERENCE, type_kinds.POINTER):
                value_type = value_type.get_pointee()

            arguments = [value_type.get_template_argument_type(index) for index in range(max(value_type.get_num_template_arguments(), 0))]
            self._fixed_types[key] = self.is_fixed_class(value_type.get_declaration()) or (
                self.type_kind(value_type) in ("entity", "list") and any(self.has_fixed_holder(item) for item in arguments)
            )

        return self._fixed_types[key]

    def is_fixed_class(self, declaration) -> bool:
        """Whether an entity of a class keeps one holder for life: the class or one of its bases carries the mark."""

        usr = self.key_of(declaration)

        if usr not in self._fixed_classes:
            definition = self.definition_of(declaration)
            self._fixed_classes[usr] = definition is not None and (
                "fixed_holder" in self.annotations(definition) or any(self.is_fixed_class(base.get_declaration()) for base in self.bases_of(declaration))
            )

        return self._fixed_classes[usr]

    def keeps_entities(self, value_type, *, by_name: bool = True) -> bool:
        """Whether a value may lead to an entity: it is a handle or has one in its parts, or nothing is known about the type; ``by_name`` counts classes that other files define."""

        key = (value_type.get_canonical().spelling, by_name)

        if key not in self._keeping_types:
            pending, seen = [value_type.get_canonical()], set()
            found = False

            while pending and not found:
                item = pending.pop()

                if item.spelling in seen:
                    continue

                seen.add(item.spelling)
                known = self._keeping_types.get((item.spelling, by_name))
                parts = self.parts_of(item, by_name=by_name) if known is None else None if known else []
                found = parts is None
                pending.extend(part.get_canonical() for part in parts or ())

            # Without an entity in the whole there is none in its parts
            self._keeping_types.update({key: True} if found else {(spelling, by_name): False for spelling in seen})

        return self._keeping_types[key]

    def has_room(self, value_type) -> bool:
        """Whether an object may have an entity inside, or in something that it leads to, also where only its own methods get at it."""

        key = value_type.get_canonical().spelling

        if key not in self._roomy_types:
            pending, seen = [value_type.get_canonical()], set()
            found = self.keeps_entities(value_type)

            while pending and not found:
                item = pending.pop()

                if item.spelling in seen:
                    continue

                seen.add(item.spelling)
                known = self._roomy_types.get(item.spelling)
                found = self._roomy_types[item.spelling] if known is not None else self.keeps_entities(item)
                target = self.lent_object(item) if known is None else None
                pending.extend(part.get_canonical() for part in ((target,) if target is not None else self.kept_parts(item) if known is None else ()))

            self._roomy_types.update({key: True} if found else dict.fromkeys(seen, False))

        return self._roomy_types[key]

    def is_hollow(self, value_type) -> bool:
        """Whether nothing in a value leads to an entity or to anything of somebody else: numbers, texts and records of them."""

        return not (self.has_room(value_type) or self.is_view(value_type) or self.has_functions(value_type))

    def borrows_entity(self, value_type) -> bool:
        """Whether a value leads to an entity through a pointer that does not keep the entity in memory."""

        key = value_type.get_canonical().spelling

        if key not in self._borrowing_types:
            pending, seen = [value_type.get_canonical()], set()
            found = False

            while pending and not found:
                item = pending.pop()

                if item.spelling in seen:
                    continue

                seen.add(item.spelling)
                known = self._borrowing_types.get(item.spelling)

                if known is None:
                    target = self.borrowed_target(item)
                    found = target is not None and self.is_entity_class(target)
                    pending.extend(part.get_canonical() for part in (self.kept_parts(item) if target is None else ()))
                else:
                    found = known

            self._borrowing_types.update({key: True} if found else dict.fromkeys(seen, False))

        return self._borrowing_types[key]

    def lent_to_caller(self, value_type) -> str:
        """Whether a result leads to one entity, a part of one or a static item that it does not keep in memory, or to several."""

        return "" if not self.lent_places(value_type) else "one" if self.borrowed_target(value_type) is not None else "several"

    def borrowed_target(self, value_type):
        """The class that a pointer, a reference or a handle without a counter leads to."""

        if self.is_alias(value_type):
            return value_type.get_pointee().get_canonical().get_declaration()
        if value_type.get_declaration().spelling in BORROWING_HANDLES and value_type.get_num_template_arguments() > 0:
            return value_type.get_template_argument_type(0).get_canonical().get_declaration()

        return None

    def lent_places(self, value_type) -> dict[str, object]:
        """The fields in a value that lead to an entity or to a part of one and do not keep it in memory, by their names; no name for the value itself."""

        key = value_type.get_canonical().spelling

        if key not in self._lending_types:
            found, pending, seen = self._lending_types.setdefault(key, {}), [(None, value_type)], set()

            while pending:
                field, item = pending.pop()
                name, item = self.field_name(field) if field is not None else "", item.get_canonical()

                if (name, item.spelling) in seen:
                    continue

                seen.add((name, item.spelling))
                target = self.lent_object(item)

                if target is None:
                    pending.extend((inner or field, part) for inner, part in self.kept_fields(item))
                elif self.is_of_entity(target) or self.names_entities(target) or "" in self.lent_places(target):
                    found[name] = field

        return self._lending_types[key]

    def lent_object(self, value_type):
        """What a pointer, a reference, a handle without a counter or a view leads to; nothing for any other value."""

        is_view = value_type.get_declaration().spelling in VIEW_CLASSES
        return value_type.get_template_argument_type(0) if is_view else self.behind(value_type) if self.borrowed_target(value_type) is not None else None

    def is_of_entity(self, value_type) -> bool:
        declaration = value_type.get_canonical().get_declaration()
        return self.is_part(value_type) or self.is_entity_class(declaration) or self.may_be_released(declaration)

    def may_be_released(self, declaration) -> bool:
        """Whether an entity that never ends is one of a class whose others do: nothing keeps such a one for the whole session, unlike prototypes and engines."""

        if declaration.kind not in self._class_kinds or not self._derives_from_session_class(declaration):
            return False

        bases = [base.get_declaration() for base in self.bases_of(declaration)]
        return any(len(self.lineage(base)) > 1 or self.may_be_released(base) for base in bases)

    def is_passing(self, item) -> bool:
        """Whether an object, without one that whose method is at hand, ends although no lock protects it; a conversion to a base hides its class."""

        if item is None:
            return self._owner is not None and self.may_be_released(self._owner)

        inner = self.whole_of(item) if self.is_around(item) else None
        return self.may_be_released(self.behind(item.type).get_canonical().get_declaration()) or (inner is not None and self.is_passing(inner))

    def is_part(self, value_type) -> bool:
        """Whether an object is one of those that an entity consists of."""

        declaration = value_type.get_canonical().get_declaration()
        return declaration.kind in self._class_kinds and (declaration.spelling == ENTITY_LOCK or self.is_storage_class(declaration))

    def field_name(self, field) -> str:
        return f"{self.owner_of(field).spelling}::{field.spelling}"

    def kept_parts(self, value_type) -> list:
        return [part for _field, part in self.kept_fields(value_type)]

    def kept_fields(self, value_type) -> list[tuple]:
        """Types of what a value has in itself, each with its field, if any; entities, their storage, the engine and function objects answer for themselves."""

        type_kinds = self.ci.TypeKind

        if value_type.kind in (type_kinds.CONSTANTARRAY, type_kinds.INCOMPLETEARRAY):
            return [(None, value_type.element_type)]

        declaration = value_type.get_declaration()

        if declaration.kind not in (*self._class_kinds, self.kinds.UNION_DECL) or declaration.spelling in FUNCTION_OBJECTS:
            return []
        if self.is_entity_class(declaration) or self.is_storage_class(declaration) or self.locks_itself(declaration):
            return []

        definition = self.definition_of(declaration)

        # The arguments of any other class may name types that it only gets in calls, but its fields tell what it has
        if definition is None or declaration.spelling in KEEPING_HANDLES | CONTAINERS | SYNCHRONIZED_TYPES or self.place(definition)[1] == "external":
            return [(None, item) for item in self.arguments_of(value_type)]

        # A union without a name is no field of its own
        fields = [(field if field.spelling else None, field.type) for field in self.fields_of(declaration) if not self.has_holder_rule(field)]
        return [*fields, *((None, base) for base in self.bases_of(declaration))]

    def has_holder_rule(self, field) -> bool:
        return bool(self.annotations(field) & HOLDER_MARKS)

    def parts_of(self, value_type, *, by_name: bool = True) -> list | None:
        """Types that a type is made of, or nothing where it is an entity or unknown; without ``by_name`` a class that another file defines has no parts."""

        type_kinds = self.ci.TypeKind

        while value_type.kind in (type_kinds.LVALUEREFERENCE, type_kinds.RVALUEREFERENCE, type_kinds.POINTER):
            value_type = value_type.get_pointee()

        declaration = value_type.get_declaration()

        if value_type.kind == type_kinds.FUNCTIONPROTO:
            return [value_type.get_result()]
        if value_type.kind in (type_kinds.CONSTANTARRAY, type_kinds.INCOMPLETEARRAY):
            return [value_type.element_type]
        if declaration.kind not in self._class_kinds:
            return None if value_type.kind in (type_kinds.UNEXPOSED, type_kinds.AUTO, type_kinds.INVALID) else []
        if self.locks_itself(declaration):
            return []
        if self.is_entity_class(declaration):
            return None
        if self.is_storage_class(declaration):
            return []

        definition = self.definition_of(declaration)
        parts = self.arguments_of(value_type)

        if definition is None:
            return parts or (None if by_name or not self.is_judged_class(declaration) else [])
        if is_nameless(declaration.spelling):
            # What a lambda has captured is not visible in its type
            return None

        # The fields of a class belong to its methods, but anybody may take a record of the project to pieces
        if declaration.kind == self.kinds.STRUCT_DECL and self.place(definition)[1] == "audited":
            parts.extend(field.type for field in self.fields_of(declaration))
            parts.extend(self.bases_of(declaration))

        return parts

    def definition_of(self, declaration):
        """The definition of a class; that of its template for an instance which nothing has needed as a whole."""

        definition = declaration.get_definition()

        if definition is None and declaration.kind in self._class_kinds:
            template = self.template_of(declaration)
            definition = template.get_definition() if template is not None else None

        return definition

    def key_of(self, declaration) -> str:
        """The key of a class or a field in every table; an instance with a class-type argument has no name in Clang, so its type stands for it."""

        usr = declaration.get_usr()

        if usr:
            return usr
        if declaration.kind == self.kinds.FIELD_DECL:
            return f"{self.key_of(self.owner_of(declaration))}@FI@{declaration.spelling}"

        return f"@of@{declaration.type.get_canonical().spelling}" if declaration.kind in self._class_kinds else ""

    def bases_of(self, declaration) -> list:
        """Types of the direct bases of a class; Clang does not show those of an instance among its children."""

        usr = self.key_of(declaration)

        if usr not in self._bases:
            definition = self.definition_of(declaration)
            found: list = []

            def remember(base, _data) -> int:
                base._tu = declaration._tu
                found.append(base)
                return VISIT_NEXT

            if definition is not None and definition.kind in (self.kinds.CLASS_DECL, self.kinds.STRUCT_DECL):
                self.ci.conf.lib.clang_visitCXXBaseClasses(definition.type, BASE_VISITOR(remember), None)
            elif definition is not None:
                found.extend(child for child in definition.get_children() if child.kind == self.kinds.CXX_BASE_SPECIFIER)

            self._bases[usr] = [base.type.get_canonical() for base in found]

        return self._bases[usr]

    def members_of(self, definition) -> list:
        """What the body of a class declares; an instance shows only its marks, so its template speaks for it."""

        children = list(definition.get_children())
        template = self.template_of(definition) if definition.kind in (self.kinds.CLASS_DECL, self.kinds.STRUCT_DECL) else None

        if template is None or any(child.kind.is_declaration() for child in children):
            return children

        template = template.get_definition()
        return list(template.get_children()) if template is not None else children

    def fields_of(self, declaration) -> list:
        """The fields of a class itself, with the types that they have in this very instance."""

        definition = self.definition_of(declaration)

        if definition is None:
            return []
        if definition.kind in (self.kinds.CLASS_DECL, self.kinds.STRUCT_DECL):
            return list(definition.type.get_canonical().get_fields())

        return [child for child in definition.get_children() if child.kind == self.kinds.FIELD_DECL]

    def owner_of(self, member):
        """The class that a member belongs to; whatever is in a class or a union without a name belongs to the one around it."""

        owner = member.semantic_parent

        while owner is not None and owner.kind in (*self._class_kinds, self.kinds.UNION_DECL) and owner.is_anonymous():
            owner = owner.semantic_parent

        return owner

    def arguments_of(self, value_type) -> list:
        """Types among the arguments of a template and of the classes around it: an iterator belongs to its container."""

        count = max(value_type.get_num_template_arguments(), 0)

        # After the value itself a strong type has only its tags
        count = min(count, 1) if value_type.get_declaration().spelling == "strong_type" else count
        result = [value_type.get_template_argument_type(index) for index in range(count)]
        outer = value_type.get_declaration().semantic_parent

        if outer is not None and outer.kind in self._class_kinds:
            result.extend(self.arguments_of(outer.type.get_canonical()))

        return [item for item in result if item.kind != self.ci.TypeKind.INVALID]

    def lists_behind(self, value_type) -> tuple[str, ...]:
        """The lists of neighbours of the entity that a handle, a pointer or a reference leads to."""

        value_type = value_type.get_canonical()
        key = value_type.spelling

        if key not in self._near_types:
            self._near_types[key] = self.lists_of_neighbours(self.class_behind(value_type))

        return self._near_types[key]

    def lineage_behind(self, value_type) -> tuple[str, ...]:
        """The class of the entity that a handle, a pointer or a reference leads to, and all entity classes that it derives from."""

        value_type = value_type.get_canonical()
        key = value_type.spelling

        if key not in self._lineage_types:
            self._lineage_types[key] = self.lineage(self.class_behind(value_type))

        return self._lineage_types[key]

    def lineage_of_elements(self, value_type) -> tuple[str, ...]:
        """The same for the entities of a list, when its type tells one class for all of them."""

        value_type = value_type.get_canonical()
        key = value_type.spelling

        if key not in self._element_types:
            while self.is_alias(value_type):
                value_type = value_type.get_pointee()

            count = value_type.get_num_template_arguments() if value_type.get_declaration().spelling in CONTAINERS else 0
            arguments = [value_type.get_template_argument_type(index) for index in range(max(count, 0))]
            found = {self.lineage_behind(item) or self.lineage_of_elements(item) for item in arguments if self.type_kind(item) in ("entity", "list")}
            self._element_types[key] = found.pop() if len(found) == 1 else ()

        return self._element_types[key]

    def class_behind(self, value_type):
        while self.is_alias(value_type):
            value_type = value_type.get_pointee()

        if value_type.get_declaration().spelling in SMART_POINTERS and value_type.get_num_template_arguments() > 0:
            value_type = value_type.get_template_argument_type(0).get_canonical()

        return value_type.get_declaration()

    def lineage(self, declaration) -> tuple[str, ...]:
        if declaration.kind not in self._class_kinds or not self.is_entity_class(declaration) or self.definition_of(declaration) is None:
            return ()

        return (declaration.spelling, *dict.fromkeys(name for base in self.bases_of(declaration) for name in self.lineage(base.get_declaration())))

    def lists_of_neighbours(self, declaration) -> tuple[str, ...]:
        """Fields of a class and of its bases that name other entities with the same holder."""

        return self.naming_fields(declaration)[0]

    def naming_fields(self, declaration) -> tuple[tuple[str, ...], tuple[str, ...]]:
        """Fields of a class and of its bases that name neighbours, and those that name whom its entity covers."""

        definition = self.definition_of(declaration) if declaration.kind in self._class_kinds else None

        if definition is None:
            return (), ()

        usr = self.key_of(declaration)

        if usr not in self._naming_fields:
            near, own = [], []

            for base in self.bases_of(declaration):
                inherited = self.naming_fields(base.get_declaration())
                near.extend(inherited[0])
                own.extend(inherited[1])
            for child in self.fields_of(declaration):
                marks, name = self.annotations(child), f"{definition.spelling}::{child.spelling}"

                if "holder_cover" in marks and not self.names_one_entity(child):
                    near.append(name)
                elif "provides_cover" in marks and "any_thread" not in marks:
                    own.append(name)

            self._naming_fields[usr] = tuple(near), tuple(own)

        return self._naming_fields[usr]

    def names_one_entity(self, field) -> bool:
        return self.is_linked(field) or self.type_kind(field.type) == "entity"

    @staticmethod
    def is_linked(field) -> bool:
        return field.type.get_canonical().get_declaration().spelling in ATOMICS

    def annotations(self, cursor) -> set[str]:
        return {
            child.spelling[len(ANNOTATION_PREFIX):]
            for child in cursor.get_children()
            if child.kind == self.kinds.ANNOTATE_ATTR and child.spelling.startswith(ANNOTATION_PREFIX)
        }

    @staticmethod
    def trust_in(marks: set[str]) -> tuple[str, str] | None:
        """The assumption that the marks of a function or a class say it arranges, with the print of its text."""

        found = next((item for item in sorted(marks) if item.startswith(TRUSTED_PREFIX)), None)
        return tuple(found.removeprefix(TRUSTED_PREFIX).partition(":")[::2]) if found is not None else None

    def text(self, function, body) -> str:
        start = function.extent.start if function.extent.start.file is not None else function.location
        return "\n".join(self.lines(function.location.file.name)[start.line - 1:body.extent.end.line])

    def header(self, function, body) -> str:
        """Source before the body of a function, with all that stands before it in its line: some marks are nothing for the compiler."""

        start = function.extent.start if function.extent.start.file is not None else function.location
        source = self.source(function.location.file.name)
        return source[source.rfind(b"\n", 0, start.offset) + 1:body.extent.start.offset].decode("utf-8", "replace")

    def lines(self, name: str) -> list[str]:
        if name not in self._texts:
            self._texts[name] = Path(name).read_text(encoding="utf-8-sig", errors="replace").split("\n")

        return self._texts[name]

    # Types

    def is_entity_class(self, declaration) -> bool:
        """Whether a class derives from Entity and no class on the way is marked as living for the whole session."""

        usr = self.key_of(declaration)

        if usr in self._entity_classes:
            return self._entity_classes[usr]

        self._entity_classes[usr] = False
        result = self.is_entity_root(declaration) or any(self.is_entity_class(base.get_declaration()) for base in self.bases_of(declaration))
        self._entity_classes[usr] = result and not self._derives_from_session_class(declaration)
        return self._entity_classes[usr]

    def is_entity_root(self, declaration) -> bool:
        return declaration.spelling == "Entity" and declaration.semantic_parent.kind in (self.kinds.NAMESPACE, self.kinds.TRANSLATION_UNIT)

    def derives_from_entity(self, declaration) -> bool:
        """Whether a class is one of entities, also when it is never destroyed."""

        return self.is_entity_root(declaration) or any(self.derives_from_entity(base.get_declaration()) for base in self.bases_of(declaration))

    def _derives_from_session_class(self, declaration) -> bool:
        definition = self.definition_of(declaration)

        if definition is None:
            return False

        return "never_destroyed" in self.annotations(definition) or any(self._derives_from_session_class(base.get_declaration()) for base in self.bases_of(declaration))

    def locks_itself(self, declaration) -> bool:
        """Whether a class derives from the engine, whose own lock protects its properties and the entities it holds."""

        usr = self.key_of(declaration)

        if usr not in self._engine_classes:
            self._engine_classes[usr] = False
            definition = self.definition_of(declaration)

            if definition is not None:
                bases = [base.get_declaration() for base in self.bases_of(declaration)]
                self._engine_classes[usr] = "locks_itself" in self.annotations(definition) or any(self.locks_itself(item) for item in bases)

                if self._engine_classes[usr]:
                    self.engine_classes.update((definition.spelling, *(name for item in bases for name in self.lineage(item))))

        return self._engine_classes[usr]

    def is_storage_class(self, declaration) -> bool:
        """Whether the lock of an entity protects the fields of a class: the class or one of its bases carries the mark."""

        usr = self.key_of(declaration)

        if usr not in self._storage_classes:
            self._storage_classes[usr] = False
            definition = self.definition_of(declaration)

            if definition is not None:
                is_storage = "entity_storage" in self.annotations(definition) or any(self.is_storage_class(base.get_declaration()) for base in self.bases_of(declaration))
                self._storage_classes[usr] = is_storage and not self._derives_from_session_class(declaration)

            if self._storage_classes[usr] and not self.is_template(declaration) and self.template_of(declaration) is not None:
                self._storage_instances.append(declaration)

        return self._storage_classes[usr]

    def is_storage_view(self, declaration) -> bool:
        """Whether an object of a storage class only refers to the data of an entity, like the property accessors do."""

        usr = self.key_of(declaration)

        if usr not in self._storage_views:
            self._storage_views[usr] = False
            fields = [field.type.get_canonical() for field in self.fields_of(declaration)]
            bases = [base.get_declaration() for base in self.bases_of(declaration)]
            self._storage_views[usr] = any(self.is_storage_view(base) for base in bases) or (len(fields) == 1 and self.type_kind(fields[0]) == "storage")

        return self._storage_views[usr]

    def ways_of(self, value_type) -> frozenset[str]:
        """Types of what a value leads to and neither owns nor counts, so that it may have changed or gone when somebody uses the value.

        An entity, the engine and an object of the whole session are no such things: the proofs of locks and lives follow them by themselves.
        """

        return NO_TYPES if self.is_object(value_type) else self._led_to(self.type_key(value_type))[0]

    def is_view(self, value_type) -> bool:
        return bool(self.ways_of(value_type))

    def outlet_of(self, value_type) -> frozenset[str]:
        """The same for the things that a value leads to, in a list for those that its elements lead to: others may have them too, and go along the ways that are put there."""

        return NO_TYPES if self.is_object(value_type) else self._outlet(self.type_key(value_type))

    def reach_of(self, value_type) -> frozenset[str]:
        """Types of all that somebody finds who goes along a value."""

        return self._led_to(self.type_key(value_type))[1]

    def insides_of(self, value_type) -> frozenset[str]:
        """Types of an object and of all that it has inside."""

        return self._inside(self.type_key(value_type))

    def _led_to(self, key: str) -> tuple[frozenset[str], frozenset[str]]:
        """The names of what a value of a type leads to, directly or by way of something else, and the types of what all that has inside."""

        if key not in self._ways:
            pending, seen, found = [key], set(), set()

            while pending:
                item = pending.pop()

                if item in seen or self.shape(item).is_apart:
                    continue

                seen.add(item)
                shape = self.shape(item)
                ways = (*shape.ways, *shape.hints) if shape.ways or (shape.hints and any(self.shape(part).ways for part in self._inside(item))) else ()
                found.update(ways)
                pending.extend((*(() if shape.is_shared else shape.parts), *ways))

            self._ways[key] = self._wanted(found), NO_TYPES.union(*map(self._inside, found))

        return self._ways[key]

    def steps_of(self, value_type) -> frozenset[str]:
        """Types of what a value leads to in one step, by itself or by something that it has inside."""

        key = self.type_key(value_type)

        if key not in self._steps:
            pending, seen, found = [key], set(), set(self.static_item(value_type))

            while pending:
                item = pending.pop()

                if item in seen or self.shape(item).is_apart:
                    continue

                seen.add(item)
                shape = self.shape(item)

                if self.owns_all(item) or (item in self._typed and self._typed[item].get_declaration().spelling in SYNCHRONIZED_TYPES):
                    # An atomic pointer leads to something else, and a guard to the mutex that it holds
                    given = self.arguments_of(self._typed[item])
                    pending.extend(map(self.type_key, given))
                    found.update(self.type_key(part) for part in given if part.get_canonical().get_declaration().spelling in SYNCHRONIZED_TYPES)
                    continue

                found.update(shape.ways, shape.hints if shape.ways or any(self.shape(part).ways for part in self._inside(item)) else ())
                pending.extend(() if shape.is_shared else shape.parts)

            self._steps[key] = frozenset(found)

        return self._steps[key]

    def far_steps(self, ways: frozenset[str]) -> frozenset[str]:
        """The same ways, and those of all that somebody finds who goes on along them."""

        if ways not in self._far_steps:
            pending, found = [*ways], set()

            while pending:
                item = pending.pop()

                if item not in found:
                    found.add(item)
                    pending.extend(self.steps_of(self._typed[item]) if item in self._typed else ())

            self._far_steps[ways] = frozenset(found)

        return self._far_steps[ways]

    def may_free(self, key: str) -> bool:
        """Whether a class has a destructor of its own, which may free what its pointers lead to."""

        if key not in self._freeing:
            declaration = self._typed[key].get_declaration() if self.shape(key).owner else None
            source = self.definition_of(self.template_of(declaration) or declaration) if declaration is not None else None
            self._freeing[key] = source is not None and any(child.kind == self.kinds.DESTRUCTOR and not child.is_default_method() for child in source.get_children())

        return self._freeing[key]

    def owns_all(self, key: str) -> bool:
        """Whether a class of a library frees what its pointers lead to; one of the project may be a guard, which only leads to its mutex."""

        return self.shape(key).owner == "external" and self.may_free(key)

    def static_item(self, value_type) -> frozenset[str]:
        """The type of a static item that a value is or leads to: its handles keep it, although the proofs of lives take it for an object of the session."""

        target = self.behind(self.without_reference(value_type))
        return frozenset({self.type_key(target)}) if self.may_be_released(target.get_canonical().get_declaration()) else NO_TYPES

    def _ended_with(self, key: str) -> frozenset[str]:
        """Types of all that may end together with an object: an heir may have anything inside, and a destructor may free anything."""

        if key not in self._endings:
            inside = NO_TYPES.union(*map(self._inside, (key, *(self._kept_behind(self._typed[key]) if key in self._typed else ()))))
            self._endings[key] = inside | {ANYTHING} if any(map(self.may_free, inside)) else inside

        return self._endings[key]

    def may_lead_into(self, ways: frozenset[str], things: frozenset[str]) -> bool:
        """Whether a way to one of these types may lead to one of these things; nobody looks for bytes but in bytes and in a text."""

        if not ways or not things:
            return False

        wanted = self._wanted(ways - {PLAIN})
        is_text = PLAIN in ways and any(item == PLAIN or (item in self._typed and self._typed[item].get_declaration().spelling == "basic_string") for item in things)
        return is_text or ANYTHING in wanted | things or not wanted.isdisjoint({*things, *(HEIR + item for item in things)})

    def _wanted(self, keys) -> frozenset[str]:
        """What a way to objects of these types may be looking for."""

        return NO_TYPES.union(*(self.shape(item).names for item in keys), *({PLAIN} for item in keys if self._is_plain(item)))

    def _next(self, key: str) -> tuple[str, ...]:
        """The types of what a value leads to in one step, and may not have for itself."""

        shape = self.shape(key)
        # A class that nobody reads does not tell which of its fields a method goes along
        hidden = shape.parts if shape.owner not in ("", "audited") else ()
        return (*shape.ways, *(shape.hints if shape.hints and self._led_to(key)[0] else ()), *(shape.parts if shape.is_shared else ()), *(way for part in hidden for way in self._next(part)))

    def _elements(self, key: str) -> tuple[str, ...]:
        """The types of the parts that have no names of their own; a field tells by itself where it leads."""

        shape = self.shape(key)
        return () if shape.is_shared or shape.owner else shape.parts

    def _outlet(self, key: str) -> frozenset[str]:
        if key not in self._outlets:
            pending, seen, found = [key], set(), set()

            while pending:
                item = pending.pop()

                if item in seen:
                    continue

                seen.add(item)
                ways = self._next(item)
                found.update(*(self._led_to(way)[0] for way in ways))
                pending.extend((*ways, *self._elements(item)))

                # An object of a class derived from the known one may lead anywhere
                if any(way == ANYTHING or (way in self._typed and not self.shape(way).is_apart and self.is_polymorphic(self._typed[way].get_declaration())) for way in ways):
                    found.add(ANYTHING)

            self._outlets[key] = frozenset(found)

        return self._outlets[key]

    def _targets(self, key: str) -> frozenset[str]:
        ways = self._next(key)
        return self._wanted(ways) if ways else NO_TYPES.union(*map(self._targets, self._elements(key)))

    def _is_plain(self, key: str) -> bool:
        """Whether bytes may hold such an object: values that are saved and sent have no pointers."""

        return all(self.shape(item).is_plain for item in self._inside(key))

    def _inside(self, key: str) -> frozenset[str]:
        if key not in self._insides:
            pending, seen = [key], set()

            while pending:
                item = pending.pop()

                if item not in seen:
                    seen.add(item)
                    pending.extend(self.shape(item).parts)

            self._insides[key] = frozenset(seen)

        return self._insides[key]

    def type_key(self, value_type) -> str:
        """The name of a type without the word that forbids to change such an object."""

        canonical = value_type.get_canonical()
        name = canonical.spelling

        if canonical.is_const_qualified():
            name = name.removesuffix("const").rstrip() if self.is_alias(canonical) else name.removeprefix("const ")

        self._typed.setdefault(name, canonical)
        return name

    def shape(self, key: str) -> Shape:
        if key not in self._shapes:
            self._shapes[key] = self._shape_of(key, self._typed[key]) if key in self._typed else Shape(frozenset({key}))

        return self._shapes[key]

    def _shape_of(self, key: str, value_type) -> Shape:
        declaration, arguments = value_type.get_declaration(), self.arguments_of(value_type)
        name, own = declaration.spelling, frozenset({key})

        if self.is_alias(value_type) or (name in BORROWING_HANDLES and arguments):
            return Shape(own, ways=self._way_to(self.behind(value_type)))
        if value_type.kind in (self.ci.TypeKind.CONSTANTARRAY, self.ci.TypeKind.INCOMPLETEARRAY):
            return Shape(own, self._element(value_type.element_type), is_plain=True)
        if declaration.kind == self.kinds.UNION_DECL:
            return Shape(own, tuple(self.type_key(field.type) for field in self.fields_of(declaration)), is_plain=True)
        if declaration.kind not in self._class_kinds:
            return Shape(own, is_plain=True)
        if is_nameless(name) or self.is_followed(declaration) or name in FUNCTION_OBJECTS | LOCK_SCOPES | SYNCHRONIZED_TYPES | VALUE_CLASSES:
            return Shape(own)
        if name in KEEPING_HANDLES:
            return Shape(own, self._kept_behind(arguments[0]) if arguments else (ANYTHING,), is_shared=name in COUNTED_HANDLES)
        if name == "basic_string_view":
            return Shape(own, ways=(PLAIN,))
        if name in VIEW_CLASSES and name != "subrange":
            return Shape(own, ways=self._way_to(arguments[0]) if arguments else (ANYTHING,))
        if name in CONTAINERS:
            kept = [item for item in arguments if "alloc" not in item.get_canonical().get_declaration().spelling.lower()]
            # A pair in a map is a part that no argument of the map names
            names = own.union(*map(self._names_of, kept)) if name == "pair" else own
            return Shape(names, tuple(part for item in kept for part in self._element(item)), is_plain=name in PLAIN_CONTAINERS)
        if self.is_opaque(declaration):
            return Shape(own)
        if declaration.get_definition() is None:
            return Shape(own, (ANYTHING,), (ANYTHING,))

        parts = (*(field.type for field in self.fields_of(declaration)), *self.bases_of(declaration))
        owner = self.place(declaration)[1]
        hints = tuple(self._named_in(value_type)) if owner == "external" else ()
        is_data = self.is_storage_class(declaration)
        return Shape(self._names_of(value_type), tuple(map(self.type_key, parts)), (), hints, is_data, not is_data and not self.has_virtual_methods(declaration), owner=owner)

    def _names_of(self, value_type) -> frozenset[str]:
        """What a pointer to an object may be looking for: the object, or one that somebody knows as an object of one of its bases."""

        declaration, names = value_type.get_canonical().get_declaration(), {self.type_key(value_type)}
        pending = [*self.bases_of(declaration)] if declaration.kind in self._class_kinds else []

        while pending:
            base = pending.pop()
            names.add(HEIR + self.type_key(base))
            pending.extend(self.bases_of(base.get_declaration()))

        return frozenset(names)

    def _named_in(self, value_type) -> Iterator[str]:
        """Types among the arguments of a class of a library, and among theirs."""

        for item in self.arguments_of(value_type):
            canonical = item.get_canonical()

            if not self.is_alias(canonical):
                yield from self._way_to(canonical)
                yield from self._named_in(canonical)

    def _element(self, value_type) -> tuple[str, ...]:
        is_nothing = value_type.get_canonical().kind == self.ci.TypeKind.VOID
        return (ANYTHING,) if is_nothing else (PLAIN,) if self._is_raw(value_type) else (self.type_key(value_type),)

    def _kept_behind(self, value_type) -> tuple[str, ...]:
        """What a handle keeps in memory: an object of the class, or of an heir, which has more inside than the class tells."""

        declaration = value_type.get_canonical().get_declaration()

        if self.is_followed(declaration):
            return ()
        if self._is_raw(value_type):
            return self._element(value_type)

        key = self.type_key(value_type)
        return (key, HEIR + key, *((ANYTHING,) if self.is_polymorphic(declaration) else ()))

    def _way_to(self, value_type) -> tuple[str, ...]:
        canonical = value_type.get_canonical()
        declaration = canonical.get_declaration()

        if canonical.kind in (self.ci.TypeKind.FUNCTIONPROTO, self.ci.TypeKind.FUNCTIONNOPROTO) or self.is_followed(declaration) or self.is_opaque(declaration):
            return ()

        return self._element(canonical)

    def _is_raw(self, value_type) -> bool:
        """Whether something is plain memory, where an object of another type may be."""

        canonical, kinds = value_type.get_canonical(), self.ci.TypeKind
        return canonical.kind in (kinds.VOID, kinds.CHAR_U, kinds.UCHAR, kinds.CHAR_S, kinds.SCHAR) or canonical.get_declaration().spelling == "byte"

    def is_hidden_object(self, given, result) -> bool:
        """Whether a way to bytes becomes one to an object that no bytes hold, so that its type tells nothing about where it leads."""

        source, target = self.behind(given).get_canonical(), self.behind(result).get_canonical()

        if not self._is_raw(source) or source.kind == self.ci.TypeKind.VOID or target.get_declaration().kind not in self._class_kinds:
            return False

        return not self._is_plain(self.type_key(target))

    def hidden_object(self, items: list, result) -> tuple:
        """The bytes of such an object, with a word on what becomes of them; it is harmless as long as they belong to no entity."""

        return ("other", items, self.type_key(self.behind(result)))

    def is_opaque(self, declaration) -> bool:
        """Whether only a foreign library knows what a class is, so that no object of it is a part of an entity."""

        return declaration.kind in self._class_kinds and self.definition_of(declaration) is None and self.place(declaration)[1] == "external"

    def is_polymorphic(self, declaration) -> bool:
        """Whether a class, or one of its bases, has a virtual method and may have heirs."""

        if declaration.kind not in self._class_kinds or self.definition_of(declaration) is None:
            return False

        # An instance does not show its methods, its template does
        source = self.definition_of(self.template_of(declaration) or declaration)
        children = list(source.get_children()) if source is not None else []
        is_open = not any(child.kind == self.kinds.CXX_FINAL_ATTR for child in children)
        return is_open and self.has_virtual_methods(declaration)

    def has_virtual_methods(self, declaration) -> bool:
        source = self.definition_of(self.template_of(declaration) or declaration)
        methods = (self.kinds.CXX_METHOD, self.kinds.DESTRUCTOR)
        return any(child.kind in methods and child.is_virtual_method() for child in (source.get_children() if source is not None else ())) or any(
            self.has_virtual_methods(base.get_declaration()) for base in self.bases_of(declaration)
        )

    def is_followed(self, declaration) -> bool:
        """Whether an object is an entity, an engine or one of the whole session."""

        return declaration.kind in self._class_kinds and (self.is_entity_class(declaration) or self.locks_itself(declaration) or self._derives_from_session_class(declaration))

    def object_kind(self, value_type) -> str:
        """``type_kind`` of a variable or a result: an own copy of the data is nobody else's."""

        kind = self.type_kind(value_type)
        declaration = value_type.get_canonical().get_declaration()

        if kind == "storage" and self.is_storage_class(declaration) and not self.is_storage_view(declaration):
            return ""

        return kind

    def guarded_field(self, field) -> str:
        """``Class::field`` when nothing but the lock of the entity makes the field safe to use, else an empty string.

        A const function may write a mutable field, so its name says that reading alone is no excuse for a shared lock.
        The engine has fields of many kinds, and the mark of a storage class tells which of them its lock protects.
        """

        if field is None or field.kind != self.kinds.FIELD_DECL:
            return ""

        usr = self.key_of(field)

        if usr not in self._guarded_fields:
            owner = self.owner_of(field)
            is_data = self.is_storage_class(owner) or (self.locks_itself(owner) and "entity_storage" in self.annotations(field))
            safe = not is_data or self.is_safe_field(field)
            self._guarded_fields[usr] = "" if safe else f"{MUTABLE if field.is_mutable_field() else ''}{owner.spelling}::{field.spelling}"

        return self._guarded_fields[usr]

    def is_safe_field(self, field) -> bool:
        """Whether a field needs no lock of the object it is in: nothing changes it, or it has protection of its own."""

        canonical = field.type.get_canonical()
        declaration = canonical.get_declaration()
        return (
            (canonical.is_const_qualified() and not self.unsettled_parts(canonical)) or "any_thread" in self.annotations(field)
            or self.innermost(canonical).get_declaration().spelling in SYNCHRONIZED_TYPES
            or self.is_storage_class(declaration) or self.has_own_lock(field)
        )

    def motions(self, value_type) -> frozenset[str]:
        """How an object of a type may go to another place, or get the parts of another object: by a constructor or an assignment that copies or moves."""

        kinds, item = self.ci.TypeKind, self.innermost(value_type)
        declaration, known = item.get_declaration(), item.get_declaration().spelling

        if item.kind in (kinds.LVALUEREFERENCE, kinds.RVALUEREFERENCE):
            return MOTIONS - {ASSIGN_COPY, ASSIGN_MOVE}
        if known in SYNCHRONIZED_TYPES | ONCE_FOR_ALL:
            return frozenset()

        found = MOTIONS

        if known in SINGLE_OWNERS:
            found = MOTIONS - {COPY, ASSIGN_COPY}
        elif known in CONTAINERS:
            parts = frozenset.intersection(MOTIONS, *map(self.motions, self.arguments_of(item)))
            # A container with memory of its own hands that over and leaves its elements where they are
            found = parts if known in PLAIN_CONTAINERS else parts | {MOVE, ASSIGN_MOVE}
        elif self.is_judged_class(declaration):
            found = self.motions_of(declaration)

        return found if not item.is_const_qualified() else MOTIONS - {ASSIGN_COPY, ASSIGN_MOVE} if COPY in found else frozenset()

    def motions_of(self, declaration) -> frozenset[str]:
        """The same for a class of the project: what it says itself, and what the compiler adds as far as every part allows it."""

        key, kinds = self.key_of(declaration), self.kinds

        if key in self._motions or self.definition_of(declaration) is None:
            return self._motions.get(key, MOTIONS)

        self._motions[key] = MOTIONS
        members = self.members_of(self.definition_of(declaration))
        makers = [child for child in members if child.kind == kinds.CONSTRUCTOR]
        givers = [child for child in members if child.kind == kinds.CXX_METHOD and child.spelling == "operator="]
        told = {
            COPY: [child for child in makers if child.is_copy_constructor()], MOVE: [child for child in makers if child.is_move_constructor()],
            ASSIGN_COPY: [child for child in givers if child.is_copy_assignment_operator_method()], ASSIGN_MOVE: [child for child in givers if child.is_move_assignment_operator_method()],
        }
        parts = frozenset.intersection(MOTIONS, *map(self.motions, [*(field.type for field in self.fields_of(declaration)), *self.bases_of(declaration)]))
        is_moving = bool(told[MOVE] or told[ASSIGN_MOVE])
        is_silent = not (is_moving or told[COPY] or told[ASSIGN_COPY] or any(child.kind == kinds.DESTRUCTOR for child in members))
        found = set()

        for way, methods in told.items():
            is_implied = is_silent if way in (MOVE, ASSIGN_MOVE) else not is_moving

            if any(not child.is_deleted_method() and (way in parts or not child.is_default_method()) for child in methods) or (not methods and is_implied and way in parts):
                found.add(way)

        # Whoever wants to move an object that says nothing about that copies it
        found |= {move for move, copy in ((MOVE, COPY), (ASSIGN_MOVE, ASSIGN_COPY)) if not told[move] and copy in found}
        self._motions[key] = frozenset(found)
        return self._motions[key]

    def is_own_class(self, declaration) -> bool:
        """Whether a class of the project is neither an entity, data of one, a lock, the engine nor an object of the whole session."""

        definition = self.definition_of(declaration) if declaration.kind in self._class_kinds else None

        if definition is None or self.place(definition)[1] != "audited" or declaration.spelling in SYNCHRONIZED_TYPES:
            return False

        return not (self.is_entity_class(declaration) or self.is_storage_class(declaration) or self.locks_itself(declaration) or self._derives_from_session_class(declaration))

    def open_data(self, declaration) -> bool:
        """Whether a field of a class of the project, or of whatever its object leads to, needs a lock while nothing tells which one, as far as this file knows them."""

        key = self.class_key(declaration)

        if key not in self._open_data:
            found = open_fields(self.open_classes, key, INSIDE, NO_LOCK)
            self._open_data[key] = any(field != NO_FIELD and not field.startswith(LENT) for field in found)

        return self._open_data[key]

    def class_key(self, declaration, name: str = "") -> str:
        """The key of a class of the project in ``open_classes``, after a look at its fields where this file knows them; one without a name belongs to the field ``name``."""

        # An instance that nothing here has needed as a whole is no more than its template tells
        template = self.template_of(declaration) if declaration.get_definition() is None else None
        declaration = declaration if template is None else template
        key = f"{self.key_of(declaration)}{name}"

        if key in self.open_classes or declaration.get_definition() is None:
            return key

        ways, is_apart = self.open_classes.setdefault(key, set()), self.has_own_rule(declaration)
        pattern = self.template_of(declaration)

        # Who only knows the name of an instance does not know whether that is a specialization
        if pattern is not None and self.first_place(pattern) != self.first_place(declaration):
            self.open_classes.setdefault(self.class_key(pattern), set()).add((key, INSIDE, NO_LOCK))

        for field in self.fields_of(declaration) if not is_apart else ():
            place, lock = name or ("" if is_nameless(field.spelling) else self.field_name(field)), ALONE if self.has_own_lock(field) else NO_LOCK
            found = self.ways_along(field.type, place, is_fixed="any_thread" in self.annotations(field))
            ways |= {(f"{LENT}{self.field_name(field)}" if way == LENT else way, need, lock) for way, need in found if way != LENT or not self.has_holder_rule(field)}
        for base in self.bases_of(declaration):
            parent = base.get_declaration()
            ways |= {(*way, NO_LOCK) for way in (self.ways_along(base, is_fixed=True) if not is_apart else ())}

            if self.has_unknown_heirs(parent) and not any(part in self.place(declaration)[0] for part in OUTSIDE):
                # The rule of a class is none for those who only know its base
                way = f"{PLAIN_DATA}{declaration.spelling} as a {parent.spelling}" if is_apart else key

                for item in (parent, self.template_of(parent) or parent):
                    self.open_classes.setdefault(self.class_key(item), set()).add((way, SAME_OBJECT, NO_LOCK))

        return key

    def has_unknown_heirs(self, declaration) -> bool:
        """Whether an object behind a handle of a class may be of one that derives from it, which nobody sees there; a class with a mutex is made for several threads, and so are its heirs."""

        return self.is_judged_class(declaration) and self.is_polymorphic(declaration) and not (self.has_own_rule(declaration) or self.has_mutex(declaration))

    def ways_along(self, value_type, name: str = "", *, is_fixed: bool = False) -> set[tuple[str, int]]:
        """What somebody finds who goes along a value: classes of the project, and plain data by the name of the field that leads there, each with how far a lock has to reach for it.

        Entities, their storage, engines, locks and objects of the whole session have rules of their own.
        """

        kinds, found, pending, seen = self.ci.TypeKind, set(), [(value_type, INSIDE, is_fixed)], set()

        while pending:
            item, need, is_fixed = pending.pop()
            item = item.get_canonical()
            declaration = item.get_declaration()
            known, step = declaration.spelling, (item.spelling, need, is_fixed)

            if step in seen or self.has_own_rule(declaration):
                continue

            seen.add(step)
            is_fixed = is_fixed or need == READ or item.is_const_qualified() or item.kind in (kinds.LVALUEREFERENCE, kinds.RVALUEREFERENCE)

            if item.kind in self._arrays:
                pending.append((item.element_type, need, is_fixed))
                continue
            if self.is_judged_class(declaration):
                found.add((self.class_key(declaration, name if is_nameless(known) else ""), need))
                # What the arguments of an instance lead to is known only here, wherever its template is
                pending.extend((part, need, True) for part in (self.arguments_of(item) if declaration.get_definition() is None else ()))
                continue
            if known == "any":
                found.add((HIDDEN, need))
            if not is_fixed and known not in (*ATOMICS, "array"):
                # What nobody but a handle leads to is as safe as the handle, unless a template does not tell what that is
                found.add((f"{PLAIN_DATA}{name or self.plain_name(item)}", INSIDE if need == ALONE and item.kind != kinds.UNEXPOSED else need))

            is_view = known in VIEW_CLASSES - CONST_VIEWS
            target = item.get_template_argument_type(0) if is_view and item.get_num_template_arguments() > 0 else self.behind(item)

            if name and self.lent_object(item) is not None and (self.is_of_entity(target) or self.type_kind(target) in ("entity", "list")):
                found.add((LENT, need))
            if target == item:
                pending.extend((part, need, is_fixed or known in ATOMICS) for part in (self.arguments_of(item) if known not in FUNCTION_OBJECTS else ()))
            elif target.get_canonical().kind == kinds.VOID and not target.get_canonical().is_const_qualified():
                found.add((f"{PLAIN_DATA}{name}" if name else HIDDEN, max(need, SHARED)))
            elif target.get_canonical().kind not in (kinds.FUNCTIONPROTO, kinds.FUNCTIONNOPROTO):
                step = READ if target.get_canonical().is_const_qualified() else ALONE if known in EXCLUSIVE_HANDLES else SHARED
                pending.append((target, max(need, step), False))

        return found

    def plain_name(self, value_type) -> str:
        """What to call a value of a type that is no class of the project."""

        name = "pointer" if self.is_alias(value_type) else value_type.get_declaration().spelling or value_type.spelling
        return f"a plain {'value' if is_nameless(name) else name}"

    def is_judged_class(self, declaration) -> bool:
        """Whether something is a class or a union that the project defines, or declares and defines in another file."""

        if declaration.kind not in (*self._class_kinds, self.kinds.UNION_DECL) or declaration.spelling in HANDLES | KEEPING_HANDLES | CONTAINERS:
            return False

        definition = self.definition_of(declaration)
        return self.place(definition if definition is not None else declaration)[1] == "audited"

    def has_own_rule(self, declaration) -> bool:
        """Whether an object needs no lock of its owner: it is an entity, data of one, an engine, one of the whole session or a lock itself."""

        return self.is_followed(declaration) or self.is_storage_class(declaration) or declaration.spelling in SYNCHRONIZED_TYPES - ATOMICS

    def has_mutex(self, declaration) -> bool:
        """Whether a class is made for several threads: it has a mutex, itself or in a base."""

        fields = {field.type.get_canonical().get_declaration().spelling for field in self.fields_of(declaration)}
        return bool(fields & MUTEXES) or any(self.has_mutex(base.get_declaration()) for base in self.bases_of(declaration))

    def unsettled_parts(self, value_type, *, is_shared: bool = False) -> set[str]:
        """What in an object needs a lock, by the names of its fields and an empty one for the rest: somebody may change it, there or behind a handle, and it has no protection of its own.

        What a field of an entity leads to has rules of its own once it is constant there; what all threads share has to be constant to the bottom.
        """

        kinds, found, pending, seen = self.ci.TypeKind, set(), [(value_type, False, False, "")], set()

        while pending:
            outer, is_const, is_behind, name = pending.pop()
            item = self.innermost(outer)
            declaration, known = item.get_declaration(), item.get_declaration().spelling
            is_reference = item.kind in (kinds.LVALUEREFERENCE, kinds.RVALUEREFERENCE)

            # An atomic protects its own value and nothing that this leads to
            is_const = is_const or known in ATOMICS or item.is_const_qualified() or outer.get_canonical().is_const_qualified()
            is_apart = known in SYNCHRONIZED_TYPES - ATOMICS | ONCE_FOR_ALL or self.is_storage_class(declaration) or ((is_const or is_behind) and self.is_followed(declaration))
            step = (item.spelling, is_const, is_behind, name)

            if is_apart or step in seen or (is_const and is_behind and not is_shared) or item.kind in (kinds.FUNCTIONPROTO, kinds.FUNCTIONNOPROTO):
                continue

            seen.add(step)
            is_view = known in VIEW_CLASSES - CONST_VIEWS and item.get_num_template_arguments() > 0
            target = item.get_template_argument_type(0) if is_view else self.behind(item)

            if self.is_judged_class(declaration) and self.is_defined(declaration) and not (is_behind and self.has_unknown_heirs(declaration)):
                pending.extend(
                    (field.type, is_settled or (is_const and not field.is_mutable_field()), False, name or ("" if is_nameless(field.spelling) else field.spelling))
                    for field, is_settled in self.open_fields(declaration, is_shared=is_shared)
                )
            elif self.is_judged_class(declaration) or not (is_const or is_reference):
                found.add(name)
            elif target != item:
                pending.append((target, False, True, name))
            elif declaration.kind in self._class_kinds and known not in FUNCTION_OBJECTS | VALUE_CLASSES:
                pending.extend((part, True, False, name) for part in self.arguments_of(item))

        return found

    def open_fields(self, declaration, *, is_shared: bool) -> Iterator[tuple]:
        """The fields of a class, and of all that it derives from, that have no mutex, each with whether its mark for any thread keeps its value as it is.

        The proofs follow such a field of an entity by themselves, but nobody looks at what it leads to in data that all threads share.
        """

        for field in self.fields_of(declaration):
            is_settled = "any_thread" in self.annotations(field)

            if not self.has_own_lock(field) and (is_shared or not is_settled):
                yield field, is_settled

        for base in self.bases_of(declaration):
            yield from self.open_fields(base.get_declaration(), is_shared=is_shared)

    def settled_field(self, field) -> str:
        """``Class::field`` when any thread may read the field without a lock, since nothing changes it once others know the object."""

        if field is None or field.kind != self.kinds.FIELD_DECL:
            return ""

        usr = self.key_of(field)

        if usr not in self._settled_fields:
            settled = "any_thread" in self.annotations(field) and not field.type.get_canonical().is_const_qualified()
            self._settled_fields[usr] = f"{self.owner_of(field).spelling}::{field.spelling}" if settled else ""

        return self._settled_fields[usr]

    def twofold_field(self, field) -> str:
        """``Class::field`` when the lock of the entity protects a field as well as its mutex: whoever changes it holds both."""

        is_twofold = self.has_own_lock(field) and "entity_storage" in self.annotations(field) and self.is_storage_class(self.owner_of(field))
        return f"{self.owner_of(field).spelling}::{field.spelling}" if is_twofold else ""

    def member_at(self, cursor):
        """What a member expression names; Clang leaves that to the instances of a template, although the class of the object may be plain to see."""

        base = next(iter(self.children(cursor)), None) if cursor.referenced is None else None
        name = self.open_name(cursor) if base is not None else ""
        return cursor.referenced if base is None else next((field for field in self.fields_of(self.behind(base.type).get_canonical().get_declaration()) if field.spelling == name), None)

    def settled_members(self, cursor) -> list:
        """The uses of such fields that a value may be, or may be a part of."""

        kinds = self.kinds
        parts = (kinds.MEMBER_REF_EXPR, kinds.PAREN_EXPR, kinds.UNEXPOSED_EXPR, kinds.ARRAY_SUBSCRIPT_EXPR, kinds.INIT_LIST_EXPR, kinds.CONDITIONAL_OPERATOR)

        if cursor is not None and cursor.kind == kinds.CALL_EXPR and cursor.spelling in ("operator->", "operator*", "get") and self.children(cursor):
            # What only one handle leads to is a part of the field with the handle
            handle = self.children(cursor)[0]
            handle = handle if cursor.spelling != "get" else next(iter(self.children(handle)), None)
            is_exclusive = handle is not None and handle.type.get_canonical().get_declaration().spelling in EXCLUSIVE_HANDLES
            return [member for member in self.settled_members(handle) if self.own_lock(self.named_by(member))] if is_exclusive else []
        if cursor is not None and cursor.kind == kinds.DECL_REF_EXPR and self.own_lock(cursor.referenced):
            return [cursor]
        if cursor is None or cursor.kind not in parts:
            return []
        if cursor.kind == kinds.MEMBER_REF_EXPR and (self.settled_field(self.member_at(cursor)) or self.own_lock(self.member_at(cursor))):
            return [cursor]

        children = self.children(cursor)
        return [member for child in (children[1:] if cursor.kind == kinds.CONDITIONAL_OPERATOR else children[:1]) for member in self.settled_members(child)]

    def named_by(self, cursor):
        """The field or the variable that an expression names."""

        return self.member_at(cursor) if cursor.kind == self.kinds.MEMBER_REF_EXPR else cursor.referenced

    def mark_written(self, cursor, *, is_lent: bool = False) -> None:
        """Remember a change of what a value may be, or that the code gets a way to it and may change it at any time."""

        for member in self.settled_members(cursor):
            field = self.named_by(member)

            # The lock of an entity tells whether others know its data yet; nobody can be asked about any other object
            if self.own_lock(field):
                (self._lent if is_lent else self._written).add(member.hash)
            elif self.is_storage_class(self.owner_of(field)):
                self._written.add(member.hash)
            elif not self.is_being_built(member):
                self.give_up(member, f"a change of {self.settled_field(field)}, which any thread reads without a lock")

        self.mark_behind(cursor)

    def mark_bound(self, value_type, items: list) -> None:
        """Whoever has a reference to something that may be changed through it may do so at any time."""

        for item in items if self.is_writable_reference(value_type) else ():
            self.mark_written(item, is_lent=True)

    def judge_way(self, value_type, cursor, *, is_named: bool = False, is_leaving: bool = False) -> None:
        """A way into an object stays longer than the statement that finds it, and so has to do whatever keeps the object.

        *is_named* tells that a reference gets a name here, with which a new object goes on living, and *is_leaving* that the way leaves the function.
        """

        if cursor is not None and self.steps_of(value_type):
            self.judge_source(cursor, [(cursor, self.is_reference(value_type), is_named)], is_leaving)

    def judge_gifts(self, cursor, function, name: str, created) -> None:
        """The same for what a library makes of its arguments, and for what it puts into a list or into a variable of the caller."""

        is_writer = self.changes_object(function, name, "") and name not in LOOKING
        given = self.handed(cursor, created) if self.place(function)[1] != "audited" and (created is not None or is_writer or name == "swap") else []
        filled = created

        if created is None and given:
            whole = self.without_reference(given[0][1])
            whole = whole.get_pointee().get_canonical() if is_writer and self.is_alias(whole) else whole
            filled = whole if not is_writer or whole.get_declaration().spelling in CONTAINERS | SYNCHRONIZED_TYPES else None
            given = self.handed(cursor, filled)[1:]
        if filled is not None and name == "operator=" and any(map(self.is_reference, self.arguments_of(filled))):
            # References in a pair or a tuple get copies of the other side, as a new variable would
            for value, _type, _is_shown in given:
                self.judge_way(value.type, value)
        elif filled is not None:
            self.judge_source(cursor, [(value, is_inside, False) for value, is_inside in self.leading(self.steps_of(filled), given)])

    def judge_source(self, cursor, pending: list[tuple], is_leaving: bool = False, is_far: bool = False) -> None:
        """Go back from a value to all that its ways may come from, and report an object there that has no name and ends with the statement.

        Every expression comes with whether the value is a way to what it stands for, and not a copy of that, which only has the ways that are in it.
        A second look, *is_far*, asks for all that may end with an object that only a handle keeps, and whether what a function gives leads on to it.
        """

        kinds, start = self.kinds, [*pending]

        while pending:
            item, is_place, is_named = pending.pop()
            kind, items, canonical = item.kind, self.children(item), item.type.get_canonical()
            operator = self.ci.conf.lib.clang_getCursorUnaryOperatorKind(item) if kind == kinds.UNARY_OPERATOR else None

            if kind == kinds.LAMBDA_EXPR or not (is_place or self.steps_of(canonical)):
                continue
            if kind == kinds.DECL_REF_EXPR and is_place and is_leaving and self.ends_here(item.referenced) and (not is_far or self.is_owner(item.type)):
                self.give_up(cursor, f"a way into {item.spelling}, which ends with the function")
                return
            if kind == kinds.CALL_EXPR or (kind in self._braces and self.is_new_object(item)):
                result, is_more = self.result_of(item), self.is_one_more(item)

                if result is None or (item.spelling in GIVEN_AWAY and self.place(item.referenced)[1] != "audited"):
                    continue

                is_new = not self.is_reference(result)

                if is_new and is_place and not is_named and not is_more and (not is_far or self.is_owner(result)):
                    self.give_up(cursor, f"a way into an object that only the unnamed result of {self.called_name(item)}() keeps")
                    return

                ways = frozenset(self._way_to(self.behind(result))) if is_more and is_place else self.steps_of(result)
                is_open = is_far and self.leads_on(result)
                # The bytes that a call gives may be those of any object
                ways = (self.far_steps(ways) if is_far else ways) | ({ANYTHING} if is_open and PLAIN in ways else NO_TYPES)
                found = self.leading(ways, self.used_by(item, result, is_more and is_place), is_open)
                # What a reference to a way leads to was there before
                pending.extend((value, is_inside and (is_new or is_place), False) for value, is_inside in found if is_new or is_place or is_inside)
            elif kind == kinds.MEMBER_REF_EXPR:
                field = self.member_at(item)
                is_field = field is not None and field.kind == kinds.FIELD_DECL and len(items) > 0
                base = items[0].type.get_canonical() if is_field else canonical
                # In a template Clang shows no call for the arrow of a handle
                is_behind = self.is_alias(base) or (item.referenced is None and self.behind(base).spelling != base.spelling)
                steps = is_behind + self.is_reference(field.type) if is_field else 2
                # A pointer leads out of its object, unless a destructor frees what is behind it
                is_inside = is_place or (is_far and is_field and self.may_free(self.type_key(self.behind(base))))

                if steps == 0 or (is_inside and steps == 1):
                    pending.append((items[0], is_inside and steps == 0, is_named and is_place and steps == 0))
            elif kind == kinds.ARRAY_SUBSCRIPT_EXPR or operator == UNARY_BEHIND:
                pending.extend((value, False, False) for value in items[:1] if is_place)
            elif operator == UNARY_ADDRESS:
                pending.extend((value, True, False) for value in items)
            else:
                is_comma = kind == kinds.BINARY_OPERATOR and self.ci.conf.lib.clang_getCursorBinaryOperatorKind(item) == BINARY_COMMA
                parts = items[1:] if kind == kinds.CONDITIONAL_OPERATOR else items[-1:] if is_comma else items
                # An array turns into a pointer to itself
                pending.extend((value, is_place or (self.is_alias(canonical) and value.type.get_canonical().kind in self._arrays), is_named) for value in parts)

        if not is_far:
            self.judge_source(cursor, start, is_leaving, True)

    def leading(self, ways: frozenset[str], values, is_open: bool = False) -> Iterator[tuple]:
        """The values that some ways may come from, each with whether they lead into it; otherwise they are ways that it has.

        *is_open* asks for all that may end with a value, and not only for what its type tells.
        """

        inside = self._ended_with if is_open else self._inside

        for value, value_type, is_shown in values:
            target, moved = self.without_reference(value_type), value_type.get_canonical().kind == self.ci.TypeKind.RVALUEREFERENCE
            # A parameter knows no more than a base of what it gets
            whole = self.without_reference(self.whole_type(value))
            is_way = self.is_alias(target) or target.get_declaration().spelling in WAYS or self.is_iterator(target)
            # A way has nothing in it but itself, whatever fields the iterator of a library shows
            things = frozenset({self.type_key(target)}) if is_way else inside(self.type_key(target)) | inside(self.type_key(whole))

            if not is_way:
                things |= self.static_item(target) | ({ANYTHING} if any(map(self.owns_all, things)) else NO_TYPES)
            # A way to raw memory goes along another way and not into it, nor into what somebody has taken over
            if is_shown and not (ANYTHING in ways and (is_way or moved)) and self.may_lead_into(ways, things):
                yield value, True
            if self.may_lead_into(ways, NO_TYPES.union(*map(inside, self.steps_of(target) | self.steps_of(whole)))):
                yield value, False

    def used_by(self, cursor, result, is_more: bool) -> list[tuple]:
        """What the ways in the result of a call, or in new braces, may come from: a method of a library finds parts of its object, whatever it is asked for, and an algorithm goes through what comes first."""

        if cursor.kind in self._braces:
            return self.filling(cursor)

        function, found = cursor.referenced, self.handed(cursor, None if is_more or self.is_reference(result) else result)

        if function is None or function.kind not in self._function_kinds or function.kind == self.kinds.CONSTRUCTOR:
            return found

        name, is_library = function.spelling.split("<")[0], self.place(function)[1] != "audited"

        if function.kind in self._method_kinds and not function.is_static_method() and (name == "operator=" or (is_library and name not in ("operator()", "value_or"))):
            return found[:1]
        if is_library and name in FACTORIES:
            # The call itself is judged where it stands
            return []
        if is_library and name == "bit_cast":
            # It copies the bits and leads to nothing that it reads
            return [(value, place, False) for value, place, _is_shown in found]
        if is_library and (name == "operator|" or self.is_iterator(result)):
            return [item for item in found if [*self.leading(self.steps_of(result), [item])]][:1]

        return found

    def handed(self, cursor, made=None) -> list[tuple]:
        """What a call works with: the object of a method and the arguments, each with its type and with whether a way may lead into it.

        *made* is the type of a new object that the call makes or fills.
        """

        function, children, called, result = cursor.referenced, self.children(cursor), self.called_type(cursor), []
        arguments, types = [item for item in cursor.get_arguments() if item is not None], list(called.argument_types())
        given = arguments[max(len(arguments) - len(types), 0):]
        has_object = len(children) > 0 and function is not None and function.kind in self._method_kinds and not function.is_static_method()

        if has_object:
            is_apart = children[0].kind == self.kinds.MEMBER_REF_EXPR and children[0].spelling == function.spelling
            # What a lambda gives comes along its captures, and not out of the lambda
            is_whole = function.spelling != "operator()" or (self.place(function)[1] == "audited" and not is_nameless(function.semantic_parent.spelling))
            result.extend((value, self.whole_type(value), is_whole and not self.is_alias(value.type.get_canonical())) for value in (self.children(children[0]) if is_apart else children[:1]))
        # A factory does not show which constructor runs
        if made is not None and function.spelling.split("<")[0] in FACTORIES:
            types = self.constructor_types(made.get_declaration(), len(given)) or types

        # A function takes a handle over and gives a way: it has no object that could keep the handle
        is_lost = not has_object and self.leads_on(called.get_result())
        # An address for raw memory still tells what it leads to
        types = [self.whole_type(value) if self.behind(place).kind == self.ci.TypeKind.VOID else place for value, place in zip(given, types)]
        result.extend((value, place, self.is_reference(place) or (is_lost and self.is_owner(place))) for value, place in zip(given, types))
        return [(value, place, is_shown and not (made is not None and self.is_taken(value, made))) for value, place, is_shown in result]

    def filling(self, cursor) -> list[tuple]:
        """The same for the values in braces; Clang does not show the conversion that a value goes through there, nor in a template the constructor that gets it."""

        whole, items, result = cursor.type.get_canonical(), self.children(cursor), []
        declaration = whole.get_declaration()
        is_built = declaration.kind in self._class_kinds and declaration.spelling != "array" and (self.place(declaration)[1] != "audited" or self.has_constructors(declaration))

        for value, place in zip(items, [whole] * len(items) if is_built else self.places_in(whole, len(items))):
            field = next((part.referenced for part in value.get_children() if part.kind == self.kinds.MEMBER_REF), None)
            value, place = (value, place or whole) if field is None else (self.children(value)[-1], field.type)

            # Inner braces around one value may have no type of their own
            while value.kind == self.kinds.INIT_LIST_EXPR and value.type.kind == self.ci.TypeKind.VOID and len(self.children(value)) == 1:
                value = self.children(value)[0]

            result.append((value, value.type, not self.is_taken(value, place)))

        return result

    def is_taken(self, value, made) -> bool:
        """Whether a new object copies a value or takes it over, as a whole or as one of its parts, instead of leading into it."""

        given, whole = self.without_reference(value.type), made.get_canonical()
        is_library = self.place(whole.get_declaration())[1] != "audited"
        parts = [self._typed[key] for key in self.parts_named(self.type_key(whole)) if key in self._typed] if is_library else [whole]

        return not self.is_reference(whole) and (value.kind == self.kinds.INIT_LIST_EXPR or any(
            {given.get_declaration().spelling, part.get_declaration().spelling} <= KEEPING_HANDLES or self.type_key(given) == self.type_key(part) or self.is_of_class(value, part.get_declaration())
            for part in parts
        ))

    def parts_named(self, key: str) -> set[str]:
        """The types of an object and of the parts in it, without those in the classes of the project: their fields tell by themselves where they lead."""

        pending, found = [key], set()

        while pending:
            item = pending.pop()

            if item not in found:
                found.add(item)
                pending.extend(() if self.shape(item).is_shared or self.shape(item).owner == "audited" else self.shape(item).parts)

        return found

    def constructor_types(self, declaration, count: int) -> list:
        """The parameters of the constructor of a class that gets so many arguments, where there is only one."""

        definition = self.definition_of(declaration)
        makers = [child for child in (self.members_of(definition) if definition is not None else ()) if child.kind == self.kinds.CONSTRUCTOR]
        found = [types for types in (self.parameter_types(child) for child in makers if not (child.is_copy_constructor() or child.is_move_constructor())) if len(types) >= count]
        return found[0] if len(found) == 1 else []

    def whole_type(self, cursor):
        """The type of an object, or of a pointer to it, as its owner knows it: a method of a base sees no more than its part."""

        while cursor.kind in (self.kinds.PAREN_EXPR, self.kinds.UNEXPOSED_EXPR) and self.children(cursor):
            inner = self.children(cursor)[0]

            # Here an array turns into a pointer to its first element
            if inner.type.get_canonical().kind in self._arrays:
                break

            cursor = inner

        return cursor.type

    def callee_of(self, cursor):
        """What a call goes through: the name of a function, or a function object, a pointer or a reference that leads to one."""

        callee = next(iter(self.children(cursor)), None)

        while callee is not None and callee.kind in (self.kinds.PAREN_EXPR, self.kinds.UNEXPOSED_EXPR, self.kinds.BINARY_OPERATOR):
            callee = next(iter(self.children(callee)[-1:]), None)

        return callee

    def called_type(self, cursor):
        """The type of the function that a call runs; nothing where only an instance of a template can tell."""

        kinds, function, callee = self.ci.TypeKind, cursor.referenced, self.callee_of(cursor)

        if function is not None and function.kind in self._function_kinds and not self.is_computed(cursor, callee):
            return function.type

        called = callee.type.get_canonical() if callee is not None else None
        called = called.get_pointee().get_canonical() if called is not None and (self.is_alias(called) or called.kind == kinds.MEMBERPOINTER) else called
        return called if called is not None and called.kind in (kinds.FUNCTIONPROTO, kinds.FUNCTIONNOPROTO) else None

    def result_of(self, cursor):
        """The type of the result of a call, or of new braces, where it is known; that of the expression does not tell a reference from a new value."""

        called = self.called_type(cursor) if cursor.kind == self.kinds.CALL_EXPR else None
        is_maker = cursor.kind in self._braces or (cursor.referenced is not None and cursor.referenced.kind == self.kinds.CONSTRUCTOR)
        result = cursor.type.get_canonical() if is_maker else called.get_result().get_canonical() if called is not None else None
        return result if result is not None and result.kind not in (self.ci.TypeKind.INVALID, self.ci.TypeKind.UNEXPOSED, self.ci.TypeKind.AUTO) else None

    def called_name(self, cursor) -> str:
        """How the source calls what makes a new object: the function or the class, and the variable that has a function object, a lambda or a pointer."""

        function, callee, named = cursor.referenced, self.callee_of(cursor), (self.kinds.DECL_REF_EXPR, self.kinds.MEMBER_REF_EXPR)

        if cursor.kind in self._braces:
            return cursor.type.get_canonical().get_declaration().spelling or "a list"
        if function is not None and function.kind in self._function_kinds and function.spelling != "operator()" and not self.is_computed(cursor, callee):
            return function.spelling.split("<")[0]

        return next((item.spelling for item in (callee.walk_preorder() if callee is not None else ()) if item.kind in named and item.spelling), "a function")

    def is_one_more(self, cursor) -> bool:
        """Whether the new handle that a call gives is one more for an object that something else keeps as well."""

        function = cursor.referenced if cursor.kind == self.kinds.CALL_EXPR else None

        if function is None or function.kind not in self._function_kinds or self.place(function)[1] == "audited":
            return False
        if function.kind != self.kinds.CONSTRUCTOR:
            return function.spelling.split("<")[0] in ONE_MORE

        given = next(iter(function.type.argument_types()), None)
        is_shown = given is not None and given.get_canonical().kind == self.ci.TypeKind.LVALUEREFERENCE
        return is_shown and {function.semantic_parent.spelling, self.without_reference(given).get_declaration().spelling} <= COUNTED_HANDLES

    def ends_here(self, variable) -> bool:
        """Whether a variable is an object that the function at hand, or the lambda, has for itself."""

        is_inside = not self._copies or self._copies[-1][0] <= variable.location.offset < self._copies[-1][1]
        is_local = variable.kind in (self.kinds.VAR_DECL, self.kinds.PARM_DECL) and self.variable(variable) in self._declared
        return is_local and is_inside and not self.is_reference(variable.type) and not self.outlives_calls(variable)

    def is_owner(self, value_type) -> bool:
        return self.without_reference(value_type).get_declaration().spelling in OWNERS

    def is_new_object(self, cursor) -> bool:
        """Whether braces make an object or an array, and are not only written around a value that is there."""

        canonical, items = cursor.type.get_canonical(), self.children(cursor)
        declaration = canonical.get_declaration()
        return canonical.kind in self._arrays or (declaration.kind in self._class_kinds and not (len(items) == 1 and self.is_of_class(items[0], declaration)))

    def is_being_built(self, member) -> bool:
        """Whether nobody else knows the object of a field yet: the constructor at hand makes it, or it is a variable of the body."""

        kinds, owner, item = self.kinds, None, member

        while item is not None and item.kind in (kinds.MEMBER_REF_EXPR, kinds.PAREN_EXPR, kinds.UNEXPOSED_EXPR, kinds.ARRAY_SUBSCRIPT_EXPR):
            if item != member and self.behind(item.type) != item.type.get_canonical():
                return False

            owner = self.owner_of(self.member_at(item)) if item.kind == kinds.MEMBER_REF_EXPR else owner
            item = next(iter(self.children(item)), None)

        if item is None or item.kind == kinds.CXX_THIS_EXPR:
            return self._built is not None and not self._copies and self.is_derived(self._built, owner)

        variable = item.referenced if item.kind == kinds.DECL_REF_EXPR else None
        return variable is not None and variable.kind == kinds.VAR_DECL and self.behind(variable.type) == variable.type.get_canonical() and not self.outlives_calls(variable)

    def is_derived(self, declaration, base) -> bool:
        return self.key_of(declaration) == self.key_of(base) or any(self.is_derived(item.get_declaration(), base) for item in self.bases_of(declaration))

    def mark_behind(self, cursor) -> None:
        """A pointer that is const only because its object is lets anybody change what it leads to."""

        kinds, behind = self.kinds, False

        while cursor is not None:
            behind = behind or cursor.type.get_canonical().kind == self.ci.TypeKind.POINTER

            if cursor.kind == kinds.MEMBER_REF_EXPR and behind and cursor.type.is_const_qualified():
                self._behind.add(cursor.hash)
            if cursor.kind == kinds.CALL_EXPR and cursor.spelling not in ("operator->", "operator*", "operator[]", "get"):
                return
            if cursor.kind not in (kinds.MEMBER_REF_EXPR, kinds.PAREN_EXPR, kinds.UNEXPOSED_EXPR, kinds.ARRAY_SUBSCRIPT_EXPR, kinds.UNARY_OPERATOR, kinds.CALL_EXPR):
                return

            cursor = next(iter(self.children(cursor)), None)

    # Promises of function objects

    def has_functions(self, value_type) -> bool:
        """Whether a value may be a function object, have some in it or lead to some."""

        spelling = value_type.get_canonical().spelling

        if spelling not in self._function_types:
            self._function_types[spelling] = FUNCTION_TYPE.search(spelling) is not None

        return self._function_types[spelling]

    def is_callback(self, value_type) -> bool:
        """Whether a value itself is a function object, a lambda or a pointer to a function."""

        canonical, type_kinds = value_type.get_canonical(), self.ci.TypeKind

        if canonical.kind == type_kinds.POINTER:
            return canonical.get_pointee().get_canonical().kind in (type_kinds.FUNCTIONPROTO, type_kinds.FUNCTIONNOPROTO)

        return not self.is_alias(canonical) and self.type_kind(canonical) == "function"

    def is_lambda(self, value_type) -> bool:
        """Whether a value is the object of a lambda: it does the same for good, because nothing else has its type."""

        declaration = value_type.get_canonical().get_declaration()
        return declaration.kind in self._class_kinds and is_nameless(declaration.spelling) and bool(self.call_operators(declaration))

    def leads_to_functions(self, value_type) -> bool:
        """Whether a value is only a way to function objects, like a reference, a pointer, a view or an iterator, or has one inside, like the result of an insertion."""

        if not self.has_functions(value_type) or self.is_callback(value_type):
            return False

        canonical = value_type.get_canonical()
        declaration = canonical.get_declaration()
        is_foreign = declaration.kind in self._class_kinds and self.place(declaration)[1] != "audited" and declaration.spelling not in CONTAINERS | KEEPING_HANDLES
        return is_foreign or self.leads_on(value_type) or (declaration.spelling in PLAIN_CONTAINERS and any(map(self.leads_to_functions, self.arguments_of(canonical))))

    def opens_functions(self, value_type) -> bool:
        """Whether whoever has such a way may put another function object there; the type of an iterator does not tell."""

        canonical = value_type.get_canonical()

        if self.is_alias(canonical) and self.leads_to_functions(canonical.get_pointee()):
            return self.opens_functions(canonical.get_pointee())

        is_plain = self.is_alias(canonical) or canonical.get_declaration().spelling in HANDLES
        return self.leads_to_functions(canonical) and not self.is_lambda(self.behind(canonical)) and (not is_plain or self.gives_access(canonical))

    def types_inside(self, value_type) -> list:
        """The types of an object and of all that it has inside, also where only its class can reach it."""

        return [self._typed[key] for key in self._inside(self.type_key(value_type)) if key in self._typed]

    def keeps_functions(self, value_type) -> bool:
        """Whether a place is a function object or a container of some, about whose content a promise can speak."""

        canonical, type_kinds = value_type.get_canonical(), self.ci.TypeKind

        if canonical.kind in (type_kinds.LVALUEREFERENCE, type_kinds.RVALUEREFERENCE):
            canonical = canonical.get_pointee().get_canonical()
        if canonical.kind in (type_kinds.CONSTANTARRAY, type_kinds.INCOMPLETEARRAY):
            return self.keeps_functions(canonical.element_type)
        if self.is_callback(canonical) or canonical.kind in (type_kinds.UNEXPOSED, type_kinds.DEPENDENT):
            return True  # Only an instance of a template knows more

        declaration = canonical.get_declaration()
        is_container = declaration.kind in self._class_kinds and self.place(declaration)[1] != "audited" and declaration.spelling not in HANDLES | KEEPING_HANDLES
        return is_container and any(map(self.keeps_functions, self.arguments_of(canonical)))

    def judge_promise(self, cursor) -> None:
        """The mark makes calls harmless, so everything that gets into the place has to be seen; the methods of a class put there what they like."""

        if "no_scripts" in self.annotations(cursor) and not self.keeps_functions(cursor.type):
            self.give_up(cursor, f"a promise of {cursor.spelling or 'a parameter'}, which is neither a function object nor a container of some")

    def callback_places(self, cursor) -> list[tuple]:
        """The places with function objects that an expression may name: the use of the field or variable that each is, or is a part of, and whether that has ``FO_LTA_NO_SCRIPTS``."""

        kinds = self.kinds

        # An object without function objects in its type has promises of its own, and so has whatever a function of the project finds
        while cursor is not None and self.has_functions(cursor.type):
            if cursor.kind in (kinds.CONDITIONAL_OPERATOR, kinds.BINARY_OPERATOR):
                return [place for side in self.sides_of(cursor) for place in self.callback_places(side)]

            referenced = self.member_at(cursor) if cursor.kind == kinds.MEMBER_REF_EXPR else cursor.referenced if cursor.kind in (kinds.DECL_REF_EXPR, kinds.CALL_EXPR) else None

            if referenced is not None and cursor.kind != kinds.CALL_EXPR and "no_scripts" in self.annotations(referenced):
                return [(cursor, True)]
            if cursor.kind == kinds.DECL_REF_EXPR and referenced is not None:
                return [(cursor, referenced.kind not in self._function_kinds and self.variable(referenced) in self.quiet_variables)]
            if cursor.kind != kinds.CALL_EXPR:
                cursor = self.whole_of(cursor)
                continue
            if referenced is None or self.place(referenced)[1] == "audited":
                break

            is_made, arguments = referenced.kind == kinds.CONSTRUCTOR, [*cursor.get_arguments()]
            leads_there = self.leads_to_functions(cursor.type if is_made else referenced.result_type)

            if leads_there and len(arguments) > 1 and (is_made or referenced.kind in (kinds.FUNCTION_DECL, kinds.FUNCTION_TEMPLATE)):
                # Any of them may be in a pair, or in another object made of several
                return [place for item in arguments if self.has_functions(item.type) for place in self.callback_places(item)] or [(None, False)]

            cursor = arguments[0] if is_made and len(arguments) == 1 else self.called_on(cursor) if leads_there else None

        return [(None, False)]

    def sides_of(self, cursor) -> list:
        """The expressions one of which names a place: both sides of a condition, what an assignment changes, and the end of a comma."""

        children = self.children(cursor)

        if cursor.kind == self.kinds.CONDITIONAL_OPERATOR:
            return children[1:]

        return children[:1] if self.ci.conf.lib.clang_getCursorBinaryOperatorKind(cursor) == BINARY_ASSIGN else children[-1:]

    def has_promise(self, cursor) -> bool:
        """Whether every place that an expression may name has the mark."""

        return all(is_promised for _use, is_promised in self.callback_places(cursor))

    def lend_callbacks(self, cursor) -> None:
        """Whoever has a pointer or an iterator may put any callback there later, and nobody sees which one a variable has then."""

        for use, is_promised in self.callback_places(cursor):
            # A pointer to a field is refused where it is named
            if use is None or use.type.is_const_qualified() or self.is_lambda(use.type) or (use.kind == self.kinds.DECL_REF_EXPR and use.referenced.kind == self.kinds.FIELD_DECL):
                continue
            if is_promised:
                self.give_up(cursor, f"a way to change {use.spelling}, which promises callbacks without scripts")
            elif use.kind == self.kinds.DECL_REF_EXPR and use.referenced.kind not in self._function_kinds:
                self.exposed.add(self.variable(use.referenced))

    def share_promise(self, variable, names: list[str], is_capture: bool = False) -> None:
        """Another name of a place, or an iterator that leads there, has the promise as well, and so has the copy in a capture, which can have no mark of its own."""

        value, value_type = self.initializer_of(variable), variable.type.get_canonical()

        if value is None or not (self.leads_to_functions(value_type) or is_capture):
            return

        places = self.callback_places(value)
        is_way = value_type.kind in (self.ci.TypeKind.LVALUEREFERENCE, self.ci.TypeKind.RVALUEREFERENCE) or self.variable(variable) in self.iterators
        is_name = is_way and not self.outlives_calls(variable)
        is_safe = is_name or not self.opens_functions(value_type) or all(use is not None and use.type.is_const_qualified() for use, _is_promised in places)

        if is_safe and self.has_promise(value):
            self.quiet_variables.update(names)
        elif self.opens_functions(value_type) and not self._referents.keys() & names:
            self.lend_callbacks(value)

    def promised_fields(self, declaration) -> set[int]:
        """The numbers of the fields with a promise, as braces and structured bindings count them."""

        return {index for index, field in enumerate(self.fields_of(declaration)) if "no_scripts" in self.annotations(field)}

    def filled_fields(self, declaration) -> set[int]:
        """The same for the arguments that a library builds an object from: without a constructor each of them fills one field."""

        definition = self.definition_of(declaration)
        is_filled = definition is not None and not any(child.kind in self._function_kinds and child.spelling.split("<")[0] == declaration.spelling for child in self.members_of(definition))
        return self.promised_fields(declaration) if is_filled else set()

    def function_places(self, cursor) -> set[int]:
        """The parameters that may bring function objects, with -1 for the result or the object of a constructor."""

        result = cursor.semantic_parent.type if cursor.kind == self.kinds.CONSTRUCTOR else cursor.result_type
        return {index for index, item in enumerate((result, *self.argument_types(cursor)), -1) if self.has_functions(item)}

    def lent_functions(self, cursor) -> set[int]:
        """The parameters through which a function may change function objects of its caller; a library only takes away what it is given to move."""

        is_library, moved = self.place(cursor)[1] != "audited", self.ci.TypeKind.RVALUEREFERENCE
        types = [item.get_canonical() for item in self.argument_types(cursor)]
        return {index for index, item in enumerate(types) if self.opens_functions(item) and not (is_library and item.kind == moved and not self.leads_to_functions(item.get_pointee()))}

    # What a new value is put into

    def names_entities(self, value_type) -> bool:
        """Whether a value is a handle of an entity, or a list, a pair or a record with some that anybody may name."""

        canonical = value_type.get_canonical()
        key = canonical.spelling

        if key not in self._naming_types:
            self._naming_types[key] = False
            self._naming_types[key] = self.type_kind(canonical) in ("entity", "list") or any(map(self.names_entities, self.open_parts(canonical)))

        return self._naming_types[key]

    def open_parts(self, value_type) -> list:
        """Types of what everybody finds in a value: the fields of a class that are private belong to its methods."""

        while self.is_alias(value_type):
            value_type = value_type.get_pointee().get_canonical()

        declaration = value_type.get_declaration()

        if declaration.spelling in FUNCTION_OBJECTS:
            return []
        if declaration.kind not in self._class_kinds or declaration.spelling in CONTAINERS | HANDLES | KEEPING_HANDLES or self.place(declaration)[1] != "audited":
            return self.parts_of(value_type) or []
        if self.is_object(value_type):
            return []

        public = self.ci.AccessSpecifier.PUBLIC
        return [*(field.type for field in self.fields_of(declaration) if field.access_specifier == public), *self.bases_of(declaration)]

    def judge_iterator(self, cursor, name: str, children: list, arguments: list) -> None:
        """The same for the iterators of a library, whose steps are calls."""

        if name in ITERATOR_STEPS and arguments:
            self.judge_step(cursor, arguments[0])
        elif name in ("operator++", "operator--", "operator+=", "operator-=", "operator[]") and children:
            self.judge_step(cursor, children[0])
        elif name in ("operator+", "operator-"):
            self.judge_step(cursor, cursor)

    def judge_writer(self, cursor, function, name: str, arguments: list) -> None:
        """What a library function puts into the places that an iterator leads to, no tree would show."""

        owner = function.semantic_parent.spelling
        name = owner.strip("_").removesuffix("_fn").lower() if self.is_algorithm(function) else name

        if name.startswith("operator") or name in LOOKERS | READING_ALGORITHMS | ITERATOR_STEPS or owner in CONTAINERS | VIEW_CLASSES or ITERATOR.search(owner):
            return
        if any(self.is_iterator(item.type) and self.names_entities(item.type) for item in arguments):
            self.give_up(cursor, f"what {name} writes along an iterator into a list of entities")

    def is_iterator(self, value_type) -> bool:
        """Whether a value is an iterator of a library, or a pointer that may be one."""

        canonical = value_type.get_canonical()
        declaration = canonical.get_declaration()

        if canonical.kind == self.ci.TypeKind.POINTER:
            return not self.is_callback(canonical) and not self.is_object(canonical.get_pointee())

        return declaration.kind in self._class_kinds and ITERATOR.search(declaration.spelling) is not None and self.place(declaration)[1] != "audited"

    def turns_iterator(self, function, argument) -> bool:
        """Whether a constructor makes a constant iterator out of another one; some libraries use the base of its class instead."""

        return (
            function.kind == self.kinds.CONSTRUCTOR and function.is_converting_constructor()
            and not function.is_copy_constructor() and not function.is_move_constructor()
            and self.is_iterator(function.semantic_parent.type) and self.is_iterator(argument.type)
        )

    def has_iterator(self, value_type) -> bool:
        """Whether a value is an iterator or a view of a library, or has some inside, like the result of an insertion."""

        canonical = value_type.get_canonical()
        name = canonical.get_declaration().spelling
        return name in VIEW_CLASSES or self.is_iterator(canonical) or (name in CONTAINERS and any(map(self.has_iterator, self.arguments_of(canonical))))

    def judge_step(self, cursor, pointer, *, is_index: bool = False) -> None:
        """A pointer that goes on from one entity to the next takes along whatever was known about the former one."""

        while is_index and pointer is not None and pointer.kind in (self.kinds.PAREN_EXPR, self.kinds.UNEXPOSED_EXPR):
            # An array only looks like a pointer here
            pointer = next(iter(self.children(pointer)), None)

        if pointer is not None and self.names_entities(pointer.type) and self.is_way_to_holder(pointer.type):
            self.give_up(cursor, "a pointer or an iterator that goes on from one entity to another")

    def is_way_to_holder(self, value_type) -> bool:
        """Whether a value only leads to a handle, a list or a record from elsewhere: a reference, a pointer or an iterator does."""

        canonical = value_type.get_canonical()
        declaration = canonical.get_declaration()

        if canonical.kind in (self.ci.TypeKind.LVALUEREFERENCE, self.ci.TypeKind.RVALUEREFERENCE):
            target = canonical.get_pointee()
            return not self.is_object(target)
        if canonical.kind == self.ci.TypeKind.POINTER:
            return not self.is_object(canonical.get_pointee())
        if declaration.spelling in HANDLES and canonical.get_num_template_arguments() > 0:
            return not self.is_object(canonical.get_template_argument_type(0))

        return declaration.kind in self._class_kinds and declaration.spelling not in CONTAINERS | KEEPING_HANDLES and self.place(declaration)[1] == "external"

    def is_object(self, value_type) -> bool:
        """Whether a type is an entity, data of one or an engine: whatever is put into those has a lock to ask for."""

        declaration = value_type.get_canonical().get_declaration()
        return declaration.kind in self._class_kinds and (self.is_entity_class(declaration) or self.is_storage_class(declaration) or self.locks_itself(declaration))

    def written_variable(self, cursor):
        """The variable of the function that changes together with a value; nothing for a part of an object from elsewhere, and ``SEVERAL`` where nobody can tell."""

        kinds = self.kinds

        while cursor is not None:
            function = cursor.referenced if cursor.kind == kinds.CALL_EXPR else None

            if cursor.kind == kinds.DECL_REF_EXPR:
                return cursor.referenced
            if cursor.kind in (kinds.CONDITIONAL_OPERATOR, kinds.BINARY_OPERATOR):
                return SEVERAL
            # What a function of the project finds belongs to someone else
            if self.is_part_of_object(cursor) or (function is not None and function.kind != kinds.CONSTRUCTOR and self.place(function)[1] == "audited"):
                return None

            cursor = self.whole_of(cursor)

        return None

    def is_part_of_object(self, cursor) -> bool:
        """Whether a place is a field of an entity, of data of one or of an engine."""

        if cursor.kind != self.kinds.MEMBER_REF_EXPR or cursor.referenced is None:
            return False

        base = next(iter(self.children(cursor)), None)
        return self.is_object(self.behind(base.type) if base is not None else cursor.referenced.semantic_parent.type)

    def whole_of(self, cursor):
        """The expression that a place is taken from; nothing for a variable, ``this`` and a value of its own."""

        kinds, kind, items = self.kinds, cursor.kind, self.children(cursor)

        if kind == kinds.CALL_EXPR:
            function = cursor.referenced

            if function is not None and function.kind == kinds.CONSTRUCTOR:
                # A handle or an iterator that is made of another one leads to the same place
                return items[0] if self.leads_on(cursor.type) and len(items) == 1 else None
            # A new object is a part of nothing
            if function is not None and function.spelling in FACTORIES and self.place(function)[1] != "audited":
                return None

            return self.called_on(cursor) if function is not None and function.kind in self._function_kinds and self.leads_on(function.result_type) else None
        if kind in (kinds.PAREN_EXPR, kinds.UNEXPOSED_EXPR, kinds.MEMBER_REF_EXPR, kinds.ARRAY_SUBSCRIPT_EXPR, kinds.UNARY_OPERATOR) or (kind == kinds.INIT_LIST_EXPR and len(items) == 1):
            return items[0] if items else None

        return items[-1] if items and (kind in self._casts or kind in (kinds.CXX_CONST_CAST_EXPR, kinds.CXX_DYNAMIC_CAST_EXPR)) else None

    def called_on(self, cursor):
        """The object of a call; the first argument where a function has none, and what a library algorithm goes through."""

        member = next((item for item in self.children(cursor) if item.kind == self.kinds.MEMBER_REF_EXPR), None)
        is_method = member is not None and not cursor.referenced.spelling.startswith("operator")
        items = self.children(member) if is_method else [*cursor.get_arguments()][1 if self.is_algorithm(cursor.referenced) else 0:]
        return next(iter(items), None)

    @staticmethod
    def is_algorithm(function) -> bool:
        return function.spelling == "operator()" and ALGORITHM.match(function.semantic_parent.spelling) is not None

    def behind(self, value_type):
        """What a pointer or a handle leads to; the type itself for everything else."""

        canonical = value_type.get_canonical()

        if self.is_alias(canonical):
            return canonical.get_pointee()
        if canonical.get_declaration().spelling in HANDLES | KEEPING_HANDLES and canonical.get_num_template_arguments() > 0:
            return canonical.get_template_argument_type(0)

        return canonical

    def created_type(self, factory):
        """What a factory makes; libclang names the template arguments of free functions only, so for a method its result has to tell."""

        if factory.get_num_template_arguments() > 0:
            return factory.get_template_argument_type(0).get_canonical()

        result = factory.result_type.get_canonical()
        created = self.behind(result).get_canonical()
        return created if created.spelling != result.spelling else None

    def leads_on(self, value_type) -> bool:
        """Whether a result is a way to something and not a value of its own."""

        canonical = value_type.get_canonical()
        return self.is_alias(canonical) or canonical.get_declaration().spelling in BORROWING_HANDLES | VIEW_CLASSES or self.is_way_to_holder(canonical)

    def origin_of(self, variable):
        """What a variable that only leads somewhere is a part of: another variable of the function, nothing for an object from elsewhere, or ``SEVERAL``."""

        seen = set()

        while variable is not None and variable != SEVERAL and variable.hash not in seen:
            seen.add(variable.hash)

            if variable.kind == self.kinds.PARM_DECL or self.is_shared_variable(variable):
                return variable
            if variable.kind == self.kinds.VAR_DECL and not self.is_way_to_holder(variable.type):
                return variable
            if variable.kind != self.kinds.VAR_DECL:
                # A name of a structured binding: the whole that it is a part of comes right before it
                return variable

            # Without a value there will be one later, and nobody knows here which one
            items = self.children(variable)
            variable = self.written_variable(items[-1]) if items and not self.leads_nowhere(items[-1]) else SEVERAL

        return variable

    def leads_nowhere(self, cursor) -> bool:
        """Whether the value of a pointer or a handle is empty."""

        kinds = self.kinds

        while cursor is not None:
            items = self.children(cursor)
            is_maker = cursor.kind == kinds.CALL_EXPR and cursor.referenced is not None and cursor.referenced.kind == kinds.CONSTRUCTOR

            if cursor.kind in (kinds.CXX_NULL_PTR_LITERAL_EXPR, kinds.GNU_NULL_EXPR) or (not items and (is_maker or cursor.kind == kinds.INIT_LIST_EXPR)):
                return True

            is_around = is_maker or cursor.kind in (kinds.PAREN_EXPR, kinds.UNEXPOSED_EXPR, kinds.INIT_LIST_EXPR) or cursor.kind in self._casts
            cursor = items[-1] if is_around and len(items) == 1 else None

        return False

    def is_known_elsewhere(self, variable) -> bool:
        """Whether something is known about the same value under the name of another variable."""

        origin = self.origin_of(variable)
        return origin is not None and origin != variable and (origin == SEVERAL or self.names_entities(origin.type))

    def gets_place_of_others(self, cursor, variable, value) -> bool:
        """Whether a handle that has led nowhere so far gets a place that belongs to no other variable of the function."""

        kinds, items = self.kinds, self.children(variable)
        target = self.bare(cursor)

        if value is None or variable.kind != kinds.VAR_DECL or target is None or target.kind != kinds.DECL_REF_EXPR or not items or not self.leads_nowhere(items[-1]):
            return False

        origin = self.origin_of(self.written_variable(value))
        return origin is None or (origin != SEVERAL and (self.is_shared_variable(origin) or not self.names_entities(origin.type)))

    def judge_write(self, cursor, is_behind: bool = False, is_moved: bool = False, *, value=None, is_shown: bool = False) -> None:
        """New entities are followed only into a variable that is plain to see, and into the fields of objects.

        *is_behind* tells that a pointer itself stays as it is, *is_moved* that nothing new comes to the place here, and *is_shown* that
        only its address is shown, so that whoever gets it as a place is judged there.
        """

        if cursor is None or not self.names_entities(cursor.type):
            return

        variable, way = self.written_variable(cursor), "" if is_moved or is_shown else self.unnamed_way(cursor, is_behind)

        if variable is None or (variable != SEVERAL and self.is_shared_variable(variable)):
            if way:
                self.give_up(cursor, f"a new entity for {way}")
            return
        if variable == SEVERAL:
            self.give_up(cursor, "a new entity for one of several variables")
            return
        if self.is_copied(variable):
            self.give_up(cursor, f"a new entity for the copy of {variable.spelling} that a lambda has")

        name = self._referents.get(self.variable(variable), self.variable(variable))
        is_lambda = variable.kind == self.kinds.PARM_DECL and variable.semantic_parent is not None and variable.semantic_parent.spelling == "operator()"

        is_known = name == self.variable(variable) and self.is_known_elsewhere(variable) and not is_shown and not self.gets_place_of_others(cursor, variable, value)

        if (is_lambda and self.is_way_to_holder(variable.type)) or is_known or name in self._bound:
            self.give_up(cursor, f"a new entity for what {variable.spelling} stands for")
        elif way:
            self.give_up(cursor, f"a new entity for {way}")

        if self._copies and not self._copies[-1][0] <= variable.location.offset < self._copies[-1][1]:
            self._changed_later.add(name)

        # A reference to a part of the variable, or a pointer to it, would keep what was known about the old one
        for part, whole in self._parts:
            if whole == name:
                self.give_up(cursor, f"a new entity for {variable.spelling} while {part.split('@')[0]} leads to it or to a part of it")

    def unnamed_way(self, cursor, is_behind: bool) -> str:
        """What leads to a place past every name that the proofs know; nothing for a variable, a part of it, the data of an object and raw memory."""

        kinds, way = self.kinds, ""

        for item, is_passed in self.way_back(cursor, is_behind):
            referenced = item.referenced if item.kind in (kinds.DECL_REF_EXPR, kinds.MEMBER_REF_EXPR, kinds.CALL_EXPR) else None

            if self.is_part_of_object(item):
                return ""
            if is_passed and item.type.get_canonical().get_declaration().spelling in VIEW_CLASSES:
                return "what a view shows"
            if is_passed and (item.kind == kinds.ARRAY_SUBSCRIPT_EXPR or (referenced is not None and referenced.spelling in ELEMENT_ACCESS)) and self.is_way_to_holder(item.type):
                way = way or "the variable that an element leads to"
            if item.kind == kinds.DECL_REF_EXPR and not self.is_local_way(referenced, is_passed):
                return way if way and self.is_own_place(item) else ""
            if item.kind == kinds.DECL_REF_EXPR and self.variable(referenced) not in self._referents:
                way = way or f"what {referenced.spelling} stands for"
            if item.kind == kinds.MEMBER_REF_EXPR and referenced is not None and referenced.kind == kinds.FIELD_DECL and self.leads_to_place(referenced, is_passed):
                return "the variable that a field leads to" if self.names_entities(referenced.type) else ""
            if item.kind != kinds.CALL_EXPR or (referenced is not None and referenced.kind == kinds.CONSTRUCTOR):
                continue
            if referenced is None or referenced.kind not in self._function_kinds:
                return "what a callback finds"
            if not self.leads_on(referenced.result_type):
                return ""
            if self.is_algorithm(referenced):
                way = way or f"what {next(iter(item.get_arguments())).spelling} finds"
                continue
            if referenced.spelling == "operator()":
                return "what a callback finds"
            if self.place(referenced)[1] == "audited":
                return f"what {referenced.spelling} finds" if any(map(self.is_own_place, self.sources_of(item))) else ""
            if not referenced.spelling.startswith("operator") and referenced.spelling not in PASS_THROUGH | ELEMENT_ACCESS | HANDLE_WRITES:
                way = way or f"what {referenced.spelling} finds"

        return ""

    def way_back(self, cursor, is_behind: bool) -> Iterator[tuple]:
        """Every expression from a place back to what it is a part of, and whether what is written lies behind it; a local reference, pointer or iterator leads on."""

        kinds, seen = self.kinds, set()

        while cursor is not None and cursor.hash not in seen:
            seen.add(cursor.hash)
            yield cursor, is_behind

            if cursor.kind == kinds.DECL_REF_EXPR:
                cursor = next(iter(self.children(cursor.referenced)[-1:]), None) if self.is_local_way(cursor.referenced, is_behind) else None
                is_behind = True
            else:
                is_behind = is_behind or cursor.kind not in (kinds.PAREN_EXPR, kinds.UNEXPOSED_EXPR)
                cursor = self.whole_of(cursor)

    def is_local_way(self, variable, is_behind: bool) -> bool:
        return variable.kind == self.kinds.VAR_DECL and self.leads_to_place(variable, is_behind) and not self.is_shared_variable(variable)

    def leads_to_place(self, variable, is_behind: bool) -> bool:
        """Whether what is written lies behind a variable or a field and not in it; a reference has no value of its own."""

        return self.is_way_to_holder(variable.type) and (is_behind or variable.type.get_canonical().kind == self.ci.TypeKind.LVALUEREFERENCE)

    def sources_of(self, cursor) -> list:
        """What the result of a call may be a part of: the record that it is made on, and the arguments that the function gets as places."""

        arguments, types = [*cursor.get_arguments()], self.parameter_types(cursor.referenced)
        given = zip(arguments[max(len(arguments) - len(types), 0):], types)
        is_method = cursor.referenced.kind == self.kinds.CXX_METHOD and not cursor.referenced.is_static_method()
        found = self.called_on(cursor) if is_method else None
        return [*([] if found is None or self.is_object(self.behind(found.type)) else [found]), *(argument for argument, value_type in given if self.is_output(value_type))]

    def is_own_place(self, cursor) -> bool:
        """Whether a place belongs to a variable of the function at hand, which the proofs know by its name."""

        variable = self.origin_of(self.written_variable(self.bare(cursor)))
        return variable == SEVERAL or (variable is not None and not self.is_shared_variable(variable) and self.names_entities(variable.type))

    def bare(self, cursor):
        """An argument without the handle that is made for the parameter: another handle, or the address of a variable."""

        while cursor is not None and self.is_around(cursor):
            cursor = self.whole_of(cursor)

        return cursor

    def is_around(self, cursor) -> bool:
        """Whether an expression only wraps another one: parentheses, braces, a conversion or a new handle."""

        kinds = self.kinds

        if cursor.kind == kinds.CALL_EXPR:
            return cursor.referenced is not None and cursor.referenced.kind == kinds.CONSTRUCTOR

        return cursor.kind in (kinds.PAREN_EXPR, kinds.UNEXPOSED_EXPR) or (cursor.kind == kinds.INIT_LIST_EXPR and len(self.children(cursor)) == 1)

    def is_copied(self, variable) -> bool:
        """Whether the lambda at hand has a variable from outside only as a copy."""

        for start, end, (is_rest, named) in reversed(self._copies):
            if start <= variable.location.offset < end:
                return False
            if (variable.spelling in named) != is_rest:
                return True

        return False

    def remember_reference(self, cursor, name: str) -> None:
        """Remember what a local reference, pointer or iterator leads to: a reference to a whole variable is one name more for it, and what the others lead to must not change."""

        items = self.children(cursor)

        if cursor.kind != self.kinds.VAR_DECL or not self.is_way_to_holder(cursor.type) or not items:
            return

        value = items[-1]

        while value is not None and value.kind in (self.kinds.PAREN_EXPR, self.kinds.UNEXPOSED_EXPR, self.kinds.INIT_LIST_EXPR) and len(self.children(value)) == 1:
            value = self.children(value)[0]

        is_reference = cursor.type.get_canonical().kind == self.ci.TypeKind.LVALUEREFERENCE

        if is_reference and value.kind == self.kinds.DECL_REF_EXPR and value.referenced is not None and value.referenced.kind in (self.kinds.VAR_DECL, self.kinds.PARM_DECL):
            if not self.is_shared_variable(value.referenced):
                whole = self.variable(value.referenced)
                self._referents[name] = self._referents.get(whole, whole)
        elif self.names_entities(cursor.type) and not self.leads_nowhere(value):
            whole = self.origin_of(cursor)

            if whole == SEVERAL:
                self.give_up(cursor, f"which of several variables {cursor.spelling} leads to")
            elif whole is not None and whole != cursor:
                known = self.variable(whole)
                known = self._referents.get(known, known)
                self._parts.append((name, known))

                if known in self._changed_later:
                    self.give_up(cursor, f"{cursor.spelling}, which leads to {whole.spelling} or to a part of it, while a lambda written before puts other entities there")

    def mark_arguments(self, function, arguments: list) -> None:
        """An argument that a function gets by a reference to something it may change."""

        # A borrowed pointer only reads the handle that it is made from, although that must not be a const one
        is_reader = function.kind == self.kinds.CONSTRUCTOR and function.semantic_parent.spelling in BORROWING_HANDLES

        if any(self.settled_members(item) for item in arguments):
            for argument, value_type in zip(arguments, function.type.argument_types()):
                if not is_reader or value_type.get_canonical().kind != self.ci.TypeKind.LVALUEREFERENCE:
                    self.mark_bound(value_type, [argument])

    def mark_given(self, called, arguments: list) -> None:
        """The same for a function of which only the type of a pointer is known."""

        called = self.behind(called).get_canonical()

        for argument, value_type in zip(arguments, called.argument_types() if called.kind == self.ci.TypeKind.FUNCTIONPROTO else ()):
            self.mark_bound(value_type, [argument])

    def is_writable_reference(self, value_type) -> bool:
        canonical = value_type.get_canonical()
        kinds = self.ci.TypeKind
        return canonical.kind == kinds.RVALUEREFERENCE or (canonical.kind == kinds.LVALUEREFERENCE and not canonical.get_pointee().is_const_qualified())

    def changes_object(self, method, name: str, parent: str) -> bool:
        """Whether a method may change the object that it is called on."""

        if method.kind != self.kinds.CXX_METHOD or method.is_const_method() or method.is_static_method():
            return False

        return parent not in HANDLES or name in HANDLE_WRITES

    def remember_origin(self, name: str, cursor) -> None:
        """Remember a variable that does not hold an object of its own."""

        canonical = cursor.type.get_canonical()

        if canonical.kind in (self.ci.TypeKind.LVALUEREFERENCE, self.ci.TypeKind.RVALUEREFERENCE):
            self.references.add(name)
        if self.is_alias(canonical) or cursor.storage_class == self.ci.StorageClass.STATIC:
            self.borrowed.add(name)
        elif canonical.get_declaration().spelling in HANDLES:
            self.handles.add(name)
        if self.can_be_null(canonical):
            self.nullable.add(name)

        self.judge_sharing(cursor)
        self._declared.add(name)

    def judge_sharing(self, cursor) -> None:
        """Data of entities that several objects have in common belong to no lock, so nobody may be able to change them."""

        canonical = cursor.type.get_canonical()
        key = canonical.spelling

        if key not in self._sharing_types:
            pending, seen = [canonical], set()
            self._sharing_types[key] = False

            while pending and not self._sharing_types[key]:
                item = pending.pop()

                while self.is_alias(item):
                    item = item.get_pointee().get_canonical()

                if item.spelling in seen:
                    continue

                seen.add(item.spelling)

                if item.get_declaration().spelling in SHARED_HANDLES and item.get_num_template_arguments() > 0:
                    target = item.get_template_argument_type(0)
                    self._sharing_types[key] = not target.is_const_qualified() and self.is_storage_class(target.get_canonical().get_declaration())

                pending.extend(part.get_canonical() for part in self.kept_parts(item))

        if self._sharing_types[key]:
            self.give_up(cursor, f"{cursor.spelling}, data of an entity that others may have as well and change without a lock")

    def can_be_null(self, value_type) -> bool:
        """Whether a handle may lead nowhere: a reference, ``ptr`` and ``refcount_ptr`` always have an object."""

        canonical = value_type.get_canonical()

        if canonical.kind == self.ci.TypeKind.POINTER:
            return True
        if self.is_alias(canonical):
            canonical = canonical.get_pointee().get_canonical()

        return canonical.kind == self.ci.TypeKind.POINTER or canonical.get_declaration().spelling in NULLABLE

    def is_reference(self, value_type) -> bool:
        return value_type.get_canonical().kind in (self.ci.TypeKind.LVALUEREFERENCE, self.ci.TypeKind.RVALUEREFERENCE)

    def is_alias(self, canonical) -> bool:
        return canonical.kind in (self.ci.TypeKind.LVALUEREFERENCE, self.ci.TypeKind.RVALUEREFERENCE, self.ci.TypeKind.POINTER)

    def unwatched_field(self, cursor, field) -> str:
        """A field or a variable under a mutex of its own with the way to that mutex: Clang is blind in too many places to be asked about it."""

        if not self.has_own_lock(field):
            return ""

        # The name of an array is a pointer to its elements wherever it stands
        is_array = cursor.type.get_canonical().kind in self._arrays
        way = READ_ONLY if cursor.type.is_const_qualified() else WRITTEN if cursor.hash in self._written else LENT_WAY if cursor.hash in self._lent or is_array else ""
        owner = self.owner_of(field)
        name = f"{owner.spelling}::{field.spelling}" if owner is not None and owner.kind in (*self._class_kinds, self.kinds.UNION_DECL) else field.spelling
        return f"{UNWATCHED}{self.own_lock(field)} {TWOFOLD if self.twofold_field(field) else ''}{way}{name}"

    def is_guard_class(self, declaration) -> bool:
        """Whether the objects of a class hold a mutex for as long as they live, so that its methods answer for that."""

        definition = self.definition_of(declaration)
        text = self.source(definition.extent.start.file.name)[definition.extent.start.offset:definition.extent.end.offset] if definition is not None else b""
        return GUARD_CLASS.search(text.split(b"{", 1)[0].decode("utf-8", "replace")) is not None

    def held_by_function(self, cursor, parameters: list, mark: re.Pattern) -> frozenset[tuple[str, bool]]:
        """The mutexes in the marks of a function, by the names of its body; every declaration has names of its own for the parameters."""

        owner, first = cursor.semantic_parent, cursor.canonical
        found: frozenset[tuple[str, bool]] = frozenset()

        for item in [cursor, *([first] if first is not None and first != cursor else [])]:
            names = (child.spelling for child in item.get_children() if child.kind == self.kinds.PARM_DECL)
            known = {name: variable for name, (variable, _kind) in zip(names, parameters)}
            found |= self.held_mutexes(item, self.declaration_text(item), mark, known, owner if owner is not None and owner.kind in self._class_kinds else None)

        return found

    def held_mutexes(self, cursor, header: str, mark: re.Pattern, known: dict[str, str], owner) -> frozenset[tuple[str, bool]]:
        """The mutexes in the marks before a body, each by the way that the body itself would go there, and with whether it is held only for reading."""

        found = set()

        for is_shared, arguments in mark.findall(header):
            for argument in arguments.split(","):
                names = WAY_TO_MUTEX.match(argument)
                first, rest = names.groups() if names is not None else ("", "")
                variable = self.outer_variable(first, owner) if first not in known and self.field_named(first, owner) is None else None

                if first in known or variable is not None:
                    root = known.get(first) or self.variable(variable)
                elif first and self.field_named(first, owner) is not None:
                    root = f"this.{self.name_on_way(self.field_named(first, owner))}"
                else:
                    self.give_up(cursor, f"the mutex {argument.strip() or 'without a name'} in a mark: it is no field, no parameter and no variable that is known here")
                    continue

                # One spelling for every way to the same mutex, whatever stands between the names
                found.add((".".join([root, *re.findall(r"\w+", rest)]), bool(is_shared)))

        return frozenset(found)

    def field_named(self, name: str, owner):
        """The field that a name means in the methods of a class."""

        if not name or owner is None:
            return None

        found = next((field for field in self.fields_of(owner) if field.spelling == name), None)
        return found or next(filter(None, (self.field_named(name, base.get_declaration()) for base in self.bases_of(owner))), None)

    def outer_variable(self, name: str, owner):
        """The static member of a class or the variable outside of every class that a name means there."""

        members = self.members_of(self.definition_of(owner)) if owner is not None and self.definition_of(owner) is not None else []
        found = next((child for child in members if child.kind == self.kinds.VAR_DECL and child.spelling == name), None)
        return found or self._outer_variables.get(name)

    def own_lock(self, item) -> str:
        """The way to the mutex that guards a field or a variable, from the object that has the field; empty for one without a mutex of its own."""

        kinds = self.kinds

        if item is None or item.kind not in (kinds.FIELD_DECL, kinds.VAR_DECL) or (item.kind == kinds.VAR_DECL and not self.outlives_calls(item)):
            return ""

        usr = self.key_of(item) or str(item.hash)

        if usr not in self._own_locks:
            declarations = {place.hash: place for place in (item, item.canonical, item.get_definition()) if place is not None}
            text = "\n".join(map(self.declaration_text, declarations.values()))
            marks = sorted({"".join(mark.split()) for mark in GUARDED_BY.findall(text)})
            self._own_locks[usr] = self.way_to_mutex(item, marks[0]) if marks else ""

            if len(marks) > 1:
                self.give_up(item, f"the mutexes {' and '.join(marks)} of {item.spelling}: guard it with one of them")
            if OBJECT_GUARDED_BY.search(text) is not None:
                self.give_up(item, f"the mark FO_TSA_PT_GUARDED_BY of {item.spelling}: guard a field of the object behind it, or the pointer with FO_TSA_GUARDED_BY")

        return self._own_locks[usr]

    def way_to_mutex(self, item, argument: str) -> str:
        names, owner = WAY_TO_MUTEX.match(argument), self.owner_of(item)
        owner = owner if owner is not None and owner.kind in self._class_kinds else None
        first, rest = names.groups() if names is not None else ("", "")
        variable = self.outer_variable(first, owner) if self.field_named(first, owner) is None else None

        field = self.field_named(first, owner)

        # The way is one word in the name of the field
        if variable is not None:
            return f"{self.variable(variable)}{''.join(rest.split())}"
        if item.kind != self.kinds.FIELD_DECL or field is None:
            self.give_up(item, f"the mutex {argument.strip()} of {item.spelling}: it is neither a field of the same object nor a variable of the file")
            return f"?{''.join(argument.split())}"

        return f"{self.name_on_way(field)}{''.join(rest.split())}"

    def name_on_way(self, field) -> str:
        """The name of a field on the way to a mutex; a mutex that hides one of a base class has its class before its name, because they are two."""

        owner = self.owner_of(field)
        is_mutex = field.type.get_canonical().get_declaration().spelling in MUTEXES
        is_hiding = is_mutex and any(self.field_named(field.spelling, base.get_declaration()) is not None for base in self.bases_of(owner))
        return f"{owner.spelling}::{field.spelling}" if is_hiding else field.spelling

    def has_own_lock(self, item) -> bool:
        """Whether a mutex of its own guards a field or a variable, so several threads meet there."""

        return bool(self.own_lock(item))

    def only_counts(self, value_type) -> bool:
        """Whether a set keeps nothing but handles of const entities, through which nobody can take their locks."""

        container = value_type.get_canonical()
        arguments = [container.get_template_argument_type(index) for index in range(container.get_num_template_arguments())]

        if not arguments or (len(arguments) > 1 and arguments[1].kind != self.ci.TypeKind.VOID and "allocator" not in arguments[1].spelling):
            return False

        handle = arguments[0].get_canonical()

        if handle.get_num_template_arguments() < 1:
            return False

        entity = handle.get_template_argument_type(0)
        return entity.is_const_qualified() and self.is_entity_class(entity.get_canonical().get_declaration())

    def declaration_text(self, cursor) -> str:
        """The marks around a name: the source from the end of the declaration before it to its first value or body, without comments and texts."""

        name, place = cursor.location.file.name, cursor.location.offset

        if name not in self._code:
            self._code[name] = SPEECH.sub(lambda found: b" " * len(found.group()), self.source(name))

        code, ends = self._code[name], b";{" if cursor.kind in self._function_kinds else b";{=,"
        start, depth, end = max(code.rfind(mark, 0, place) for mark in (b";", b"{", b"}")) + 1, 0, place

        while end < len(code) and (depth > 0 or code[end] not in ends):
            depth += (code[end] in b"([") - (code[end] in b")]")
            end += 1

        return code[start:end].decode("utf-8", "replace")

    def type_kind(self, value_type) -> str:
        """'entity' for one entity handle, 'list' for a container of handles, 'storage' for data under the lock of an entity,
        'engine' for the engine itself, 'function' for a function object or a lambda, 'scope' for a lock scope, else ''."""

        canonical = value_type.get_canonical()
        spelling = canonical.spelling
        found = self._kinds_of_types.get(spelling)

        if found is not None:
            return found

        self._kinds_of_types[spelling] = ""
        result = self._type_kind(canonical)
        self._kinds_of_types[spelling] = result
        return result

    def _type_kind(self, value_type) -> str:
        type_kinds = self.ci.TypeKind
        indirect = False

        while value_type.kind in (type_kinds.LVALUEREFERENCE, type_kinds.RVALUEREFERENCE, type_kinds.POINTER):
            indirect = True
            value_type = value_type.get_pointee()

        if value_type.kind in (type_kinds.CONSTANTARRAY, type_kinds.INCOMPLETEARRAY):
            return "list" if self.type_kind(value_type.element_type) in ("entity", "list") else ""

        declaration = value_type.get_declaration()

        if declaration.kind not in self._class_kinds:
            return ""
        if self.is_entity_class(declaration):
            return "entity" if indirect else ""
        if self.is_storage_class(declaration):
            return "storage"
        if self.locks_itself(declaration):
            return "engine"

        name = declaration.spelling
        count = value_type.get_num_template_arguments()

        if name in FUNCTION_OBJECTS or self.is_lambda(value_type):
            return "function"
        if name in LOCK_SCOPES:
            return "scope"

        if name in SMART_POINTERS and count > 0:
            target = value_type.get_template_argument_type(0).get_canonical().get_declaration()

            if target.kind not in self._class_kinds:
                return ""
            if target.spelling in LOCK_SCOPES:
                return "scope"

            return "entity" if self.is_entity_class(target) else "storage" if self.is_storage_class(target) else "engine" if self.locks_itself(target) else ""

        if name in CONTAINERS:
            for index in range(max(count, 0)):
                if self.type_kind(value_type.get_template_argument_type(index)) in ("entity", "list"):
                    return "list"

        return ""

    # Expressions

    def children(self, cursor) -> list:
        return [child for child in cursor.get_children() if not child.kind.is_reference()]

    def expressions(self, cursors) -> list:
        return [item for item in (self.expression(cursor) for cursor in cursors) if item is not None]

    def initial_value(self, cursor):
        value = self.initializer_of(cursor)

        # In a template only ``auto`` tells that braces around one value are that value itself
        if value is not None and value.kind == self.kinds.INIT_LIST_EXPR and cursor.type.get_canonical().kind == self.ci.TypeKind.AUTO and len(self.children(value)) == 1:
            value = self.children(value)[0]

        return self.expression(value) if value is not None else None

    def initializer_of(self, cursor):
        """The value that a declaration gives; constants in its type and the bounds of an array are expressions as well, and Clang shows them first."""

        value = next((child for child in reversed(self.children(cursor)) if child.kind.is_expression()), None)
        start, name = (value.extent.start, cursor.location) if value is not None else (None, None)

        # In a macro everything stands at one place
        if value is None or (start.file is not None and name.file is not None and start.file.name == name.file.name and start.offset < name.offset):
            return None
        if start.file is not None and self.source(start.file.name)[max(start.offset - 80, 0):start.offset].rstrip().endswith(b"["):
            return None

        return value

    def group(self, items: list):
        return items[0] if len(items) == 1 else ("other", items) if items else None

    def opaque(self, items: list):
        """A value computed from others: it says nothing about any of them when it is used as a condition."""

        return ("other", [*items, ("other", [])])

    def constant(self, cursor) -> bool | None:
        """What a null, a zero or a bool literal is as a condition; nothing for any other expression."""

        kinds = self.kinds

        while cursor is not None and cursor.kind in (kinds.PAREN_EXPR, kinds.UNEXPOSED_EXPR):
            cursor = next(iter(self.children(cursor)), None)

        if cursor is None or cursor.kind not in (kinds.CXX_NULL_PTR_LITERAL_EXPR, kinds.GNU_NULL_EXPR, kinds.CXX_BOOL_LITERAL_EXPR, kinds.INTEGER_LITERAL):
            return None

        token = next(iter(cursor.get_tokens()), None)
        text = token.spelling if token is not None else ""
        return False if cursor.kind in (kinds.CXX_NULL_PTR_LITERAL_EXPR, kinds.GNU_NULL_EXPR) or text in ("false", "0") else True if text == "true" else None

    def expression(self, cursor):
        kinds = self.kinds
        kind = cursor.kind

        if kind == kinds.CXX_THIS_EXPR:
            return ("var", "this")
        if kind == kinds.CXX_NEW_EXPR:
            if self.derives_from_entity(cursor.type.get_pointee().get_canonical().get_declaration()):
                self.give_up(cursor, "an entity that no factory makes")

            if not self.is_placed(cursor):
                self.judge_made_object(cursor, cursor.type.get_pointee())

            self.judge_way(cursor.type, cursor)
            return self.opaque(self.expressions(cursor.get_children()))
        if kind == kinds.DECL_REF_EXPR:
            return self.reference(cursor)
        if kind == kinds.MEMBER_REF_EXPR:
            base = self.expressions(self.children(cursor))
            referenced = self.member_at(cursor)
            quiet = referenced is not None and self.has_promise(cursor)
            guarded = self.guarded_field(referenced)
            guarded = (MUTABLE if cursor.hash in self._behind else READ_ONLY) + guarded if guarded and cursor.type.is_const_qualified() else guarded or self.unwatched_field(cursor, referenced)

            if cursor.hash in self._written and self.settled_field(referenced) and not self.has_own_lock(referenced):
                guarded = WRITTEN + self.settled_field(referenced)

            if referenced is None:
                self._open_calls += 1
                return ("member", self.open_name(cursor), base[0] if base else ("var", "this"), False, "", "", cursor.location.line, UNRESOLVED)

            if self.is_shared_variable(referenced) or self.has_own_lock(referenced) and referenced.kind == kinds.VAR_DECL:
                return self.shared_variable(referenced, cursor.location.line, guarded)
            if referenced.kind == kinds.VAR_DECL and referenced.type.get_canonical().get_declaration().spelling in MUTEXES:
                return ("var", self.variable(referenced))  # A mutex of the class and not of the object

            source = self.source_of(referenced)
            name, value_type = (cursor.spelling, cursor.type) if cursor.referenced is not None else (referenced.spelling, referenced.type)

            if source == "link" and name not in self.links:
                self.links[name] = self.lineage_behind(referenced.type.get_canonical().get_template_argument_type(0))
            if self.has_fixed_holder(referenced.type):
                self.fixed.add(name)
            if referenced.kind == kinds.FIELD_DECL:
                if referenced.hash not in self._borrowed_fields:
                    self._borrowed_fields[referenced.hash] = self.is_alias(referenced.type.get_canonical())
                    self.remember_ways(name, referenced.type, self.view_fields)
                if self._borrowed_fields[referenced.hash]:
                    self.borrowed.add(name)

                if guarded and not guarded.startswith(UNWATCHED):
                    self.insides[guarded.rsplit(" ", 1)[-1], self.key_of(referenced)] = self.insides_of(referenced.type)

            name = self.name_on_way(referenced) if referenced.kind == kinds.FIELD_DECL else name
            return ("member", name, base[0] if base else ("var", "this"), quiet, self.type_kind(value_type), guarded, cursor.location.line, source)
        if kind == kinds.CALL_EXPR:
            return self.call(cursor)
        if kind == kinds.ARRAY_SUBSCRIPT_EXPR:
            self.judge_step(cursor, next(iter(self.children(cursor)), None), is_index=True)
            items = self.expressions(cursor.get_children())
            return ("call", "", "operator[]", "array", items[0], items[1:], cursor.extent.start.line, self.type_kind(cursor.type)) if items else None
        if kind == kinds.UNARY_OPERATOR:
            operator = self.ci.conf.lib.clang_getCursorUnaryOperatorKind(cursor)

            if operator in UNARY_WRITES:
                self.mark_written(next(iter(cursor.get_children()), None), is_lent=operator == UNARY_ADDRESS)

            items = self.expressions(cursor.get_children())

            if operator == UNARY_ADDRESS:
                operand = next(iter(self.children(cursor)), None)
                self.lend_callbacks(operand)
                place = self.bare(operand)

                if place is not None and place.kind == kinds.DECL_REF_EXPR and place.referenced.kind in (kinds.VAR_DECL, kinds.PARM_DECL):
                    self.addressed.add(self.variable(place.referenced))
                elif place is not None and place.kind == kinds.DECL_REF_EXPR and place.referenced.kind == kinds.FIELD_DECL:
                    # A pointer to a field leads to that of any object
                    self.loose_classes.add(self.owner_of(place.referenced).spelling)
            if operator in UNARY_STEPS:
                self.judge_step(cursor, next(iter(self.children(cursor)), None))
            if operator == UNARY_NOT:
                return ("not", items[0] if items else None)
            if operator in UNARY_STEPS and items:
                return ("assign", items[0], self.opaque(items))
            if operator == UNARY_BEHIND and len(items) == 1 and self.is_view(cursor.type) and self.type_kind(cursor.type) == "" and not self.keeps_entities(cursor.type):
                # A new value for this is none for the pointer
                return ("other", items)

            return self.group(items)
        if kind == kinds.BINARY_OPERATOR:
            operator = self.ci.conf.lib.clang_getCursorBinaryOperatorKind(cursor)

            if operator == BINARY_ASSIGN:
                target, value = [*cursor.get_children(), None, None][:2]
                self.mark_written(target)
                self.judge_write(target, value=value)
                self.judge_way(target.type, value)

            children = list(cursor.get_children())
            items = [self.expression(child) for child in children]

            if operator in BINARY_OFFSETS:
                self.judge_step(cursor, cursor)
            if operator == BINARY_ASSIGN and self.opens_functions(children[0].type):
                self.lend_callbacks(children[-1])
            if len(items) == 2 and operator == BINARY_ASSIGN and self.is_way_to_value(children[0]):
                # The variable stays as it is, and the new value goes along it
                return ("assign", items[0], self.opaque([items[1], items[0]]))
            if len(items) == 2 and operator in (BINARY_AND, BINARY_OR, BINARY_ASSIGN):
                name = {BINARY_AND: "and", BINARY_OR: "or", BINARY_ASSIGN: "assign"}[operator]
                return (name, items[0], items[1])
            if len(items) == 2 and operator in (BINARY_EQUAL, BINARY_UNEQUAL):
                constants = [self.constant(child) for child in children]
                index = next((index for index, value in enumerate(constants) if value is not None and constants[1 - index] is None), None)

                # ``x == nullptr`` asks the same as ``!x``
                if index is not None and items[1 - index] is not None:
                    return items[1 - index] if (operator == BINARY_EQUAL) == constants[index] else ("not", items[1 - index])

            items = [item for item in items if item is not None]
            return self.group(items) if operator in (BINARY_COMMA, *BINARY_MEMBER_POINTERS) else self.opaque(items) if items else None
        if kind == kinds.COMPOUND_ASSIGNMENT_OPERATOR:
            self.mark_written(next(iter(cursor.get_children()), None))
            self.judge_step(cursor, next(iter(self.children(cursor)), None))
            items = self.expressions(cursor.get_children())
            return ("assign", items[0], self.opaque(items)) if items else None
        if kind == kinds.CONDITIONAL_OPERATOR:
            items = [self.expression(child) for child in cursor.get_children()]
            return ("cond", *items) if len(items) == 3 else self.group([item for item in items if item is not None])
        if kind == kinds.CXX_THROW_EXPR:
            if any(self.names_entities(child.type) for child in self.children(cursor)):
                self.give_up(cursor, "an exception that names an entity")

            value = next(iter(self.children(cursor)), None)
            return ("throw", self.expressions(cursor.get_children()), cursor.extent.start.line, self.exception_types(value.type) if value is not None else ())
        if kind == kinds.LAMBDA_EXPR:
            return self.lambda_expression(cursor)
        if kind in (kinds.INIT_LIST_EXPR, kinds.CXX_PAREN_LIST_INIT_EXPR):
            given = self.given_fields(cursor)

            for _name, fields, child in given:
                for field in fields:
                    self.mark_bound(field.type, [child])

            values = self.filled(cursor, cursor.type)
            value = self.record(cursor, given, values)
            value = value if value is not None else self.group([item for item in values if item is not None])

            for _name, fields, child in given:
                places = [cursor.type] if cursor.type.get_canonical().kind in self._arrays else [field.type for field in fields]

                if any(self.opens_functions(self.innermost(place)) for place in places):
                    self.lend_callbacks(child)

            return value
        if kind == kinds.CXX_BOOL_LITERAL_EXPR:
            token = next(iter(cursor.get_tokens()), None)
            return ("bool", token is not None and token.spelling == "true")
        if kind in (kinds.CXX_UNARY_EXPR, kinds.REQUIRES_EXPR):
            # Nothing runs in ``sizeof``, ``noexcept`` and a requirement
            return ("other", [])
        if kind == kinds.CXX_TYPEID_EXPR:
            # Only the type of the object tells whether the operand runs
            return ("cond", ("other", []), self.group(self.expressions(self.children(cursor))), ("other", []))
        if kind == kinds.CXX_CONST_CAST_EXPR and any(item.kind == kinds.MEMBER_REF_EXPR and (self.guarded_field(item.referenced) or self.settled_field(item.referenced)) for item in cursor.walk_preorder()):
            self.give_up(cursor, "a field of an entity that is const no more")
        if kind in self._casts:
            operand = next(iter(reversed(self.children(cursor))), None)

            if operand is not None and operand.kind == kinds.MEMBER_REF_EXPR:
                # A cast that reads no value is another name of the thing itself
                self.mark_written(operand, is_lent=True)
            if operand is not None and (self.is_alias(cursor.type.get_canonical()) or kind == kinds.CXX_REINTERPRET_CAST_EXPR) and self.is_hidden_object(operand.type, cursor.type):
                return self.hidden_object(self.expressions(self.children(cursor)), cursor.type)
        if kind in self._casts and self.is_raw_cast(cursor):
            return ("call", "", RAW_CAST, "", None, self.expressions(self.children(cursor)), cursor.extent.start.line, self.type_kind(cursor.type))

        return self.group(self.expressions(self.children(cursor)))

    def along(self, target, value):
        """The place that an assignment names; a raw pointer that leads there is shown like a handle, because it stays as it is."""

        operand = self.pointer_behind(target)

        if value is None or operand is None or not self.is_view(operand.type) or self.type_kind(target.type) != "":
            return value

        return ("call", "", "operator*", "ptr", value[1][0] if value[0] == "other" and len(value[1]) == 1 else value, [], target.extent.start.line, "")

    def pointer_behind(self, target):
        """The raw pointer that ``*pointer`` goes along."""

        while target.kind == self.kinds.PAREN_EXPR:
            target = next(iter(target.get_children()))

        is_behind = target.kind == self.kinds.UNARY_OPERATOR and self.ci.conf.lib.clang_getCursorUnaryOperatorKind(target) == UNARY_BEHIND
        return next(iter(target.get_children()), None) if is_behind else None

    def is_way_to_value(self, target) -> bool:
        """Whether an assignment writes along a raw pointer to something that leads nowhere itself."""

        operand = self.pointer_behind(target)
        return operand is not None and self.is_view(operand.type) and not self.is_view(target.type) and self.type_kind(target.type) == "" and not self.keeps_entities(target.type)

    def is_raw_cast(self, cursor) -> bool:
        """Whether a cast makes an entity of something whose type does not tell what it is."""

        if self.type_kind(cursor.type) not in ("entity", "list", "storage"):
            return False

        operand = next(iter(reversed(self.children(cursor))), None)
        source = operand.type.get_canonical() if operand is not None else None

        while source is not None and source.kind in (self.ci.TypeKind.LVALUEREFERENCE, self.ci.TypeKind.RVALUEREFERENCE, self.ci.TypeKind.POINTER):
            source = source.get_pointee()

        if source is None or source.kind == self.ci.TypeKind.NULLPTR:
            return False

        declaration = source.get_declaration()
        return declaration.kind not in self._class_kinds or declaration.get_definition() is None

    def given_fields(self, cursor) -> list[tuple]:
        """What braces have in them, each with the name of its field and all fields that it may be for."""

        children, fields = self.children(cursor), list(cursor.type.get_canonical().get_fields())
        named = [next((item.referenced for item in child.get_children() if item.kind == self.kinds.MEMBER_REF), None) for child in children]

        if len(children) == 1 and self.is_of_class(children[0], cursor.type.get_canonical().get_declaration()):
            return [(ANY_FIELD, [], children[0])]  # The whole object and not what one of its fields gets
        if not all(named):
            is_plain = len(children) <= len(fields) and not self.bases_of(cursor.type.get_canonical().get_declaration())
            named = fields if is_plain else [None] * len(children)

        return [(ANY_FIELD, fields, child) if field is None else (field.spelling, [field], child) for field, child in zip(named, children)]

    def filled(self, cursor, value_type) -> list:
        """The values in braces with the constructors and conversions that the compiler runs on them: Clang shows only what the source itself names."""

        canonical, children, result = value_type.get_canonical(), self.children(cursor), []
        declaration, is_known = canonical.get_declaration(), True

        # Round brackets show all that runs, and one object of the class itself is made right there or gets another name: a copy is a call
        if cursor.kind != self.kinds.INIT_LIST_EXPR or (len(children) == 1 and self.is_of_class(children[0], declaration)):
            return [self.expression(child) for child in children]

        for child, place in zip(children, self.places_in(canonical, len(children))):
            named = [item.referenced for item in child.get_children() if item.kind == self.kinds.MEMBER_REF]

            # ``.field = value``
            if named:
                child, place = self.children(child)[-1], named[-1].type
            if is_known and self.leaves_out_braces(child, place, declaration):
                is_known = False

                if not self.is_plain_record(canonical):
                    self.give_up(child, "braces that leave out the inner pair for one of the fields")

            result.append(self.converted(child, None) if not is_known else self.turned_into(child, place) if place is not None else self.expression(child))

        return result

    def is_plain_record(self, value_type) -> bool:
        """Whether nothing but numbers and text of its own fills a record, so that it makes no difference which value is for which field."""

        key = self.type_key(value_type)
        return self._is_plain(key) and not any(self.has_constructors(self._typed[item].get_declaration()) for item in self._inside(key) if item in self._typed)

    def places_in(self, canonical, count: int) -> list:
        """The types that so many values in braces are for, one after the other; nothing for those that have no place of their own."""

        declaration = canonical.get_declaration()

        if canonical.kind in self._arrays or declaration.spelling == "array":
            return [self.innermost(canonical)] * count
        if declaration.kind not in (*self._class_kinds, self.kinds.UNION_DECL):
            return [canonical] * count

        places = [*self.bases_of(declaration), *(field.type for field in canonical.get_fields())]
        return [*places, *[None] * count][:count]

    def innermost(self, value_type):
        """What the arrays in an array have in the end."""

        canonical = value_type.get_canonical()

        while canonical.kind in self._arrays or (canonical.get_declaration().spelling == "array" and canonical.get_num_template_arguments() > 0):
            canonical = (canonical.element_type if canonical.kind in self._arrays else canonical.get_template_argument_type(0)).get_canonical()

        return canonical

    def leaves_out_braces(self, cursor, place, owner) -> bool:
        """Whether a value goes to the first field of a record inside, because that record has no braces of its own."""

        # More values than places; a class of a library may have fields that nobody sees
        if place is None:
            return self.place(owner)[1] == "audited"

        wanted = place.get_canonical().get_declaration()

        if cursor.kind == self.kinds.INIT_LIST_EXPR or wanted.kind not in self._class_kinds or self.place(wanted)[1] != "audited" or self.has_constructors(wanted):
            return False

        return cursor.type.get_canonical().kind != self.ci.TypeKind.UNEXPOSED and not self.is_of_class(cursor, wanted) and not self.conversions_of(cursor.type, place)

    def turned_into(self, cursor, wanted):
        """A value in braces as the thing that it becomes there."""

        is_open, line = cursor.kind == self.kinds.INIT_LIST_EXPR, cursor.extent.start.line
        canonical, items = self.without_reference(wanted), self.children(cursor) if is_open else [cursor]
        declaration = canonical.get_declaration()

        if len(items) == 1 and self.is_of_class(items[0], declaration):
            return self.expression(items[0]) if self.is_alias(wanted.get_canonical()) else self.copied(items[0], canonical, line)
        # Inner braces have a type of their own only for a record or an array
        if is_open and cursor.type.kind != self.ci.TypeKind.VOID:
            return self.expression(cursor)
        if self.has_constructors(declaration):
            return self.built(canonical, items, line, self.object_kind(canonical))

        values = [self.converted(item, canonical) for item in items]
        return self.group([item for item in values if item is not None])

    def without_reference(self, value_type):
        canonical, kinds = value_type.get_canonical(), self.ci.TypeKind
        return canonical.get_pointee().get_canonical() if canonical.kind in (kinds.LVALUEREFERENCE, kinds.RVALUEREFERENCE) else canonical

    def is_of_class(self, cursor, declaration) -> bool:
        """Whether a value is an object of a class or of one that derives from it."""

        given = self.without_reference(cursor.type).get_declaration()
        return given.kind in self._class_kinds and declaration.kind in self._class_kinds and self.is_derived(given, declaration)

    def has_constructors(self, declaration) -> bool:
        """Whether braces call a constructor of a class of the project, instead of filling its fields one by one."""

        usr = self.key_of(declaration) if declaration.kind in self._class_kinds else ""

        if usr not in self._built_classes:
            definition = self.definition_of(declaration) if usr and self.place(declaration)[1] == "audited" else None
            names = {declaration.spelling, *(base.get_declaration().spelling for base in self.bases_of(declaration))} if definition is not None else set()
            self._built_classes[usr] = definition is not None and any(
                child.spelling.split("<")[0] == declaration.spelling if child.kind in self._function_kinds else child.kind == self.kinds.USING_DECLARATION and child.spelling.split("<")[0] in names
                for child in self.members_of(definition)
            )

        return self._built_classes[usr]

    def copied(self, cursor, wanted, line: int):
        """An object in braces that already is what they want: it is copied or moved, unless it is made right there."""

        value, declaration = self.expression(cursor), wanted.get_declaration()

        while cursor.kind in (self.kinds.UNEXPOSED_EXPR, self.kinds.PAREN_EXPR) and len(self.children(cursor)) == 1:
            cursor = self.children(cursor)[0]

        function = cursor.referenced if cursor.kind == self.kinds.CALL_EXPR else None
        result = function.result_type.get_canonical() if function is not None and function.kind in self._function_kinds else None

        if cursor.kind == self.kinds.CXX_FUNCTIONAL_CAST_EXPR or (result is not None and not self.is_alias(result)):
            return value

        name, kind = declaration.spelling, self.object_kind(wanted)
        written = [item for item in self.members_of(self.definition_of(declaration)) if self.is_own_copy(item)] if self.has_own_copy(declaration) else []

        for item in written:
            self.remember_callee(self.identity(item), name, name, item)
        if written:
            return self.any_of([("call", self.identity(item), name, name, None, [value], line, kind) for item in written])
        if not self.is_own_data(wanted):
            return value

        is_moved = result is not None and result.kind == self.ci.TypeKind.RVALUEREFERENCE
        key = f"{self.key_of(declaration)}@{'moved' if is_moved else 'copied'}"
        node = self.made_by(key, wanted, [value], line, kind)
        self.callees[key].update(hidden=True, copies=True, snapshot=self.is_snapshot(wanted), writes={0} if is_moved else set())
        return node

    @staticmethod
    def any_of(values: list) -> tuple:
        """One of several values, where nothing tells which one."""

        result = values[-1]

        for value in reversed(values[:-1]):
            result = ("cond", ("other", []), value, result)

        return result

    def conversions_of(self, value_type, wanted) -> list:
        """The functions that turn an object of the project into something else: the one for that very type, or all of them where none names it."""

        found = self.conversions_in(self.without_reference(value_type).get_declaration())
        exact = [item for item in found if wanted is not None and item.result_type.get_canonical() == self.without_reference(wanted)]
        return exact or found

    def conversions_in(self, declaration) -> list:
        usr = self.key_of(declaration) if declaration.kind in self._class_kinds and not is_nameless(declaration.spelling) else ""

        if usr not in self._conversions:
            definition = self.definition_of(declaration) if usr and self.place(declaration)[1] == "audited" else None
            own = [child for child in self.members_of(definition) if child.kind == self.kinds.CONVERSION_FUNCTION] if definition is not None else []
            self._conversions[usr] = [*own, *(item for base in (self.bases_of(declaration) if usr else ()) for item in self.conversions_in(base.get_declaration()))]

        return self._conversions[usr]

    def converted(self, cursor, wanted):
        """A value with the conversion that makes something else of it, or with any of them where only the compiler knows which one runs."""

        value, found = self.expression(cursor), self.conversions_of(cursor.type, wanted)
        # A class may take the object as it is
        is_open = wanted is None or wanted.kind == self.ci.TypeKind.VOID or wanted.get_declaration().kind in self._class_kinds
        calls = []

        for function in found:
            usr, name, parent = self.identity(function), self.name_of(function), function.semantic_parent.spelling
            self.remember_callee(usr, name, parent, function)
            calls.append(("call", usr, name, parent, value, [], cursor.extent.start.line, self.object_kind(function.result_type)))

            if self.is_template(function):
                self.give_up(cursor, f"a conversion of {parent}, a class template, that braces call")

        return self.any_of([*calls, value] if is_open else calls) if calls else value

    def record(self, cursor, given: list[tuple], values: list):
        """A braced record with entities or callbacks, so its fields can be followed back to the values they were built from."""

        declaration, fields = cursor.type.get_canonical().get_declaration(), list(cursor.type.get_canonical().get_fields())
        promised = {field.spelling for field in fields if "no_scripts" in self.annotations(field)}

        if declaration.kind not in (self.kinds.STRUCT_DECL, self.kinds.CLASS_DECL) or (declaration.get_num_template_arguments() > 0 and not promised):
            return None

        held = promised or {self.type_kind(field.type) for field in fields} & {"entity", "function"}

        # The fields of a closure have no names: a braced lambda is the lambda itself, like any other braced copy
        if not held or not all(field.spelling for field in fields) or any(child.type.get_canonical().get_declaration() == declaration for _name, _fields, child in given):
            return None

        return ("record", [(name, value) for (name, _fields, _child), value in zip(given, values)], sorted(promised | {ANY_FIELD} if promised else promised))

    def reference(self, cursor):
        referenced = cursor.referenced

        if referenced is None:
            return None

        kinds = self.kinds

        if self.outlives_calls(referenced) and self.template_of(referenced) is not None:
            # Only an instance of a class template knows the type of its static member
            self.judge_static_data(referenced.canonical)
        if self.is_shared_variable(referenced) or self.has_own_lock(referenced) and referenced.kind == kinds.VAR_DECL:
            return self.shared_variable(referenced, cursor.location.line, self.unwatched_field(cursor, referenced))
        if self.is_variable_template(referenced) and not self.is_lambda(cursor.type) and (self.type_kind(cursor.type) != "" or self.keeps_entities(cursor.type)):
            self.give_up(cursor, f"the variable template {referenced.spelling}")
        if referenced.kind in (kinds.VAR_DECL, kinds.PARM_DECL, kinds.UNEXPOSED_DECL) or "BINDING" in str(referenced.kind):
            name = self.variable(referenced)

            if "BINDING" in str(referenced.kind) or referenced.kind == kinds.UNEXPOSED_DECL:
                self.bindings.setdefault(name, self.object_kind(cursor.type))

            # An init-capture has no declaration statement: its initializer is found through the variable itself
            if referenced.kind == kinds.VAR_DECL and referenced.semantic_parent is not None and name not in self.captures and name not in self._declared:
                if referenced.semantic_parent.kind == kinds.CXX_METHOD and referenced.semantic_parent.spelling == "operator()":
                    self.captures[name] = ()
                    items = self.expressions(self.children(referenced))
                    self.captures[name] = (self.group(items), self.object_kind(referenced.type))
                    self.share_promise(referenced, [name], is_capture=True)

            return ("var", self._referents.get(name, name))
        if referenced.kind in self._function_kinds:
            if referenced.spelling.split("<")[0] in FACTORIES and self.place(referenced)[1] != "audited":
                self.give_up(cursor, f"the address of {referenced.spelling}, through which an object is made that no rule sees")

            self.take_function(referenced)
            self.take_template_arguments(cursor)
            owner = referenced.semantic_parent
            self.remember_callee(self.identity(referenced), self.name_of(referenced), owner.spelling if owner.kind != kinds.TRANSLATION_UNIT else "", referenced)
            return "function", self.identity(referenced)
        if referenced.kind == kinds.FIELD_DECL and "no_scripts" in self.annotations(referenced):
            self.give_up(cursor, f"a pointer to the field {referenced.spelling}, which promises callbacks without scripts")
        if referenced.kind == kinds.FIELD_DECL and self.is_storage_class(self.owner_of(referenced)):
            self.give_up(cursor, f"a pointer to the field {self.owner_of(referenced).spelling}::{referenced.spelling}, through which anybody may use it")

        return None

    def is_variable_template(self, cursor) -> bool:
        """Whether a name stands for an instance of a variable template, of which Clang shows neither the type nor the value; in a function such a name is one of a structured binding."""

        owner = cursor.semantic_parent
        return cursor.kind == self.kinds.UNEXPOSED_DECL and owner is not None and owner.kind not in self._function_kinds and self.place(cursor)[1] == "audited"

    def take_function(self, cursor) -> None:
        """Remember a function that somebody may call through a pointer."""

        usr = self.identity(cursor)

        if usr not in self.taken:
            self.taken.add(usr)
            self.await_instance(usr, cursor, self.template_of(cursor))

    def take_functions(self, cursor) -> None:
        """The same for all that an expression outside every body names or calls: nobody reads where it runs."""

        kinds = self.kinds

        for item in cursor.walk_preorder():
            if item.kind == kinds.LAMBDA_EXPR:
                self.stray_lambdas.add((self.place(item)[0], item.extent.start.line))
            elif item.kind in (kinds.DECL_REF_EXPR, kinds.MEMBER_REF_EXPR, kinds.CALL_EXPR):
                referenced = item.referenced

                if referenced is not None and referenced.kind in self._function_kinds and self.place(referenced)[1] == "audited":
                    self.take_function(referenced)

                    if item.kind == kinds.CALL_EXPR:
                        self.call_outside(referenced, item)

    def call_outside(self, function, cursor) -> None:
        """Remember a function that runs although no tree shows its call."""

        usr = self.identity(function)
        self.remember_callee(usr, self.name_of(function), function.semantic_parent.spelling, function)
        self.outside.add((self.place(cursor)[0], cursor.extent.start.line or cursor.location.line, usr))

    def take_template_arguments(self, callee) -> None:
        """And for the functions that a name gives to its template, which may call them."""

        kinds = self.kinds

        while callee is not None and callee.kind in (kinds.PAREN_EXPR, kinds.UNEXPOSED_EXPR):
            callee = next(iter(self.children(callee)), None)

        if callee is not None and callee.kind in (kinds.DECL_REF_EXPR, kinds.MEMBER_REF_EXPR):
            items = self.children(callee)

            # The object of a method comes first
            if callee.kind == kinds.MEMBER_REF_EXPR and items and items[0].extent.start == callee.extent.start:
                items = items[1:]

            for item in items:
                while item is not None and item.kind in (kinds.PAREN_EXPR, kinds.UNEXPOSED_EXPR, kinds.UNARY_OPERATOR):
                    item = next(iter(self.children(item)), None)

                if item is not None and (item.kind == kinds.LAMBDA_EXPR or (item.kind == kinds.DECL_REF_EXPR and item.referenced is not None and item.referenced.kind in self._function_kinds)):
                    self.take_functions(item)

    # Variables that outlive every call

    def outlives_calls(self, cursor) -> bool:
        """Whether a variable belongs to a namespace, a class or a thread, or is a static one of a function."""

        kinds = self.kinds

        # An instance of a variable template and a structured binding have no kind of their own, but like every variable a storage class
        if cursor.kind != kinds.VAR_DECL and (cursor.kind != kinds.UNEXPOSED_DECL or cursor.storage_class == self.ci.StorageClass.INVALID):
            return False
        if cursor.storage_class in (self.ci.StorageClass.STATIC, self.ci.StorageClass.EXTERN) or cursor.tls_kind != self.ci.TLSKind.NONE:
            return True

        parent = cursor.semantic_parent
        return parent is not None and parent.kind in (kinds.TRANSLATION_UNIT, kinds.NAMESPACE, kinds.LINKAGE_SPEC, *self._class_kinds)

    def is_shared_variable(self, cursor) -> bool:
        """Whether such a variable leads to entities or callbacks."""

        return cursor.kind == self.kinds.VAR_DECL and self.outlives_calls(cursor) and (self.type_kind(cursor.type) != "" or self.keeps_entities(cursor.type))

    def may_let_go(self, cursor) -> bool:
        """Whether a change of such a variable may end something that a function still uses: what is in a list, a text or a function object, or behind a handle."""

        if not self.outlives_calls(cursor) or (self.is_constant(cursor.type) and not self.unsettled_parts(cursor.type, is_shared=True)):
            return False

        inside = {self.innermost(item).get_declaration().spelling for item in self.types_inside(cursor.type)}
        return not inside.isdisjoint(CONTAINERS | OWNERS | FUNCTION_OBJECTS | {"basic_string"})

    def is_constant(self, value_type) -> bool:
        """Whether nobody can put another value into an object, or into an array of some; what is behind a handle may change all the same."""

        return value_type.get_canonical().is_const_qualified() or self.innermost(value_type).is_const_qualified()

    def shared_variable(self, cursor, line: int, guarded: str = "") -> tuple:
        """It is like a field of an object that every thread knows: what it names may change between any two statements."""

        if self.is_alias(cursor.type.get_canonical()):
            self.borrowed.add(cursor.spelling)
        if self.may_let_go(cursor):
            self.kept_lists.add(cursor.spelling)

        return ("member", cursor.spelling, ("other", []), "no_scripts" in self.annotations(cursor), self.type_kind(cursor.type), guarded, line, "shared")

    def judge_shared_variable(self, cursor) -> None:
        """Such a variable has to keep its entities in memory, and only one thread at a time may change it."""

        # A lambda without captures is nothing but its code
        if not self.outlives_calls(cursor) or (self.is_lambda(cursor.type) and not self.fields_of(cursor.type.get_canonical().get_declaration())):
            return

        if self.lent_places(cursor.type) or self.is_part(cursor.type) or (self.keeps_entities(cursor.type) and not self.is_for_one_thread(cursor)):
            owner = cursor.semantic_parent
            name = f"{owner.spelling}::{cursor.spelling}" if owner is not None and owner.kind in self._class_kinds else cursor.spelling
            self.loose_variables.add((self.place(cursor)[0], cursor.location.line, name))

    def is_for_one_thread(self, cursor) -> bool:
        """Whether threads cannot meet at a variable that outlives every call: nobody changes it, each has its own, or it is locked."""

        value_type = self.innermost(cursor.type)
        named = value_type.get_pointee() if value_type.kind in (self.ci.TypeKind.LVALUEREFERENCE, self.ci.TypeKind.RVALUEREFERENCE) else value_type
        is_constant = named.is_const_qualified() or cursor.type.get_canonical().is_const_qualified()
        return cursor.tls_kind != self.ci.TLSKind.NONE or is_constant or value_type.get_declaration().spelling in SYNCHRONIZED_TYPES or self.has_own_lock(cursor)

    def judge_static_data(self, cursor) -> None:
        """Data that all entities of a class have in common are under the lock of none of them, and others need one as well."""

        if not self.outlives_calls(cursor) or self.has_own_lock(cursor):
            return
        if cursor != cursor.canonical and self.place(cursor.canonical)[1] == "audited":
            return  # Its first declaration speaks for all of them
        if cursor.tls_kind != self.ci.TLSKind.NONE:
            if cursor.spelling.startswith("["):
                # What lasts between calls is known by the name of its variable
                self.give_up(cursor, "names for the parts of a thread_local object")

            return

        # The engine settles when an object of FO_GLOBAL_DATA is there, and nobody who uses what is in it
        value_type, handle = cursor.type, self.innermost(cursor.type)
        owner = handle.get_declaration().semantic_parent

        if owner is not None and owner.spelling == GLOBAL_DATA and handle.get_num_template_arguments() > 0:
            value_type = handle.get_template_argument_type(0)

        found = self.unsettled_parts(value_type, is_shared=True)

        if not found:
            return

        owner = cursor.semantic_parent

        while owner is not None and owner.kind not in self._class_kinds:
            owner = owner.semantic_parent if owner.kind in self._function_kinds else None

        is_of_entity = owner is not None and (self.is_storage_class(owner) or self.is_entity_class(owner))
        parts = f"with {', '.join(sorted(found - {''}))} in it" if found != {""} else "with what it leads to" if self.is_constant(value_type) else ""
        what = f"the static variable {cursor.spelling}, which {f'every {owner.spelling} has' if is_of_entity else 'all threads have'} in common{parts and f', {parts}'}"
        # Whoever has written const already needs another advice
        cure = "make all that it leads to const as well, and a class with virtual methods final, or make it thread_local" if self.is_constant(value_type) else "make it const, thread_local or atomic"
        self.give_up(cursor, f"{what}; {cure}, or name its mutex with FO_TSA_GUARDED_BY")

    def is_defined(self, declaration) -> bool:
        return self.definition_of(declaration) is not None

    def lambda_expression(self, cursor):
        kinds = self.kinds
        start = cursor.extent.start
        key = self.namesake(self.lambda_key(start), cursor)
        values = self.captured_values(cursor)

        for operator in self.call_operators(cursor.type.get_canonical().get_declaration()):
            self.closures.setdefault(self.identity(operator), set()).add(key)

        # An instance of a generic lambda is known only by the place of the lambda
        if len(self._namesakes[self.lambda_key(start)]) > 1 and self.is_generic(cursor):
            self.give_up(cursor, "a generic lambda beside another lambda in one macro call")
        if key not in self.lambdas:
            # The instances of a generic lambda are read once a call shows what it is given
            entry = {
                "params": [], "body": None, "line": start.line, "path": self.place(cursor)[0], "deferred": False, "open": False, "instances": {},
                "pattern": "", "range": (start.offset, cursor.extent.end.offset), "outputs": self.outputs(cursor), "copied": self.copied_variables(cursor),
                "keepers": self.keepers(cursor), "lent": self.lent_captures(cursor), "mutexes": frozenset(),
            }
            self.lambdas[key] = entry
            before, operators = self._open_calls, self.call_operators(cursor.type.get_canonical().get_declaration())
            result, self._result = self._result, operators[0].result_type if len(operators) == 1 else None
            self._copies.append((*entry["range"], entry["copied"]))

            for child in cursor.get_children():
                if child.kind == kinds.PARM_DECL:
                    entry["params"].append((self.variable(child), self.object_kind(child.type)))
                    self.remember_origin(entry["params"][-1][0], child)

                    if "no_scripts" in self.annotations(child):
                        self.give_up(child, "a promise of a parameter of a lambda, which whoever calls the lambda may not know")
                elif child.kind == kinds.COMPOUND_STMT:
                    header = self.header_text(cursor, child).decode("utf-8", "replace")
                    entry["deferred"], entry["mutexes"] = DEFERRED.search(header) is not None, self.held_by_lambda(cursor, header, entry["params"])
                    entry["body"] = self.statement(child)

            if entry["body"] is None:
                self.give_up(cursor, "a lambda whose body no proof can follow")

            self._result = result
            self._copies.pop()
            entry["open"] = self._open_calls > before or self.is_generic(cursor)

        return ("lambda", key, values) if values else ("lambda", key)

    def held_by_lambda(self, cursor, header: str, parameters: list) -> frozenset[tuple[str, bool]]:
        """The same for a lambda, which knows the variables around it as well."""

        if HELD_BY_CALLER.search(header) is None:
            return frozenset()

        used = (item.referenced for item in cursor.walk_preorder() if item.kind in (self.kinds.DECL_REF_EXPR, self.kinds.VARIABLE_REF) and item.referenced is not None)
        known = {item.spelling: self.variable(item) for item in used if item.kind in (self.kinds.VAR_DECL, self.kinds.PARM_DECL)}
        known = {name: self._referents.get(variable, variable) for name, variable in known.items()}
        return self.held_mutexes(cursor, header, HELD_BY_CALLER, {**known, **{name.split("@")[0]: name for name, _kind in parameters}}, self._owner)

    def call_operators(self, declaration) -> list:
        """What a call of a lambda runs, by the class that the compiler has made for it."""

        return [child for child in declaration.get_children() if child.kind in self._function_kinds and child.spelling.startswith("operator()")]

    def is_generic(self, cursor) -> bool:
        kinds = (self.kinds.TEMPLATE_TYPE_PARAMETER, self.kinds.TEMPLATE_NON_TYPE_PARAMETER, self.kinds.TEMPLATE_TEMPLATE_PARAMETER)
        return any(child.kind in kinds or (child.kind == self.kinds.PARM_DECL and "auto" in child.type.spelling) for child in cursor.get_children())

    def copied_variables(self, cursor) -> tuple[bool, frozenset[str]]:
        """Which variables a lambda has copies of, by their names in the source: these alone, or with a true first part all but these."""

        start = cursor.extent.start
        text = self.source(start.file.name)[start.offset:cursor.extent.end.offset]

        # In a macro nobody knows what stands there
        if not text.startswith(b"["):
            return True, frozenset()

        items, depth, first = [], 0, 1

        for match in BRACKETS.finditer(text):
            token = match.group()
            depth += (token in (b"(", b"[", b"{")) - (token in (b")", b"]", b"}"))

            if depth == 0 or (token == b"," and depth == 1):
                items.append(text[first:match.start()].strip().decode())
                first = match.end()
            if depth == 0:
                break

        # A capture with a value of its own is another variable
        named = [item for item in items if "=" not in item]
        others = frozenset(item[1:].strip() for item in named if item.startswith("&") and item != "&")
        return (False, frozenset(item for item in named if not item.startswith("&"))) if "&" in items else (True, others)

    def keepers(self, cursor) -> frozenset[str]:
        """The variables of a lambda that keep the object whose method creates it, or can tell whether the object is still there."""

        captured = [child.referenced for child in cursor.get_children() if child.kind == self.kinds.VARIABLE_REF and child.referenced is not None]
        return frozenset(self.variable(item) for item in captured if item.kind == self.kinds.VAR_DECL and self.is_own_handle(self.initial_value(item)))

    @staticmethod
    def is_own_handle(value) -> bool:
        """Whether a value is a handle of the object itself, or a copy of one."""

        while isinstance(value, tuple) and value and (value[0] == "other" and len(value[1]) == 1 or value[0] == "call" and value[4] is None and len(value[5]) == 1):
            value = value[1][0] if value[0] == "other" else value[5][0]

        return isinstance(value, tuple) and value[:1] == ("call",) and value[2] in SELF_HANDLES and value[4] == ("var", "this")

    def lent_captures(self, cursor) -> dict[str, bool | tuple]:
        """The captures of a lambda that only lead to something, by their names."""

        found = {}

        for field in self.fields_of(cursor.type.get_canonical().get_declaration()):
            lent = self.lent_by(field.type)
            self.loose_classes |= self.kept_classes(field.type)[1]

            if lent is not None:
                name = self.capture_name(cursor, field.location)
                # In a macro all captures stand at the same place
                found[name if name not in found else f"{name}@{len(found)}"] = lent

        return found

    def capture_name(self, cursor, place) -> str:
        """How the source calls what a lambda has in a field; where ``this`` comes with all others, the first member that needs it stands there."""

        word = WORD.match(self.source(place.file.name), place.offset) if place.file is not None else None
        name = word.group().decode() if word is not None else "capture"
        is_member = name != "this" and any(item.kind == self.kinds.MEMBER_REF_EXPR and item.spelling == name and item.location == place for item in cursor.walk_preorder())
        return "this" if is_member else name

    def lent_by(self, value_type) -> bool | tuple | None:
        """What a captured value leads to without keeping it there: true for an entity or a part of one, false for a value without a class of the project, nothing for a value that has all it needs.

        For any other object there are its class with all bases, the key of that class, and whether it has a handle of an entity.
        """

        if self.lent_places(value_type):
            return True
        if value_type.get_canonical().kind == self.ci.TypeKind.LVALUEREFERENCE:
            return False

        whole = value_type.get_canonical()
        pending, seen = [whole], set()

        while pending:
            item = pending.pop()
            target = self.lent_object(item)
            declaration = target.get_canonical().get_declaration() if target is not None else None

            if target is None:
                # An object behind a handle lives by the rules of its own class
                is_followed = item.spelling not in seen and item.get_declaration().spelling not in KEEPING_HANDLES | VALUE_CLASSES
                seen.add(item.spelling)
                pending.extend(part.get_canonical() for part in (self.kept_parts(item) if is_followed else ()))
            elif self.is_own_class(declaration):
                if item is whole:
                    return self.classes_of(declaration), self.key_of(declaration), self.names_entity(target)
                if self.names_entity(target):
                    return True
            elif declaration.spelling in CONTAINERS | SYNCHRONIZED_TYPES | ONCE_FOR_ALL | {"basic_string"} or (declaration.kind not in self._class_kinds and target.get_canonical().kind != self.ci.TypeKind.FUNCTIONPROTO):
                # Nobody knows whose number, text, list or flag a pointer leads to
                return False

        return None

    def names_entity(self, value_type) -> bool:
        """Whether an object has a handle of an entity, or of a part of one, in any of its fields."""

        return any(self.type_kind(item) in ("entity", "list", "storage") and not self.is_own_data(item) for item in self.types_inside(value_type))

    def classes_of(self, declaration) -> tuple[str, ...]:
        return (declaration.spelling, *dict.fromkeys(name for base in self.bases_of(declaration) for name in self.classes_of(base.get_declaration())))

    def remember_home(self, value_type, owner) -> None:
        """Who has the objects of a class of the project, so that it can be told how long they stay: another object, a call or a thread, or nobody that ever ends."""

        if owner.kind == self.kinds.VAR_DECL:
            home = () if self.outlives_calls(owner) and owner.tls_kind == self.ci.TLSKind.NONE else ("",)
        else:
            is_endless = self.locks_itself(owner) or (self._derives_from_session_class(owner) and not self.may_be_released(owner))
            home = () if is_endless else self.classes_of(owner)

        alone, loose = self.kept_classes(value_type)
        self.loose_classes |= loose

        for name in alone | loose:
            self.homes.setdefault(name, set()).add(home)

    def kept_classes(self, value_type) -> tuple[set[str], set[str]]:
        """The classes of the project whose objects a value keeps: those that stand alone behind a handle, and those that are copied and moved together with the value."""

        alone, loose, pending, seen = set(), set(), [(value_type.get_canonical(), False)], set()

        while pending:
            item, is_alone = pending.pop()
            declaration = item.get_declaration()

            if self.is_own_class(declaration):
                (alone if is_alone else loose).add(declaration.spelling)
            elif item.spelling not in seen:
                seen.add(item.spelling)
                pending.extend((part.get_canonical(), declaration.spelling in KEEPING_HANDLES - {"unique_arr_ptr"}) for part in self.kept_parts(item))

        return alone, loose

    def captured_values(self, cursor) -> list:
        """What the captures of a lambda call at the moment when it is created; copies of variables call nothing of interest."""

        kinds, found = self.kinds, []

        for child in cursor.get_children():
            variable = child.referenced if child.kind == kinds.VARIABLE_REF else None

            # A variable that the capture itself declares stands right where it is named
            if variable is not None and variable.kind == kinds.VAR_DECL and variable.location == child.location:
                self.mark_bound(variable.type, self.children(variable))
                self.judge_way(variable.type, self.initializer_of(variable))
                found.extend(item for item in self.expressions(self.children(variable)) if self.calls_project(item) or self.uses_data(item))

        return found

    def calls_project(self, node) -> bool:
        """Whether an expression calls a function of the project, or one that is known only when it runs."""

        pending = [node]

        while pending:
            item = pending.pop()

            if isinstance(item, tuple) and item and item[0] == "call" and (not item[1] or item[2] in FACTORIES or self.callees[item[1]]["owner"] == "audited" or self.callees[item[1]]["counts"]):
                return True
            if isinstance(item, (tuple, list)):
                pending.extend(child for child in item if isinstance(child, (tuple, list)))

        return False

    def uses_data(self, node) -> bool:
        """Whether an expression reads a field that only the lock of its entity protects, or changes a variable."""

        pending = [node]

        while pending:
            item = pending.pop()

            if isinstance(item, tuple) and item and (item[0] == "assign" or (item[0] == "member" and item[5])):
                return True
            if isinstance(item, (tuple, list)):
                pending.extend(child for child in item if isinstance(child, (tuple, list)))

        return False

    def lambda_key(self, location) -> str:
        return f"lambda@{location.line}:{location.column}:{location.offset}{self.suffix_at(location)}"

    def header_text(self, cursor, body) -> bytes:
        """Source between the start of a lambda or a loop and its body."""

        return self.source(cursor.extent.start.file.name)[cursor.extent.start.offset:body.extent.start.offset]

    def source(self, name: str) -> bytes:
        if name not in self._bytes:
            self._bytes[name] = Path(name).read_bytes()

        return self._bytes[name]

    def call(self, cursor):
        kinds = self.kinds
        referenced = cursor.referenced
        children = self.children(cursor)
        line = cursor.extent.start.line
        returns = self.type_kind(cursor.type)

        if returns == "storage" and referenced is not None and referenced.kind in self._function_kinds:
            returns = self.object_kind(referenced.result_type if referenced.kind != kinds.CONSTRUCTOR else cursor.type)

        # Nobody computes what stands in the parentheses of ``decltype``
        if self.is_unevaluated(cursor):
            return ("other", [])

        self.take_template_arguments(children[0] if children else None)
        arguments = [argument for argument in cursor.get_arguments() if argument is not None]

        # For ``steps[index]()`` Clang names what has computed the pointer, and not what runs
        if self.is_computed(cursor, children[0] if children else None):
            self.mark_given(children[0].type, arguments)
            return ("call", "", "operator()", "function", self.expression(children[0]), [self.expression(item) for item in arguments], line, returns)
        if referenced is None:
            if children and self.is_member_pointer(children[0]):
                # Which method runs nobody knows, so the object is one more thing that some function gets
                pointed = children[0]

                while pointed.kind != kinds.BINARY_OPERATOR:
                    pointed = next(iter(pointed.get_children()))

                item, pointer = self.children(pointed)
                return ("call", "", "operator()", "function", self.expression(pointer), [self.expression(item), *self.expressions(children[1:])], line, returns)

            return self.open_call(cursor, children, line, returns)

        # A call through a function pointer: the callee is a variable, not a function
        if referenced.kind in (kinds.VAR_DECL, kinds.PARM_DECL, kinds.FIELD_DECL, kinds.UNEXPOSED_DECL) or "BINDING" in str(referenced.kind):
            target = self.expression(children[0]) if children else None
            given = referenced.type.get_canonical().get_declaration()

            # In a template Clang names the object of a library algorithm, and not the call operator of its class
            parent = given.spelling if given.kind in self._class_kinds and self.place(referenced)[1] == "external" else "function"
            self.mark_given(referenced.type, arguments)
            return ("call", "", "operator()", parent, target, [self.expression(item) for item in arguments], line, returns)

        if referenced.kind == kinds.TEMPLATE_NON_TYPE_PARAMETER:
            target = ("member", referenced.spelling, ("other", []), False, "function", "", line, "")
            return ("call", "", "operator()", "function", target, [self.expression(item) for item in arguments], line, returns)

        usr = self.identity(referenced)
        name = self.name_of(referenced)
        parent_cursor = referenced.semantic_parent

        # A pointer to the function of a lambda runs the lambda
        if referenced.kind == kinds.CONVERSION_FUNCTION and children and parent_cursor is not None and is_nameless(parent_cursor.spelling):
            return self.expression(next(iter(self.children(children[0])), children[0]))

        # So does a copy of it
        if referenced.kind == kinds.CONSTRUCTOR and is_nameless(parent_cursor.spelling) and len(arguments) == 1:
            return self.expression(arguments[0])
        if len(arguments) == 1 and self.turns_iterator(referenced, arguments[0]):
            return self.expression(arguments[0])
        if referenced.kind == kinds.CONSTRUCTOR and parent_cursor.spelling in LOCK_SCOPES and not self._scope_allowed:
            self.give_up(cursor, f"a {parent_cursor.spelling} that is no local variable")

        self._scope_allowed = False
        parent = parent_cursor.spelling if parent_cursor is not None and parent_cursor.kind != kinds.TRANSLATION_UNIT else ""

        # Without the variable that it was made for, a lambda is a function object like any other
        parent = "function" if name == "operator()" and is_nameless(parent) else self.called_class(children[0], parent) if name == "operator()" and children else parent
        is_member = referenced.kind in (kinds.CXX_METHOD, kinds.CONVERSION_FUNCTION, kinds.DESTRUCTOR) or (
            referenced.kind == kinds.FUNCTION_TEMPLATE and parent_cursor is not None and parent_cursor.kind in self._class_kinds)
        target = None

        if is_member:
            changes = self.changes_object(referenced, name, parent)
            # Clang puts the object of a conversion below the name of the conversion, like that of any other method
            is_named = referenced.kind == kinds.CONVERSION_FUNCTION and self.place(referenced)[1] == "audited"

            if name.startswith("operator") and children and not is_named:
                if name == "operator=" and arguments:
                    self.judge_way(children[0].type, arguments[-1])
                if changes:
                    self.mark_written(children[0], is_lent=name in ACCESSORS)
                    self.judge_change(name, parent_cursor, children[0], [argument for argument in arguments if argument != children[0]])

                target = self.expression(children[0])
                target = self.along(children[0], target) if name == "operator=" else target
                arguments = [argument for argument in arguments if argument != children[0]]
            else:
                # A field among the arguments of a static method is no object of it
                places = children[:1] if referenced.is_static_method() else children
                probe = next((child for child in places if child.kind == kinds.MEMBER_REF_EXPR), places[0] if places else None)

                while probe is not None and probe.kind != kinds.MEMBER_REF_EXPR:
                    probe = next(iter(probe.get_children()), None)

                if probe is not None:
                    if changes:
                        self.mark_written(next(iter(self.children(probe)), None), is_lent=name in ACCESSORS)
                        self.judge_change(name, parent_cursor, next(iter(self.children(probe)), None), arguments)

                    base = self.expressions(self.children(probe))
                    target = base[0] if base else ("var", "this")

                    if self.is_passing(next(iter(self.children(probe)), None)):
                        self.passing.add((self.place(cursor)[0], line, usr))
                elif not referenced.is_static_method():
                    target = ("var", "this")

        is_apart = name == "Fire" and parent == EVENT_CLASS and not (isinstance(target, tuple) and (target[0] == "member" or target == ("var", "this")))

        if is_apart or any(argument.type.get_canonical().get_declaration().spelling == EVENT_CLASS for argument in arguments):
            # The scripts of an event get its entity, and only the field tells whose event that is
            self.give_up(cursor, "an event that has another name than that of its field")

        given, is_new = None, usr not in self.callees
        created = self.created_type(referenced) if name in FACTORIES else None

        if created is not None:
            self.judge_made_object(cursor, created)
            given = self.given_to(created, arguments, line) if self.is_own_class(created.get_declaration()) and not self.has_constructors(created.get_declaration()) else None
            self.await_constructors(cursor, created.get_declaration())
        if any(item.type.get_canonical().get_declaration().spelling.startswith("in_place") for item in arguments) and any(self.lent_places(item.type) for item in arguments):
            self.give_up(cursor, "an object that a library makes in place around a pointer to an entity")

        self.mark_arguments(referenced, arguments)
        self.judge_function_objects(referenced, parent_cursor, name, arguments)
        self.judge_outputs(referenced, name, arguments)
        self.judge_gifts(cursor, referenced, name, created)

        if name == "reinterpret_as" and is_member and self.is_hidden_object(parent_cursor.type, cursor.type):
            target = self.hidden_object([target], cursor.type)
        if self.place(referenced)[1] != "audited" and (arguments or children):
            self.judge_iterator(cursor, name, children, arguments)
            self.judge_writer(cursor, referenced, name, arguments)
            # Whoever gets an object itself may copy it
            self.loose_classes.update(*(self.kept_classes(item.type)[1] for item in arguments))
        if (name in FUNCTION_ADAPTERS and self.place(referenced)[1] == "external") or (self.place(referenced)[1] != "audited" and parent not in SCRIPT_REGISTRATION and any(map(self.is_method_pointer, arguments))):
            self.give_up(cursor, f"a function that {name} runs, or makes another one of")

        if is_member and name in CONTAINER_WRITES:
            declaration = self.element_behind(self.container_of(cursor), arguments[-1]) if arguments else None

            if declaration is not None and not self.has_own_copy(declaration):
                # An optional value is that one element, so its name tells more than that of a list
                name = COPYING.get(name, name) if parent != "optional" else name
            elif declaration is not None or name in BUILDING:
                given = self.built_element(cursor, arguments, line)

        self.remember_callee(usr, name, parent, referenced)

        if is_new and arguments and given is None and self.place(referenced)[1] != "audited" and not (created is not None and self.is_own_class(created.get_declaration())):
            self.callees[usr]["makes"] = self.made_unseen(referenced)

        return ("call", usr, name, parent, target, given or [self.expression(item) for item in arguments], line, returns)

    def container_of(self, cursor):
        """The type of the object that a method of a library is called on: a base of a container may declare the method."""

        member = next((item for item in self.children(cursor) if item.kind == self.kinds.MEMBER_REF_EXPR), None)
        whole = next(iter(self.children(member)), None) if member is not None else None

        while whole is not None and whole.kind in (self.kinds.UNEXPOSED_EXPR, self.kinds.PAREN_EXPR) and len(self.children(whole)) == 1:
            whole = self.children(whole)[0]

        return self.behind(whole.type if whole is not None else cursor.referenced.semantic_parent.type).get_canonical()

    def called_class(self, cursor, parent: str) -> str:
        """The class of a function object; a library may declare its call operator in a base."""

        while cursor is not None:
            name = cursor.type.get_canonical().get_declaration().spelling

            if name in FUNCTION_OBJECTS:
                return name

            cursor = next(iter(self.children(cursor)), None) if cursor.kind in (self.kinds.PAREN_EXPR, self.kinds.UNEXPOSED_EXPR) else None

        return parent

    def is_method_pointer(self, cursor) -> bool:
        """Whether a value names a method, which whoever gets it runs on an object that nobody sees."""

        given = cursor.type.get_canonical()
        return given.kind == self.ci.TypeKind.MEMBERPOINTER and given.get_pointee().get_canonical().kind == self.ci.TypeKind.FUNCTIONPROTO

    def judge_change(self, name: str, owner, cursor, arguments: list) -> None:
        """A method that changes a handle, a list or a record; what a method of an entity changes needs the lock of the entity."""

        if cursor is not None and name.removesuffix(OWN_NAME) not in ACCESSORS and not self.is_object(owner.type):
            value = arguments[0] if name == "operator=" and arguments else None
            self.judge_write(cursor, self.is_alias(cursor.type.get_canonical()), value=value, is_shown=name == "get_pp")

    def judge_outputs(self, function, name: str, arguments: list) -> None:
        """The same for whatever a function may put into the variables of its caller."""

        is_known = self.place(function)[1] == "audited"

        if name in LOOKERS | BUILDING and not is_known:
            return

        for argument, value_type in zip(arguments, self.parameter_types(function)):
            canonical = value_type.get_canonical()
            is_record = canonical.get_declaration().spelling in BORROWING_HANDLES and self.type_kind(self.behind(canonical)) == ""

            # What a record that is itself a part of something holds is known under no name
            if self.is_output(value_type) and not (is_record and self.is_inner_place(argument)):
                # An algorithm that gets iterators or a view puts nothing else there than what it has found there
                is_moved = not is_known and (canonical.kind == self.ci.TypeKind.POINTER or argument.type.get_canonical().get_declaration().spelling in VIEW_CLASSES)
                self.judge_write(self.bare(argument), True, is_moved)

    def is_inner_place(self, cursor) -> bool:
        """Whether a place is a field or an element of something, also under a name of its own."""

        kinds = self.kinds
        return any(
            item.kind in (kinds.MEMBER_REF_EXPR, kinds.ARRAY_SUBSCRIPT_EXPR)
            or (item.kind == kinds.CALL_EXPR and item.referenced is not None and item.referenced.kind != kinds.CONSTRUCTOR and item.referenced.spelling not in PASS_THROUGH)
            for item, _is_passed in self.way_back(cursor, True)
        )

    def is_unevaluated(self, cursor) -> bool:
        """Whether an expression stands in the parentheses of ``decltype``, whose operand Clang shows beside what really runs."""

        start = cursor.extent.start

        if start.file is None:
            return False

        name = start.file.name

        if name not in self._unevaluated:
            source = self.source(name)
            self._unevaluated[name] = [(match.end(), self.closing(source, match.end())) for match in DECLTYPE.finditer(source)]

        return any(first <= start.offset < last for first, last in self._unevaluated[name])

    @staticmethod
    def closing(source: bytes, start: int) -> int:
        """Where the parenthesis that stands right before *start* is closed."""

        depth = 1

        for match in BRACKETS.finditer(source, start):
            token = match.group()
            depth += (token == b"(") - (token == b")")

            if depth == 0:
                return match.start()

        return len(source)

    def judge_function_objects(self, function, owner, name: str, arguments: list) -> None:
        """What an object of a class with a call operator does, only its class knows; a lambda shows it where it is given away."""

        parent = owner.spelling if owner is not None else ""

        if self.place(function)[1] != "audited" and parent not in FUNCTION_OBJECTS | SCOPE_GUARDS and name not in RUN_AT_ONCE | JOBS and ALGORITHM.match(parent) is None:
            return

        for argument in arguments:
            given = argument.type.get_canonical()
            given = given.get_pointee().get_canonical() if self.is_alias(given) else given
            declaration = given.get_declaration()

            if declaration.kind in self._class_kinds and self.place(declaration)[1] == "audited" and self.is_callable(declaration):
                self.give_up(argument, f"an object of the class {declaration.spelling}, which is called like a function")

    def is_callable(self, declaration) -> bool:
        usr = self.key_of(declaration)

        if usr not in self._callable_classes:
            definition = self.definition_of(declaration)
            self._callable_classes[usr] = not is_nameless(declaration.spelling) and definition is not None and any(
                child.kind in self._function_kinds and child.spelling == "operator()" for child in self.members_of(definition)
            )

        return self._callable_classes[usr]

    def name_of(self, function) -> str:
        """The name of a function; one of the project that is called like something with a known meaning gets a mark."""

        name = function.spelling if function.spelling.startswith("operator") else function.spelling.split("<")[0]

        # The method of an atomic gives its old value and keeps the new one, the free function changes a variable of the caller
        if name == "exchange" and function.semantic_parent is not None and function.semantic_parent.kind not in self._class_kinds:
            return "swap"

        return name + OWN_NAME if name in KNOWN_NAMES and self.place(function)[1] == "audited" else name

    def is_computed(self, cursor, callee) -> bool:
        """Whether a call runs whatever function an expression leads to; a constructor starts with its arguments instead."""

        kinds, type_kinds = self.kinds, self.ci.TypeKind
        referenced = cursor.referenced

        if callee is None or callee.extent.start != cursor.extent.start or (referenced is not None and referenced.kind == kinds.CONSTRUCTOR):
            return False

        while callee is not None and callee.kind in (kinds.PAREN_EXPR, kinds.UNEXPOSED_EXPR):
            callee = next(iter(self.children(callee)), None)

        if callee is None or callee.kind in (kinds.MEMBER_REF_EXPR, kinds.DECL_REF_EXPR, kinds.OVERLOADED_DECL_REF, kinds.LAMBDA_EXPR):
            return False

        called = callee.type.get_canonical()
        called = called.get_pointee().get_canonical() if self.is_alias(called) else called
        return called.kind in (type_kinds.FUNCTIONPROTO, type_kinds.FUNCTIONNOPROTO)

    def built_element(self, cursor, arguments: list, line: int) -> list | None:
        """The same call with the element that a container builds in place, when a constructor of the project builds it."""

        held = self.container_of(cursor)
        kind, count = held.get_declaration().spelling, held.get_num_template_arguments()
        is_map = kind in ("map", "unordered_map", "multimap") or (kind == "table" and count > 1 and held.get_template_argument_type(1).kind != self.ci.TypeKind.VOID)
        element = held.get_template_argument_type(1 if is_map else 0).get_canonical() if count > int(is_map) else None
        declaration = element.get_declaration() if element is not None else None

        if declaration is None or declaration.kind not in self._class_kinds or self.place(declaration)[1] != "audited":
            return None

        self.await_constructors(cursor, declaration)
        before = [self.expression(item) for item in arguments[:is_map + (cursor.referenced.spelling == "emplace_hint")]]
        node = self.built(element, arguments[len(before):], line, self.type_kind(element))
        lent = {index - len(before) for index in self.lent_functions(cursor.referenced) if index >= len(before)}
        self.callees[node[1]]["lends"] |= self.lent_to_new(cursor.referenced, element, lent)
        return [*before, node]

    def lent_to_new(self, function, created, lent: set[int]) -> set[int]:
        """Those of the arguments of a new object through which it may change function objects of the caller, as its constructor or its fields tell."""

        if lent and not self.has_constructors(created.get_declaration()):
            return {index for index, place in enumerate(self.places_in(created, max(lent) + 1)) if index in lent and (place is None or self.opens_functions(place))}

        constructors = self.constructors_in(function, {self.key_of(created.get_declaration())}) if lent else []
        return lent & {index for item in constructors for index in self.lent_functions(item)} if constructors else lent

    def await_constructors(self, cursor, declaration) -> None:
        """Read the constructors that a call of a library runs for a new object, when only its body names them: those of an instance, and those that are templates."""

        is_open = self.has_constructors(declaration) and (self.template_of(declaration) is not None or any(map(self.is_open_constructor, self.members_of(self.definition_of(declaration)))))

        if is_open and not self.constructors_in(cursor.referenced, {self.key_of(declaration)}):
            self.give_up(cursor, f"a constructor of {declaration.spelling} that no body of {cursor.referenced.spelling} shows")

    def constructors_in(self, function, wanted: set[str]) -> list:
        """The constructors of some classes of the project that a function of a library runs, however deep in the library."""

        found, seen, pending = [], set(), [function]

        while pending:
            item = pending.pop()

            if item.hash in seen:
                continue

            seen.add(item.hash)

            if item.kind == self.kinds.CONSTRUCTOR and self.key_of(item.semantic_parent) in wanted:
                self.remember_callee(self.identity(item), self.name_of(item), item.semantic_parent.spelling, item)
                found.append(item)
            elif self.place(item)[1] != "audited":
                pending.extend(child.referenced for child in item.walk_preorder() if child.kind == self.kinds.CALL_EXPR and child.referenced is not None)

        return found

    def made_unseen(self, function) -> set[str]:
        """The constructors with which a function of a library makes parts of its result or object out of something else, as those of a pair and of an optional value do."""

        owner, given = function.semantic_parent, self.argument_types(function)
        made = [function.result_type, *(function.get_template_argument_type(index) for index in range(max(function.get_num_template_arguments(), 0))), *((owner.type,) if owner.kind in self._class_kinds else ())]
        wanted = {key for item in made for key in self.classes_inside(item)}

        if not wanted:
            return set()

        found = {self.identity(item) for item in self.constructors_in(function, wanted) if not self.is_special_constructor(item)}
        makes = owner.spelling in PLAIN_CONTAINERS if function.kind == self.kinds.CONSTRUCTOR else function.spelling in BUILDING | FACTORIES

        if found or not makes or any(self.without_reference(item).get_declaration().spelling == "nullopt_t" for item in given):
            return found

        # A constructor that a library class takes from its base shows nothing
        return wanted - {key for item in given for key in self.classes_inside(item)}

    @staticmethod
    def is_special_constructor(cursor) -> bool:
        """Whether the compiler may call a constructor of its own accord."""

        return cursor.is_default_constructor() or cursor.is_copy_constructor() or cursor.is_move_constructor()

    def classes_inside(self, value_type) -> frozenset[str]:
        """The classes of the project with constructors of their own whose objects a value of a library has inside, or the class of the value itself."""

        canonical = self.without_reference(value_type)
        key, declaration = canonical.spelling, canonical.get_declaration()

        if key not in self._classes_inside:
            self._classes_inside[key] = NO_TYPES

            if declaration.kind not in self._class_kinds or declaration.spelling in HANDLES | KEEPING_HANDLES | FUNCTION_OBJECTS:
                return NO_TYPES
            if self.place(declaration)[1] == "audited":
                self._classes_inside[key] = frozenset({self.key_of(declaration)} if self.has_constructors(declaration) else ())
            elif canonical.get_size() > 1 or any(True for _field in canonical.get_fields()):
                # An allocator or a tag has nothing inside and only names a class
                self._classes_inside[key] = frozenset(name for item in self.arguments_of(canonical) for name in self.classes_inside(item))

        return self._classes_inside[key]

    def is_open_constructor(self, member) -> bool:
        """Whether a constructor of a class is a template."""

        return member.kind == self.kinds.FUNCTION_TEMPLATE and member.spelling.split("<")[0] == member.semantic_parent.spelling

    def built(self, value_type, arguments: list, line: int, kind: str) -> tuple:
        """A call of the constructors of a class, where Clang shows only what they are given."""

        declaration = value_type.get_declaration()
        key = f"{self.key_of(declaration)}@built"
        node = self.made_by(key, value_type, self.given_to(value_type, arguments, line), line, kind)
        places = {index for index, item in enumerate(arguments) if self.has_functions(item.type)}
        self.callees[key]["functions"] |= places
        self.callees[key]["no_scripts"] |= places & self.filled_fields(declaration)
        self.remember_heirs(declaration)
        return node

    def given_to(self, value_type, arguments: list, line: int) -> list:
        """The arguments of a new object as what they become in it: nobody but the compiler fills the fields of a class without constructors."""

        declaration = value_type.get_declaration()

        if self.has_constructors(declaration):
            return [self.converted(item, None) for item in arguments]
        if len(arguments) == 1 and self.is_of_class(arguments[0], declaration):
            return [self.copied(arguments[0], value_type, line)]

        places = self.places_in(value_type, len(arguments))
        return [self.turned_into(item, place) if place is not None else self.expression(item) for item, place in zip(arguments, places)]

    def made_by(self, key: str, value_type, values: list, line: int, kind: str) -> tuple:
        """A call that makes an object of a class, by a key that stands for a constructor without a name."""

        declaration = value_type.get_declaration()

        if key not in self.callees:
            self.callees[key] = {
                "name": declaration.spelling, "parent": declaration.spelling, "path": self.place(declaration)[0], "owner": "audited", "line": declaration.location.line,
                "runs_scripts": False, "accepts": set(), "no_scripts": set(), "owns": set(), "covers": set(), "world": set(), "provides_cover": False, "holder_cover": False,
                "world_locked": False, "pack": None, "template": "", "reads": set(), "writes": set(), "nullable": False, "keeps": self.keeps_entities(value_type), "holds": self.has_room(value_type),
                "borrows": False, "throws": True, "hidden": False, "assigns": set(), "outputs": set(), "carries": set(), "copies": False,
                "view": self.ways_of(value_type), "views": set(), "outlet": NO_TYPES, "functions": set(), "lends": set(), "makes": set(),
            }

        self.callees[key]["carries"].update(range(len(values)))
        self.callees[key]["views"].update(range(len(values)))
        return ("call", key, declaration.spelling, declaration.spelling, None, values, line, kind)

    def remember_heirs(self, declaration) -> None:
        """Remember whose constructors build an object of a class that has none of its own, or takes those of a base."""

        usr = self.key_of(declaration)
        definition = self.definition_of(declaration)

        if usr in self.heirs or definition is None:
            return

        self.heirs[usr] = ()
        bases = [base.get_declaration() for base in self.bases_of(declaration)]
        # A class that takes the constructors of a base names the base, but newer libraries show its own name there
        names = {declaration.spelling, *(base.spelling for base in bases)}
        children = self.members_of(definition)
        inherits = any(child.kind == self.kinds.USING_DECLARATION and child.spelling.split("<")[0] in names for child in children)

        if inherits or not any(child.kind in self._function_kinds and child.spelling.split("<")[0] == declaration.spelling for child in children):
            self.heirs[usr] = tuple(map(self.key_of, bases))

            for base in bases:
                self.remember_heirs(base)

    def takes_from_instance(self, declaration) -> bool:
        """Whether one of the constructors that a class takes from its bases may belong to an instance of a template: nothing shows which one that is."""

        bases = [base.get_declaration() for base in self.bases_of(declaration)] if self.heirs.get(self.key_of(declaration)) else []
        return any((self.template_of(base) is not None and self.has_constructors(base)) or self.takes_from_instance(base) for base in bases)

    def element_behind(self, held, value):
        """The class of a value that already is what a container, or the values of a map, consist of."""

        given = value.type.get_canonical().get_declaration()
        elements = [held.get_template_argument_type(index).get_canonical() for index in range(min(2, held.get_num_template_arguments()))]
        return given if given.kind in self._class_kinds and any(item.get_declaration() == given for item in elements) else None

    def has_own_copy(self, declaration) -> bool:
        """Whether the project itself has written how an object of its class is copied or moved."""

        usr = self.key_of(declaration)

        if usr not in self._own_copies:
            definition = self.definition_of(declaration) if self.place(declaration)[1] == "audited" else None
            self._own_copies[usr] = definition is not None and any(map(self.is_own_copy, self.members_of(definition)))

        return self._own_copies[usr]

    def is_own_copy(self, member) -> bool:
        return member.kind == self.kinds.CONSTRUCTOR and (member.is_copy_constructor() or member.is_move_constructor()) and not self.is_written_by_compiler(member) and not member.is_deleted_method()

    def open_call(self, cursor, children: list, line: int, returns: str):
        """A call in a template that names no function: which one runs depends on the arguments of the template."""

        self._open_calls += 1
        made = next((child for child in cursor.get_children() if child.kind != self.kinds.NAMESPACE_REF), None)

        # ``Stop {step}`` and ``holder<T>(step)`` make an object of the class that stands there
        if made is not None and made.kind in (self.kinds.TYPE_REF, self.kinds.TEMPLATE_REF):
            name = made.referenced.spelling.split("<")[0] if made.referenced is not None else cursor.type.spelling
            return ("call", "", name, UNRESOLVED, None, [self.expression(item) for item in children], line, returns)

        callee = children[0] if children else None
        # Clang shows what an operator may be after its first operand
        operator = next((child for child in children[1:] if child.kind == self.kinds.DECL_REF_EXPR and child.referenced is not None and child.referenced.spelling.startswith("operator")), None)

        if operator is not None:
            target, *rest = [self.expression(child) for child in children if child != operator]
            return ("call", "", operator.referenced.spelling, UNRESOLVED, target, rest, line, returns)

        while callee is not None and callee.kind in (self.kinds.PAREN_EXPR, self.kinds.UNEXPOSED_EXPR):
            callee = next(iter(self.children(callee)), None)

        # What a lambda leaves open counts by itself, and which one runs is plain
        if callee is not None and callee.kind == self.kinds.LAMBDA_EXPR:
            self._open_calls -= 1
            return ("call", "", "operator()", "", self.expression(callee), [self.expression(item) for item in children[1:]], line, returns)

        if callee is None or callee.kind not in (self.kinds.MEMBER_REF_EXPR, self.kinds.DECL_REF_EXPR, self.kinds.OVERLOADED_DECL_REF):
            return ("call", "", cursor.type.spelling, UNRESOLVED, None, [self.expression(item) for item in children], line, returns)

        target = None

        if callee.kind == self.kinds.MEMBER_REF_EXPR:
            base = self.expressions(self.children(callee))
            target = base[0] if base else ("var", "this")
            method = self.method_of_created(callee)

            if method is not None:
                usr, name, parent = self.identity(method), self.name_of(method), method.semantic_parent.spelling
                self._open_calls -= 1
                self.remember_callee(usr, name, parent, method)
                return ("call", usr, name, parent, target, [self.expression(item) for item in children[1:]], line, returns)

        return ("call", "", self.open_name(callee), UNRESOLVED, target, [self.expression(item) for item in children[1:]], line, returns)

    def method_of_created(self, callee):
        """The method of an open call on a variable whose object the template has created itself: the factory call names the class."""

        kinds = self.kinds
        value = next(iter(self.children(callee)), None)
        value = value.referenced if value is not None and value.kind == kinds.DECL_REF_EXPR else None

        if value is None or value.kind != kinds.VAR_DECL:
            return None

        while value is not None and value.kind in (kinds.VAR_DECL, kinds.INIT_LIST_EXPR, kinds.PAREN_EXPR, kinds.UNEXPOSED_EXPR):
            children = self.children(value)
            value = children[0] if len(children) == 1 else None

        factory = next(iter(value.get_children()), None) if value is not None and value.kind == kinds.CALL_EXPR else None

        if factory is None or not any(child.kind == kinds.OVERLOADED_DECL_REF and child.spelling in FACTORIES for child in factory.get_children()):
            return None

        created = next((child.referenced for child in factory.get_children() if child.kind == kinds.TEMPLATE_REF), None)
        name = self.open_name(callee)
        found = [child for child in created.get_children() if child.kind == kinds.CXX_METHOD and child.spelling == name] if created is not None else []
        return found[0] if len(found) == 1 else None

    def open_name(self, cursor) -> str:
        """The name in the source where Clang knows no function or field for it yet."""

        start, end = cursor.extent.start, cursor.extent.end

        if cursor.spelling or start.file is None:
            return cursor.spelling

        found = LAST_NAME.search(self.source(start.file.name)[start.offset:end.offset])
        return found.group(1).decode() if found is not None else ""

    def identity(self, cursor) -> str:
        """The key of a function in every table; Clang names no member of a class template with a class-type argument."""

        usr = cursor.get_usr()

        if usr:
            return usr

        template = self.template_of(cursor)
        usr = template.get_usr() if template is not None else ""
        owner = cursor.semantic_parent

        # The type of its class tells such an instance from the others
        if usr and owner is not None and owner.kind in (self.kinds.CLASS_DECL, self.kinds.STRUCT_DECL):
            return f"{usr}@of@{owner.type.get_canonical().spelling}"

        return usr or f"{self.place(cursor)[0]}:{cursor.location.line}:{cursor.location.column}:{cursor.spelling}"

    def is_member_pointer(self, cursor) -> bool:
        """Whether a callee is ``object->*pointer``: which function runs is known only at run time."""

        while cursor is not None and cursor.kind in (self.kinds.PAREN_EXPR, self.kinds.UNEXPOSED_EXPR):
            cursor = next(iter(cursor.get_children()), None)

        return cursor is not None and cursor.kind == self.kinds.BINARY_OPERATOR and self.ci.conf.lib.clang_getCursorBinaryOperatorKind(cursor) in BINARY_MEMBER_POINTERS

    def remember_callee(self, usr: str, name: str, parent: str, cursor) -> None:
        if usr in self.callees:
            return

        # A template instantiation keeps the contract of the template it came from
        template = self.template_of(cursor)
        sources = [cursor, cursor.canonical] + ([template] if template is not None else [])
        display, owner = self.place(cursor)
        entry = {
            "name": name, "parent": parent, "path": display, "owner": owner, "line": cursor.location.line, "runs_scripts": False,
            "accepts": set(), "no_scripts": set(), "owns": set(), "covers": set(), "world": set(), "provides_cover": False, "holder_cover": False,
            "world_locked": False, "pack": None, "hands_over": False,
            "template": template.get_usr() if template is not None else "",
            "reads": self.read_only(cursor), "writes": self.writable(cursor),
            "nullable": parent in NULLABLE if cursor.kind == self.kinds.CONSTRUCTOR else self.can_be_null(cursor.result_type),
            "keeps": self.keeps_entities(cursor.semantic_parent.type if cursor.kind == self.kinds.CONSTRUCTOR else cursor.result_type),
            "holds": self.has_room(cursor.semantic_parent.type if cursor.kind == self.kinds.CONSTRUCTOR else cursor.result_type),
            "borrows": cursor.kind != self.kinds.CONSTRUCTOR and self.borrows_entity(cursor.result_type),
            "hollow": cursor.kind in self._method_kinds and cursor.semantic_parent.kind in (self.kinds.CLASS_DECL, self.kinds.STRUCT_DECL) and self.is_hollow(cursor.semantic_parent.type),
            "view": self.ways_of(cursor.semantic_parent.type if cursor.kind == self.kinds.CONSTRUCTOR else cursor.result_type),
            "views": {index for index, item in enumerate(self.parameter_types(cursor)) if self.is_view(item)},
            "outlet": self.outlet_of(cursor.result_type) if cursor.kind != self.kinds.CONSTRUCTOR else NO_TYPES,
            "throws": not self.is_noexcept(cursor), "hidden": self.is_written_by_compiler(cursor), "counts": self.counts_by_hand(cursor, name),
            "assigns": {index for index, item in enumerate(self.parameter_types(cursor)) if self.is_assigned(item)}, "outputs": self.outputs(cursor), "carries": {index for index, item in enumerate(self.parameter_types(cursor)) if self.keeps_entities(item)},
            "copies": self.copies_data(cursor, name), "snapshot": cursor.kind == self.kinds.CONSTRUCTOR and self.copies_data(cursor, name) and self.is_snapshot(cursor.semantic_parent.type), "parts": self.changed_parts(cursor, name), "functions": self.function_places(cursor), "lends": self.lent_functions(cursor),
            "inherits": self.key_of(cursor.semantic_parent) if cursor.kind == self.kinds.CONSTRUCTOR and owner == "audited" and name.removesuffix(OWN_NAME) != parent else "",
            "synchronized": cursor.kind == self.kinds.CXX_METHOD and self.is_own_class(cursor.semantic_parent) and not self.open_data(cursor.semantic_parent),
            "creates": "", "makes": set(),
            "takes": {index for index, item in enumerate(self.parameter_types(cursor)) if self.is_own_data(self.without_reference(item))} if owner != "audited" and name not in LOOKERS - KEYED else set(),
            "bytes": {index for index, item in enumerate(self.parameter_types(cursor)) if not self._is_raw(item) and self._is_raw(self.behind(item))},
            "borrowed": {
                index for index, item in enumerate(map(self.without_reference, self.argument_types(cursor)))
                if not self.is_lambda(item) and (self.lent_places(item) or (name in THREADS and self.lent_by(item) is not None))
            } if owner != "audited" else set(),
        }
        self.callees[usr] = entry

        if cursor.kind == self.kinds.CONSTRUCTOR and owner == "audited":
            self.remember_heirs(cursor.semantic_parent)

            if entry["inherits"] and self.takes_from_instance(cursor.semantic_parent):
                self.give_up(cursor, f"a constructor that {parent} takes from an instance of a template")
        elif name in FACTORIES and (made := self.created_type(cursor)) is not None:
            created = made.get_declaration()

            if created.kind in self._class_kinds and self.place(created)[1] == "audited":
                self.remember_heirs(created)
                entry["creates"] = self.key_of(created)
                entry["no_scripts"] |= entry["functions"] & self.filled_fields(created)
                entry["lends"] = self.lent_to_new(cursor, made, entry["lends"])

        self.await_instance(usr, cursor, template)

        for source in sources:
            if source is None:
                continue

            marks = self.annotations(source)
            entry["hands_over"] |= (self.trust_in(marks) or ("", ""))[0] == HANDED_OVER
            entry["runs_scripts"] |= "runs_scripts" in marks
            entry["provides_cover"] |= "provides_cover" in marks
            entry["holder_cover"] |= "holder_cover" in marks
            entry["world_locked"] |= "world_locked" in marks
            self.read_parameters(source, entry)

    def counts_by_hand(self, cursor, name: str) -> bool:
        """Whether a function changes the counter of an entity, or lets others do it, and no handle gives the reference back."""

        owner = cursor.semantic_parent

        if name in COUNTING_METHODS:
            return self.is_entity_root(owner)
        if name not in COUNTER_ACCESS or (name == "get_pp" and owner.spelling not in COUNTED_HANDLES):
            return False

        counted = owner.type if owner.kind in self._class_kinds else cursor
        return counted.get_num_template_arguments() > 0 and self.derives_from_entity(counted.get_template_argument_type(0).get_canonical().get_declaration())

    def parameter_types(self, cursor) -> list:
        return [child.type for child in cursor.get_children() if child.kind == self.kinds.PARM_DECL]

    def argument_types(self, cursor) -> list:
        """The same for functions that the compiler writes as well, whose parameters have no declarations."""

        return self.parameter_types(cursor) or list(cursor.type.argument_types())

    def outputs(self, cursor) -> set[int]:
        """Parameters through which a function may put other entities into a variable of its caller."""

        return {index for index, value_type in enumerate(self.parameter_types(cursor)) if self.is_output(value_type)}

    def is_output(self, value_type) -> bool:
        """Whether a parameter is a reference or a pointer to a handle, a list or a record that may be changed, and not to an entity itself."""

        return self.is_assigned(value_type) and self.keeps_entities(self.behind(value_type))

    def is_assigned(self, value_type) -> bool:
        """Whether a parameter is a reference or a pointer to a variable that may get another value."""

        canonical = value_type.get_canonical()

        if canonical.kind not in (self.ci.TypeKind.LVALUEREFERENCE, self.ci.TypeKind.POINTER) and canonical.get_declaration().spelling not in BORROWING_HANDLES:
            return False

        target = self.behind(canonical)
        declaration = target.get_canonical().get_declaration()
        return not target.is_const_qualified() and not self.is_object(target) and not self.is_lambda(target) and declaration.spelling not in LOCK_SCOPES

    def is_written_by_compiler(self, cursor) -> bool:
        """Whether nobody has written a body: the function is defaulted, or its class does not even mention it."""

        if cursor.kind not in (self.kinds.CONSTRUCTOR, self.kinds.DESTRUCTOR, self.kinds.CXX_METHOD):
            return False

        return bool(cursor.is_default_method()) or cursor.location == cursor.semantic_parent.location

    def copies_data(self, cursor, name: str) -> bool:
        """Whether a function that nobody has written copies or moves all the data of an entity at once."""

        owner = cursor.semantic_parent

        if owner is None or owner.kind not in self._class_kinds or not self.is_written_by_compiler(cursor) or not self.is_storage_class(owner) or self.is_storage_view(owner):
            return False

        return name.removesuffix(OWN_NAME) == "operator=" or (cursor.kind == self.kinds.CONSTRUCTOR and (cursor.is_copy_constructor() or cursor.is_move_constructor()))

    def is_own_data(self, value_type) -> bool:
        """Whether an object has the data of an entity in itself, unlike a pointer or an accessor that only leads there."""

        declaration = value_type.get_canonical().get_declaration()
        return declaration.kind in self._class_kinds and self.is_storage_class(declaration) and not self.is_storage_view(declaration)

    def is_snapshot(self, value_type) -> bool:
        """Whether an object of its own has data of an entity and names none, so that nobody else has anything to do with it."""

        return self.is_own_data(value_type) and not self.names_entity(value_type)

    def leads_to_loner(self, value_type) -> bool:
        """Whether a handle leads to such an object, and to nothing more than that: no class derives from its class."""

        target = self.behind(value_type).get_canonical()
        definition = self.definition_of(target.get_declaration()) if self.is_snapshot(target) else None
        return definition is not None and any(child.kind == self.kinds.CXX_FINAL_ATTR for child in definition.get_children())

    def changed_parts(self, cursor, name: str) -> set[int]:
        """Parameters through which a function may change a part of an entity that has marked lists, with -1 for ``this`` and for what a copy makes, and -2 for a result that is such a part."""

        types = {**dict(enumerate(self.parameter_types(cursor))), -1: cursor.semantic_parent.type, -2: cursor.result_type}
        is_copy = self.copies_data(cursor, name) or (cursor.semantic_parent.spelling in CONTAINERS - VIEW_CLASSES and (cursor.is_copy_constructor() or cursor.is_move_constructor()))
        return {index for index in {-2, *self.writable(cursor), *({-1} if is_copy else ())} if self.has_lists(types[index])}

    def has_lists(self, value_type) -> bool:
        """Whether a value has, or leads to, a part of an entity that names others in marked fields."""

        key = value_type.get_canonical().spelling

        if key not in self._listing_types:
            pending, seen = [value_type], set()
            self._listing_types[key] = False

            while pending and not self._listing_types[key]:
                item = pending.pop().get_canonical()
                declaration = item.get_declaration()

                if item.spelling in seen:
                    continue

                seen.add(item.spelling)

                if self.is_alias(item):
                    pending.append(item.get_pointee())
                elif declaration.spelling in HANDLES:
                    pending.extend(self.arguments_of(item))
                elif declaration.kind in self._class_kinds and self.is_storage_class(declaration) and not self.is_entity_class(declaration):
                    self._listing_types[key] = any(self.naming_fields(declaration))
                    pending.extend((*(field.type for field in self.fields_of(declaration)), *self.bases_of(declaration)))
                else:
                    pending.extend(self.kept_parts(item))

        return self._listing_types[key]

    def is_noexcept(self, cursor) -> bool:
        """Whether a function promises not to throw; a condition in the promise counts as no promise."""

        kinds = self.ci.ExceptionSpecificationKind

        if cursor.kind not in self._function_kinds:
            return False

        return cursor.kind == self.kinds.DESTRUCTOR or cursor.exception_specification_kind in (kinds.BASIC_NOEXCEPT, kinds.DYNAMIC_NONE)

    def exception_types(self, value_type) -> tuple[str, ...]:
        """How Clang spells the type of an exception and every class that it derives from: a handler for any of them catches it."""

        names: list[str] = []
        pending = [value_type]

        while pending:
            item = pending.pop().get_canonical()
            item = item.get_pointee().get_canonical() if item.kind in (self.ci.TypeKind.LVALUEREFERENCE, self.ci.TypeKind.RVALUEREFERENCE) else item
            name = item.spelling.removeprefix("const ")

            if name not in names:
                names.append(name)
                pending.extend(self.bases_of(item.get_declaration()) if item.get_declaration().kind in self._class_kinds else ())

        return tuple(names)

    def caught_type(self, handler) -> str:
        """What a handler catches, or an empty string for one that catches everything."""

        variable = next((child for child in handler.get_children() if child.kind == self.kinds.VAR_DECL), None)
        return self.exception_types(variable.type)[0] if variable is not None else ""

    def read_only(self, cursor) -> set[int]:
        """Parameters that a function gets as const objects, with -1 for ``this``."""

        result = {-1} if cursor.kind == self.kinds.CXX_METHOD and cursor.is_const_method() else set()

        for index, parameter in enumerate(child for child in cursor.get_children() if child.kind == self.kinds.PARM_DECL):
            value_type = parameter.type.get_canonical()

            if value_type.kind in (self.ci.TypeKind.LVALUEREFERENCE, self.ci.TypeKind.RVALUEREFERENCE, self.ci.TypeKind.POINTER):
                value_type = value_type.get_pointee().get_canonical()
            if value_type.get_declaration().spelling in SMART_POINTERS and value_type.get_num_template_arguments() > 0:
                value_type = value_type.get_template_argument_type(0)
            if value_type.is_const_qualified():
                result.add(index)

        return result

    def writable(self, cursor) -> set[int]:
        """Parameters through which a function may change what it is given, with -1 for ``this``."""

        result = {-1} if cursor.kind == self.kinds.CXX_METHOD and not cursor.is_const_method() and not cursor.is_static_method() else set()
        return result | {
            index for index, parameter in enumerate(child for child in cursor.get_children() if child.kind == self.kinds.PARM_DECL) if self.gives_access(parameter.type)
        }

    def gives_access(self, value_type) -> bool:
        """Whether a value is a reference, a pointer or a smart pointer to something that may be changed."""

        canonical = value_type.get_canonical()

        if self.is_alias(canonical):
            return not canonical.get_pointee().is_const_qualified()
        if canonical.get_declaration().spelling in HANDLES and canonical.get_num_template_arguments() > 0:
            return not canonical.get_template_argument_type(0).is_const_qualified()

        return False

    def template_of(self, cursor):
        lib = self.ci.conf.lib
        template = lib.clang_getSpecializedCursorTemplate(cursor)

        # Older bindings turn a null cursor into None, newer ones return it as is
        if template is None or template == lib.clang_getNullCursor():
            return None

        template._tu = cursor._tu
        return template

    def read_parameters(self, cursor, entry: dict) -> None:
        parameters = [child for child in cursor.get_children() if child.kind == self.kinds.PARM_DECL]

        for index, parameter in enumerate(parameters):
            marks = self.annotations(parameter)

            for mark, field in (("accepts_destroyed", "accepts"), ("no_scripts", "no_scripts"), ("owns_destruction", "owns"), ("requires_cover", "covers"), ("world_locked", "world")):
                if mark in marks:
                    entry[field].add(index)

                    if parameter.type.kind == self.ci.TypeKind.UNEXPOSED and "..." in parameter.type.spelling:
                        entry["pack"] = index if entry["pack"] is None else min(entry["pack"], index)

    def is_exported(self, declaration) -> bool:
        """Whether the first declaration of a function gives it to scripts: the definition below may not repeat the mark."""

        if declaration is None or declaration.location.file is None:
            return False

        lines = self.lines(declaration.location.file.name)
        return EXPORT.search(" ".join(lines[declaration.extent.start.line - 1:declaration.location.line])) is not None

    def export_flags(self, cursor) -> set[str]:
        """Words after ``///@ ExportMethod`` in the comment above a function or above its first declaration."""

        flags = set()

        for declaration in (cursor, cursor.canonical):
            lines = self.lines(declaration.location.file.name)
            line = declaration.extent.start.line - 2

            while line >= 0 and lines[line].lstrip().startswith("//"):
                found = EXPORT_FLAGS.match(lines[line])
                flags.update(found.group(1).split() if found is not None else ())
                line -= 1

        return flags

    # Statements

    def declaration(self, cursor):
        kinds = self.kinds
        items = []

        for child in ([cursor] if cursor.kind == kinds.VAR_DECL else cursor.get_children()):
            if child.kind in (*self._class_kinds, kinds.UNION_DECL):
                self.class_key(child)
                self.local_class(child)
            elif child.kind == kinds.VAR_DECL and child.type.get_canonical().get_declaration().spelling == BAN_CLASS:
                items.append(("ban",))
            elif child.kind == kinds.VAR_DECL or child.kind == kinds.UNEXPOSED_DECL or "BINDING" in str(child.kind):
                self.mark_bound(child.type, self.children(child))
                self.judge_way(child.type, self.initializer_of(child), is_named=True)
                self._scope_allowed = self.judge_lock_scope(child)
                initializer = self.initial_value(child)
                self._scope_allowed = False

                self.judge_static_data(child)

                self.judge_shared_variable(child)
                self.judge_promise(child)

                if self.is_own_class(child.type.get_canonical().get_declaration()):
                    self.remember_home(child.type, child)

                if self.is_shared_variable(child):
                    line = child.extent.start.line
                    self.share_promise(child, [])
                    items.append(("if", ("other", []), ("expr", ("assign", self.shared_variable(child, line), initializer), line), None, line))
                    continue

                items.append(("decl", self.variable(child), self.object_kind(child.type), initializer, child.extent.start.line))
                self.remember_origin(items[-1][1], child)
                self.remember_reference(child, items[-1][1])

                # The value of a static variable is computed at the first pass and at no other
                if child.kind == kinds.VAR_DECL and (child.storage_class == self.ci.StorageClass.STATIC or child.tls_kind != self.ci.TLSKind.NONE):
                    name, line, first = items[-1][1], child.extent.start.line, [items[-1]]

                    # A callback in it stays when the function is left
                    if any(map(self.is_callback, self.types_inside(child.type))):
                        first.append(("expr", ("assign", ("member", child.spelling, ("other", []), False, "", "", line, "shared"), ("var", name)), line))

                    items[-1] = ("if", ("other", []), ("decls", first), None, line)

                names = self.binding_names(child)
                self.share_promise(child, [self.variable(child), *names])
                items.extend(("decl", name, self.bindings[name], ("other", [("var", self.variable(child))]), child.extent.start.line) for name in names)
                items.extend(self.ending_of(child))

        return ("decls", items)

    def ending_of(self, variable) -> list:
        """What the end of its block does to a local object, shown as a scope guard: the destructors that the project has written run."""

        is_local = variable.kind == self.kinds.VAR_DECL and variable.storage_class != self.ci.StorageClass.STATIC and variable.tls_kind == self.ci.TLSKind.NONE
        name, line, calls = self.variable(variable), variable.extent.start.line, []

        for way, destructor in self.written_destructors(variable.type) if is_local else ():
            target = ("var", name)

            for field in way:
                target = ("member", field.spelling, target, False, self.object_kind(field.type), "", line, "")

            usr, parent = self.identity(destructor), destructor.semantic_parent.spelling
            self.remember_callee(usr, destructor.spelling, parent, destructor)
            calls.append(("expr", ("call", usr, destructor.spelling, parent, target, [], line, ""), line))

        if not calls:
            return []

        key, place = f"{self.lambda_key(variable.location)}~", variable.extent
        self.lambdas[key] = {
            "params": [], "body": ("seq", calls), "line": line, "path": self.place(variable)[0], "deferred": False, "open": False, "instances": {}, "pattern": "", "mutexes": frozenset(),
            "range": (place.start.offset, place.end.offset), "outputs": set(), "copied": (False, frozenset()), "keepers": frozenset(), "lent": {},
        }
        return [("decl", f"{name}~", "", ("call", "", "scope_exit", "scope_exit", None, [("lambda", key)], line, ""), line)]

    def judge_scope_guard(self, cursor, value_type) -> None:
        """What a guard runs is plain to see only where it is made."""

        if value_type.get_canonical().get_declaration().spelling in SCOPE_GUARDS:
            self.give_up(cursor, "a scope guard that leaves the block which makes it")

    def written_destructors(self, value_type) -> tuple:
        """The destructors that the project has written for an object and for all that ends with it, each with the fields that lead there."""

        canonical = value_type.get_canonical()
        key = canonical.spelling

        if key not in self._destructors:
            declaration, found, parts = canonical.get_declaration(), [], []
            self._destructors[key] = ()

            if canonical.kind == self.ci.TypeKind.CONSTANTARRAY:
                parts = [((), canonical.element_type)]
            elif declaration.spelling in CONTAINERS - VIEW_CLASSES | EXCLUSIVE_HANDLES:
                parts = [((), item) for item in self.arguments_of(canonical)]
            elif self.is_own_class(declaration) and declaration.spelling not in LOCK_SCOPES | {BAN_CLASS} and not any(part in self.place(declaration)[0] for part in (*OUTSIDE, *TRUSTED)):
                members = self.members_of(self.definition_of(declaration))
                found = [((), child) for child in members if child.kind == self.kinds.DESTRUCTOR and not child.is_default_method()]
                parts = [*(((field,), field.type) for field in reversed(self.fields_of(declaration))), *(((), base) for base in self.bases_of(declaration))]

            found.extend(((*way, *inner), destructor) for way, item in parts for inner, destructor in self.written_destructors(item))
            self._destructors[key] = tuple(found)

        return self._destructors[key]

    def local_class(self, cursor) -> None:
        """A class inside a function has methods like any other; they say nothing about the function around them."""

        saved = self._result, self._open_calls
        self.walk(cursor)
        self._result, self._open_calls = saved

    def judge_lock_scope(self, cursor) -> bool:
        """Whether a variable is a lock scope that ends with its block, the only one that the lock proof can follow."""

        if not self.has_lock_scope(cursor.type):
            return False

        is_plain = cursor.type.get_canonical().get_declaration().spelling in LOCK_SCOPES and cursor.kind == self.kinds.VAR_DECL
        parent = cursor.semantic_parent

        if is_plain and cursor.storage_class != self.ci.StorageClass.STATIC and cursor.tls_kind == self.ci.TLSKind.NONE and parent is not None and parent.kind in self._function_kinds:
            return True

        self.give_up(cursor, f"a lock scope that is no plain local variable: {cursor.spelling}")
        return False

    def has_lock_scope(self, value_type) -> bool:
        """Whether a value is a lock scope or has one in it."""

        canonical = value_type.get_canonical()

        if self.is_alias(canonical) or canonical.get_declaration().spelling in BORROWING_HANDLES:
            return False
        if canonical.get_declaration().spelling in LOCK_SCOPES:
            return True

        parts = [canonical.element_type] if canonical.kind == self.ci.TypeKind.CONSTANTARRAY else [
            canonical.get_template_argument_type(index) for index in range(max(canonical.get_num_template_arguments(), 0))
        ]
        return any(self.has_lock_scope(item) for item in parts if item.kind != self.ci.TypeKind.INVALID)

    def binding_names(self, cursor) -> list[str]:
        """The names of a structured binding; older library versions have no kind of their own for it."""

        if cursor.kind == self.kinds.VAR_DECL and "[" not in cursor.spelling:
            return []

        parts = [child for child in cursor.get_children() if child.kind == self.kinds.UNEXPOSED_DECL or "BINDING" in str(child.kind)]
        names = [self.variable(child) for child in parts]
        self.bindings.update((name, self.object_kind(child.type)) for name, child in zip(names, parts))
        self.borrowed.update(names)

        if names and self.object_kind(cursor.type) == "storage":
            # The proofs know the data of such an object by the names of its fields
            self.give_up(cursor, "names for the parts of a storage object")

        if names:
            self.loose_classes |= self.kept_classes(self.behind(cursor.type))[1]

        promised = self.promised_fields(self.behind(cursor.type).get_canonical().get_declaration())
        self.quiet_variables.update(name for index, name in enumerate(names) if index in promised)

        # Whatever a reference is taken apart into are parts of the thing itself
        for name, child in zip(names, parts) if self.is_alias(cursor.type.get_canonical()) else ():
            for table in (self.contents, self.views, self.outlets, self.targets):
                table.pop(name, None)

            self.targets.pop(f"{name}[]", None)
            self.renames.add(name)
            self.remember_ways(name, child.type, self.views, is_name=True)

        if self.is_alias(cursor.type.get_canonical()) and self.names_entities(cursor.type):
            items = [child for child in self.children(cursor) if child not in parts]
            whole = self.written_variable(items[-1]) if items else None
            whole = self.origin_of(whole) if whole not in (None, SEVERAL) else whole

            if whole is not None:
                self._bound.update(names)

                if whole != SEVERAL:
                    self._parts.extend((name, self.variable(whole)) for name in names)

        return names

    def statement(self, cursor):
        kinds = self.kinds
        kind = cursor.kind
        children = list(cursor.get_children())
        line = cursor.extent.start.line

        if kind == kinds.COMPOUND_STMT:
            parts = len(self._parts)
            node = ("seq", [self.statement(child) for child in children])
            del self._parts[parts:]
            return node
        if kind in (kinds.DECL_STMT, kinds.VAR_DECL):
            return self.declaration(cursor)
        if kind == kinds.IF_STMT:
            return self.if_statement(cursor, children, line)
        if kind == kinds.CXX_FOR_RANGE_STMT:
            if self.semicolons(cursor, children[-1]):
                self.give_up(cursor, "a loop over a range with a statement of its own in the head")

            parts = len(self._parts)
            node = self.range_statement(children, line)
            del self._parts[parts:]
            return self.with_texts(cursor, node, children[-1])
        if kind == kinds.FOR_STMT:
            return self.with_texts(cursor, self.for_statement(cursor, children, line), children[-1])
        if kind == kinds.WHILE_STMT:
            # A variable of the test gets its value anew before every pass
            head = [self.statement(child) for child in children[:-2]]
            return ("loop", head, self.expression(children[-2]), head, self.statement(children[-1]), line)
        if kind == kinds.DO_STMT:
            return ("do", self.statement(children[0]), self.statement(children[-1]), line)
        if kind == kinds.RETURN_STMT:
            if children and self._result is not None:
                self.judge_way(self._result, children[0], is_leaving=True)
            if children and self._result is not None and self.is_writable_reference(self._result):
                self.mark_written(children[0])

            value = self.expression(children[0]) if children else None

            if children and self._result is not None and self.opens_functions(self._result):
                self.lend_callbacks(children[0])

            return ("ret", value, line)
        if kind == kinds.BREAK_STMT:
            return ("break",)
        if kind == kinds.CONTINUE_STMT:
            return ("continue",)
        if kind == kinds.CXX_TRY_STMT:
            return ("try", self.statement(children[0]), [self.statement(child) for child in children[1:]], line, tuple(map(self.caught_type, children[1:])))
        if kind == kinds.CXX_CATCH_STMT:
            return self.statement(children[-1])
        if kind == kinds.SWITCH_STMT:
            if self.semicolons(cursor, children[-1]):
                self.give_up(cursor, "a switch with a statement of its own in the head")

            prefix = [self.statement(child) for child in children[:-2]]
            node = ("switch", self.expression(children[-2]) if len(children) > 1 else None, self.statement(children[-1]))
            return ("seq", [*prefix, node]) if prefix else node
        if kind in (kinds.CASE_STMT, kinds.DEFAULT_STMT):
            return ("case", self.statement(children[-1]) if children else ("seq", []))
        if kind.is_statement():
            # Statements with an attribute and empty ones are all that has no kind of its own here
            if kind not in (kinds.UNEXPOSED_STMT, kinds.NULL_STMT):
                self.give_up(cursor, f"a statement that no proof can follow ({kind.name.lower()})")

            return ("seq", [self.statement(child) for child in children if child.kind.is_statement() or child.kind.is_expression()])
        if kind.is_expression():
            return ("expr", self.expression(cursor), line)

        return ("seq", [])

    def for_statement(self, cursor, children: list, line: int):
        """libclang leaves out the empty parts of ``for (init; test; step)``, so the semicolons tell them apart."""

        body = children[-1]
        parts: list[list] = [[], [], []]
        semicolons = self.semicolons(cursor, body)

        for child in children[:-1]:
            parts[min(sum(child.extent.start.offset > item for item in semicolons), 2)].append(child)

        if not self.header_text(cursor, body).startswith(b"for"):
            self.give_up(cursor, "a loop that a macro makes")

        head = [self.statement(item) for item in parts[0]]
        declared = [self.statement(child) for child in parts[1] if child.kind == self.kinds.VAR_DECL]
        test = self.group(self.expressions(child for child in parts[1] if child.kind != self.kinds.VAR_DECL))
        steps = [self.statement(item) for item in parts[2]]
        return ("loop", [*head, *declared], test, [*steps, *declared], self.statement(body), line)

    def with_texts(self, cursor, node: tuple, body) -> tuple:
        """A loop that changes lists gets its source, and that of the variables from outside which it uses: two loops with the same one do the same."""

        kinds = self.kinds
        start, end = cursor.extent.start.offset, cursor.extent.end.offset

        if node[4][0] != "seq" or b"_unique_value(" not in self.source(cursor.extent.start.file.name)[start:end]:
            return node

        def text(first, last) -> str:
            source = self.source(first.file.name)[first.offset:last.offset]
            return " ".join(re.sub(rb"//[^\n]*|/\*.*?\*/", b" ", source, flags=re.DOTALL).decode("utf-8", "replace").split())

        texts: dict[str, str | None] = {"(": text(cursor.extent.start, body.extent.start), "{": text(body.extent.start, body.extent.end)}
        pending = [cursor]

        while pending:
            for item in pending.pop().walk_preorder():
                used = item.referenced if item.kind == kinds.DECL_REF_EXPR else None

                if used is None or used.kind not in (kinds.VAR_DECL, kinds.PARM_DECL) or used.semantic_parent.kind not in self._function_kinds or start <= used.location.offset < end:
                    continue

                name = self.variable(used)

                if name not in texts:
                    # Only the callers know what a parameter is
                    texts[name] = text(used.extent.start, used.extent.end) if used.kind == kinds.VAR_DECL else None
                    pending.append(used)

        return (*node[:4], (*node[4], texts), *node[5:])

    def semicolons(self, cursor, body) -> list[int]:
        start = cursor.extent.start.offset
        depth = 0
        result = []

        for match in re.finditer(rb'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[(){}\[\];]', self.header_text(cursor, body)):
            token = match.group()

            if token in b"([{":
                depth += 1
            elif token in b")]}":
                depth -= 1
            elif token == b";" and depth == 1:
                result.append(start + match.start())

        return result

    def if_statement(self, cursor, children: list, line: int):
        """libclang does not tell which part is which, and any of an initializer, a variable and an alternative may be missing."""

        kinds = self.kinds
        variable = next((index for index, child in enumerate(children[:2]) if child.kind == kinds.VAR_DECL), None)

        if variable is not None:
            test = variable + 1
        elif children and children[0].kind.is_statement():
            test = 1
        else:
            # With three parts the first one may be an initializer without a declaration
            test = int(len(children) == 4 or (len(children) == 3 and children[1].kind.is_expression() and bool(self.semicolons(cursor, children[1]))))

        if not test + 2 <= len(children) <= test + 3 or not children[test].kind.is_expression():
            self.give_up(cursor, "a condition of an unknown shape")
            return ("seq", [self.statement(child) for child in children])

        # The branches know the names that the head declares
        prefix = [self.statement(child) for child in children[:test]]
        node = ("if", self.expression(children[test]), self.statement(children[test + 1]), self.statement(children[test + 2]) if test + 2 < len(children) else None, line)
        return ("seq", [*prefix, node]) if prefix else node

    def range_statement(self, children: list, line: int):
        variable = next((child for child in children if child.kind in (self.kinds.VAR_DECL, self.kinds.UNEXPOSED_DECL)), None)
        names: list[str] = []
        kind = ""

        if variable is not None:
            kind = self.object_kind(variable.type)
            names = self.binding_names(variable) or [self.variable(variable)]
            self.remember_origin(self.variable(variable), variable)
            self.remember_reference(variable, self.variable(variable))

            self.mark_bound(variable.type, children[:-1])

        ranges = [child for child in children[:-1] if child is not variable and child.kind.is_expression()]

        # The loop gives a name to what it goes through
        for item in ranges:
            self.judge_source(item, [(item, True, True)])

        source = self.expressions(ranges)
        source.extend(self.hidden_calls(variable, source, line) if variable is not None else ())

        # Function objects of a container keep the promise that its mark gives
        if ranges and all(map(self.has_promise, ranges)):
            self.quiet_variables.update(names)
        elif variable is not None and "no_scripts" in self.annotations(variable):
            self.give_up(variable, f"a promise of {variable.spelling}, whose callbacks come from a place without one")
        elif variable is not None and self.opens_functions(variable.type):
            for item in ranges:
                self.lend_callbacks(item)

        return ("range", names, kind, ("other", source), self.statement(children[-1]), line)

    def hidden_calls(self, variable, source: list, line: int) -> list:
        """What a loop calls to go through an object of the project: Clang shows only the element that the loop gets."""

        kinds = self.kinds
        items = [item for child in variable.get_children() for item in child.walk_preorder()]
        begin = next((item.referenced for item in items if item.kind == kinds.DECL_REF_EXPR and item.spelling.startswith("__begin")), None)
        makers = [item.referenced for item in items if item.kind == kinds.CALL_EXPR and item.referenced is not None and item.referenced.kind in (kinds.CONSTRUCTOR, kinds.CONVERSION_FUNCTION)]

        if any(self.place(item)[1] == "audited" and not self.is_written_by_compiler(item) for item in makers):
            self.give_up(variable, f"the constructor or conversion that makes {variable.spelling} of each element of a loop")

        # Which functions they are is known only when the type of the range is
        if begin is None:
            self._open_calls += 1
            return []

        first = next((item.referenced for child in begin.get_children() for item in child.walk_preorder() if item.kind == kinds.CALL_EXPR), None)
        result = []

        if first is not None and first.kind in self._function_kinds and self.place(first)[1] == "audited":
            owner = first.semantic_parent
            others = [item for item in self.members_of(owner) if item.kind == kinds.CXX_METHOD and item.spelling == "end"] if owner.kind in self._class_kinds else []

            for function in (first, *others):
                usr, name = self.identity(function), self.name_of(function)
                self.remember_callee(usr, name, owner.spelling, function)
                result.append(("call", usr, name, owner.spelling, source[0] if source else None, [], line, ""))

        iterator = begin.type.get_canonical().get_declaration()

        if iterator.kind in self._class_kinds and self.place(iterator)[1] == "audited":
            for function in self.members_of(iterator.get_definition() or iterator):
                if function.kind == kinds.CXX_METHOD and function.spelling.startswith("operator"):
                    self.call_outside(function, variable)

        return result

    # Functions

    def walk(self, cursor) -> None:
        kinds = self.kinds

        for child in cursor.get_children():
            if child.kind in (kinds.NAMESPACE, kinds.UNEXPOSED_DECL, kinds.LINKAGE_SPEC):
                if self.place(child)[1] == "audited":
                    self.judge_shared_variable(child)
                    self.judge_static_data(child)

                self.walk(child)
                continue
            if self.place(child)[1] != "audited":
                continue
            if child.kind in self._class_kinds or child.kind == kinds.UNION_DECL:
                self.judge_bases(child)
                self.class_key(child)

                if child.is_definition() and (trust := self.trust_in(self.annotations(child))) is not None:
                    self.trusted_classes.add((self.place(child)[0], child.location.line, child.spelling, *trust))

                for base in self.bases_of(child):
                    self.remember_home(base, child)

                self.walk(child)
                continue
            if child.kind == kinds.FRIEND_DECL:
                # A class may define a function that is not its member
                for item in child.get_children():
                    if item.kind in self._function_kinds and item.is_definition():
                        self.function(item)

                continue
            if child.kind in self._function_kinds:
                for index, parameter in enumerate(item for item in child.get_children() if item.kind == kinds.PARM_DECL):
                    self.initializer(parameter, f"{self.identity(child)}@{index}", f"{child.spelling}, parameter {parameter.spelling or index + 1}", self.is_template(child))

                self.function(child)
            elif child.kind in (kinds.VAR_DECL, kinds.FIELD_DECL):
                self.field(child)
                self.judge_promise(child)
                self.initializer(child, child.get_usr() or f"{self.place(child)[0]}:{child.location.line}:{child.location.column}", child.spelling, self.is_template(child))

    def judge_bases(self, declaration) -> None:
        """A class whose mark says that the lock of an entity protects its data, or that it is an engine, speaks only for its own fields."""

        if declaration.kind not in self._class_kinds or not declaration.is_definition() or not self.is_lasting_class(declaration):
            return

        for item in self.bases_of(declaration):
            self.judge_kept_object(item)

            if self.is_storage_class(declaration):
                self.open_ways |= {(self.place(declaration)[0], declaration.location.line, declaration.spelling, *way, NO_LOCK) for way in self.ways_along(item, is_fixed=True)}

    def is_template(self, cursor) -> bool:
        """Whether a function, or a member of a class, is one of a template and not of an instance; so is everything inside a template."""

        templates = (self.kinds.FUNCTION_TEMPLATE, self.kinds.CLASS_TEMPLATE, self.kinds.CLASS_TEMPLATE_PARTIAL_SPECIALIZATION)

        while cursor is not None and (cursor.kind in templates or cursor.kind in self._function_kinds or cursor.kind in self._class_kinds or cursor.kind in (self.kinds.FIELD_DECL, self.kinds.VAR_DECL, self.kinds.PARM_DECL)):
            if cursor.kind in templates:
                return True

            cursor = cursor.semantic_parent

        return False

    def initializer(self, cursor, usr: str, name: str, is_template: bool) -> None:
        """A value that stands outside every body is read like a function of its own, which the compiler calls where no tree shows it."""

        kinds, line = self.kinds, cursor.location.line
        owner = self.owner_of(cursor) if cursor.kind != kinds.PARM_DECL else None
        owner = owner if owner is not None and owner.kind in self._class_kinds else None
        before = self._open_calls
        around, self._owner, self._result, self._scope_allowed = self._owner, owner, None, False
        value = self.initial_value(cursor)
        self._owner = around

        if cursor.kind != kinds.PARM_DECL:
            self.judge_way(cursor.type, self.initializer_of(cursor), is_named=cursor.kind == kinds.VAR_DECL)

        is_promise = "no_scripts" in self.annotations(cursor) and not is_empty_value(value)

        # Braces that do not mention the field leave this value in it
        if cursor.kind == kinds.FIELD_DECL and owner is not None and not self.is_storage_class(owner) and self.type_kind(cursor.type) in ("entity", "list") and not is_empty_value(value):
            self.give_up(cursor, f"an entity that every new {owner.spelling} has in its field {name}")
        if value is None or not (is_promise or self.has_object(value) or self.has_lambda(value) or self.calls_project(value) or self.uses_data(value) or (not is_empty_value(value) and self.lent_places(cursor.type))):
            return
        if is_template and self._open_calls > before:
            self.give_up(cursor, f"a value that only an instance of a template knows: {name}")

        target = None

        if cursor.kind == kinds.FIELD_DECL:
            target = self.first_value_of(cursor, line)
        elif self.is_shared_variable(cursor):
            target = self.shared_variable(cursor, line)
        elif is_promise:
            target = ("member", cursor.spelling, ("other", []), True, self.type_kind(cursor.type), "", line, "")

        key = f"{usr}@init"
        self.functions[key] = {
            "usr": key, "name": f"the initial value of {name}", "parent": owner.spelling if owner is not None else "", "path": self.place(cursor)[0], "line": line, "end": line, "params": [],
            "trusted": None, "pattern": "", "open": is_template and self._open_calls > before, "implicit": True, "speaks": False, "export": False, "locks_for_scripts": False, "owns_this": cursor.kind == kinds.FIELD_DECL,
            "body": ("seq", [("expr", ("assign", target, value) if target is not None else value, line)]), "accepts": set(), "no_scripts": set(), "owns": set(), "covers": set(), "world": set(),
            "world_locked": False, "accepts_this": False, "before_destruction": False, "mutexes": frozenset(), "asserted": frozenset(), "guard_this": False, "holder_cover": False, "gives_access": False, "types": [], "outputs": set(), "keeps": False, "view": NO_TYPES, "outlet": NO_TYPES, "reach": {}, "lends_result": "", "lends_outputs": [], "gives_reference": False, "idle_tag": False, "returns_place": False,
            **self.facts_of_owner(owner if cursor.kind == kinds.FIELD_DECL else None),
        }

    def facts_of_owner(self, owner) -> dict:
        """What the class of a method says about its ``this``."""

        return {
            "entity_this": owner is not None and self.is_entity_class(owner), "storage_this": owner is not None and self.is_storage_class(owner),
            "engine_this": owner is not None and self.locks_itself(owner), "endless_this": owner is not None and self._derives_from_session_class(owner),
            "fixed_this": owner is not None and self.is_fixed_class(owner),
            "near_this": self.lists_of_neighbours(owner) if owner is not None else (), "lineage": self.lineage(owner) if owner is not None else (),
            "own_this": self.naming_fields(owner)[1] if owner is not None else (),
            "reach_this": self.insides_of(owner.type) | self.reach_of(owner.type) if owner is not None else NO_TYPES,
            "parts_this": {field.spelling for field in self.fields_of(owner) if self.is_part(field.type)} if owner is not None else set(),
            "classes_this": self.classes_of(owner) if owner is not None else (), "class_this": self.key_of(owner) if owner is not None else "",
            "pinned_this": owner is not None and not self.motions_of(owner),  # Its objects stay where they were made, and keep their parts for themselves
        }

    def has_object(self, node) -> bool:
        """Whether an expression has the object of its method or its field in it."""

        return node == ("var", "this") or (isinstance(node, (tuple, list)) and any(map(self.has_object, node)))

    def has_lambda(self, node) -> bool:
        pending = [node]

        while pending:
            item = pending.pop()

            if isinstance(item, tuple) and item and item[0] in ("lambda", "function"):
                return True
            if isinstance(item, (tuple, list)):
                pending.extend(child for child in item if isinstance(child, (tuple, list)))

        return False

    def field(self, cursor) -> None:
        self.own_lock(cursor)
        self.judge_scope_guard(cursor, cursor.type)
        self.judge_lock_scope(cursor)
        self.judge_sharing(cursor)

        if cursor.kind == self.kinds.VAR_DECL:
            self.remember_outer_variable(cursor)
            self.judge_shared_variable(cursor)
            self.judge_static_data(cursor)
            self.remember_home(cursor.type, cursor)
        elif not self.is_template(cursor):
            self.judge_field(cursor)
            self.remember_home(cursor.type, self.owner_of(cursor))

        if cursor.kind == self.kinds.FIELD_DECL or self.outlives_calls(cursor):
            self.remember_static_lists(cursor.type)

    def remember_static_lists(self, value_type) -> None:
        """A list with static items may be a part of the world only where something that outlives a call has a list of this very type."""

        pending, seen = [value_type], set()

        while pending:
            item = self.behind(pending.pop()).get_canonical()
            declaration = item.get_declaration()

            if item.spelling in seen or item.get_num_template_arguments() <= 0:
                continue

            seen.add(item.spelling)
            pending.extend(self.arguments_of(item))

            if declaration.spelling in CONTAINERS and STATICS.search(declaration.get_usr()):
                self.static_lists.add(declaration.get_usr())
            elif self.is_own_class(declaration):
                pending.extend(field.type for field in self.fields_of(declaration))

    def remember_outer_variable(self, cursor) -> None:
        """A mark may name a mutex that is no field of a class."""

        owner = self.owner_of(cursor)

        if owner is None or owner.kind not in self._class_kinds:
            self._outer_variables.setdefault(cursor.spelling, cursor)

    def judge_instances(self) -> None:
        """Only an instance of a template knows the types of its fields."""

        for declaration in self._storage_instances:
            # What the client makes of a template is no data of the server
            for field in self.fields_of(declaration) if not self.is_outside(declaration.type) else ():
                # One that nothing here needs as a whole has the fields of its template, and only those without an argument in their types tell what they are
                if declaration.get_definition() is not None or "type-parameter" not in field.type.get_canonical().spelling:
                    self.judge_field(field)

    def is_outside(self, value_type) -> bool:
        """Whether a type, or one of its arguments, comes from code that the proofs do not follow."""

        canonical = self.behind(value_type).get_canonical()
        path = self.place(canonical.get_declaration())[0]
        return any(part in path for part in OUTSIDE) or any(map(self.is_outside, self.arguments_of(canonical)))

    def judge_field(self, cursor) -> None:
        """What a field of an entity leads to: the lock of the entity protects only the data in it."""

        owner = self.owner_of(cursor)

        # The name of an array is a pointer to its elements wherever it stands
        if self.settled_field(cursor) and cursor.type.get_canonical().kind == self.ci.TypeKind.CONSTANTARRAY:
            self.give_up(cursor, f"who changes the elements of {self.field_name(cursor)}, an array for all threads")
        if self.has_holder_rule(cursor):
            return
        if self.is_lasting_class(owner) or owner.spelling == ENTITY_LOCK:
            self.judge_handles(cursor, owner)
        if not self.is_storage_class(owner):
            return

        place = (self.place(cursor)[0], cursor.location.line, self.field_name(cursor))

        # The mark for the object behind a pointer is refused as a whole, which says enough about that object
        if OBJECT_GUARDED_BY.search(self.declaration_text(cursor)) is None:
            self.open_ways |= {(*place, *way, ALONE if self.has_own_lock(cursor) else INSIDE) for way in self.ways_along(cursor.type)}

        # A file that only knows the names of the classes in the type cannot tell; the files that define them can
        if self.type_kind(cursor.type) == "" and self.is_opaque_type(cursor.type):
            self.opaque_fields.add(place)
        elif self.keeps_entities(cursor.type) == self.keeps_entities(cursor.type, by_name=False):
            self.clear_fields.add(place)

    def is_lasting_class(self, declaration) -> bool:
        """Whether the objects of a class stay beyond every call: entities and their data, engines, and whatever never ends."""

        return self.is_storage_class(declaration) or self.locks_itself(declaration) or self._derives_from_session_class(declaration)

    def judge_handles(self, field, owner) -> None:
        """What leads out of a field of an object that stays has to be counted; a single handle may show in the trees that it needs no counter."""

        kinds, canonical, target = self.kinds, field.type.get_canonical(), self.lent_object(field.type.get_canonical())
        members = self.members_of(self.definition_of(owner))
        copies = [child for child in members if child.spelling == "operator=" or (child.kind == kinds.CONSTRUCTOR and (child.is_copy_constructor() or child.is_move_constructor()))]
        makers = [child for child in members if child.kind == kinds.CONSTRUCTOR and child not in copies]

        # Constructors alone fill a constant, and any other value for all threads has a mark in the trees; braces around the fields show nothing
        is_constant = canonical.is_const_qualified() or canonical.kind in (self.ci.TypeKind.LVALUEREFERENCE, self.ci.TypeKind.RVALUEREFERENCE)
        is_shown = is_constant or (bool(self.settled_field(field)) and self.is_storage_class(owner))
        is_settled = is_shown and target is not None and self.is_of_entity(target) and bool(makers) and not any(child.is_default_method() for child in makers)
        is_bound = len({child.kind for child in copies}) == 2 and all(child.is_deleted_method() for child in copies)

        for inner in self.lent_places(field.type):
            name = f"{self.field_name(field)} ({inner})" if inner else self.field_name(field)
            self.unheld_fields.add((self.place(field)[0], field.location.line, name, is_settled, is_bound))

    def judge_kept_object(self, value_type) -> None:
        """An object that may outlive the call which makes it, or a base of one that does, has to count all that it names."""

        for name, field in self.lent_places(value_type).items():
            if field is not None:
                self.unheld_fields.add((self.place(field)[0], field.location.line, name, False, False))

    @staticmethod
    def is_placed(cursor) -> bool:
        """Whether ``new`` makes an object in memory that somebody else has, so that nothing of it stands alone: a type follows what is in its parentheses."""

        words, depth = (token.spelling for token in cursor.get_tokens()), 1

        if next((word for word in words if word not in ("::", "new")), "") != "(":
            return False

        for word in words:
            if depth == 0:
                return word == "::" or WORD.match(word.encode()) is not None

            depth += (word == "(") - (word == ")")

        return False

    def judge_made_object(self, cursor, value_type) -> None:
        """What stands alone on the heap may outlive the call as well, and nothing tells later what a handle or a list there names."""

        self.judge_kept_object(value_type)

        if self.type_kind(value_type) in ("entity", "list") or "" in self.lent_places(value_type):
            self.give_up(cursor, "a list of entities that only a handle names")

    def is_opaque_type(self, value_type) -> bool:
        """Whether a value has handles of entities in it that the proofs cannot see, because its class is nobody they know."""

        canonical = value_type.get_canonical()

        if self.is_alias(canonical) or not self.keeps_entities(canonical, by_name=False):
            return False

        while canonical.get_declaration().spelling in SMART_POINTERS | ATOMICS | {"optional"} and canonical.get_num_template_arguments() > 0:
            canonical = canonical.get_template_argument_type(0).get_canonical()
            canonical = canonical.get_pointee().get_canonical() if self.is_alias(canonical) else canonical

            if self.type_kind(canonical) != "" or self.is_entity_class(canonical.get_declaration()):
                return True

        declaration = canonical.get_declaration()

        if declaration.spelling in FUNCTION_OBJECTS:
            return False
        if declaration.spelling in CONTAINERS:
            items = [item for item in self.arguments_of(canonical) if "alloc" not in item.get_canonical().get_declaration().spelling.lower() and self.keeps_entities(item, by_name=False)]
            return any(self.type_kind(item) != "" or self.is_opaque_type(item) for item in items)

        # Whatever a class of the project hands out is asked about where it is used
        return not self.is_judged_class(declaration)

    def await_instance(self, usr: str, cursor, template) -> None:
        """Remember what a call reaches in case it is an instance of a template; the template itself may come later in the file."""

        if template is not None and self.place(template)[1] == "audited":
            self._pending.append((usr, cursor, template, self._instances))

    def read_instances(self) -> None:
        """Read the instances of templates that calls reached, and what those reach in turn."""

        while self._pending:
            usr, cursor, template, around = self._pending.pop()
            self._instances = tuple(item for item in around if item.contains(cursor.location))
            pattern = self.lambdas.get(self.lambda_key(cursor.location)) if cursor.spelling.startswith("operator()") else None

            if pattern is not None:
                if pattern["open"] and usr not in pattern["instances"]:
                    self.lambda_instance(usr, cursor, pattern)
            elif usr not in self.functions:
                original = self._templates_at.get(self.first_place(template), "")

                if original and original != usr:
                    extent = (template.get_definition() or template).extent
                    self.enter_instance(cursor.location.file.name, extent.start.offset, extent.end.offset)
                    self.function(cursor, original)
                elif not original and not template.is_default_method() and any(child.kind.is_statement() for child in cursor.get_children()):
                    self.give_up(template, f"an instance of {template.spelling}, whose template is not found")

        self._instances = ()

    @staticmethod
    def first_place(cursor) -> tuple[str, int]:
        """Where a function is declared for the first time, which is the same for its definition and for every other declaration."""

        location = (cursor.canonical or cursor).location
        return location.file.name, location.offset

    def enter_instance(self, file: str, start: int, end: int) -> str:
        # A dot in a name stands for a field of a record
        suffix = f"~{len(self.callees)}-{len(self.lambdas)}-{len(self.functions)}"
        self._instances = (*self._instances, Instance(suffix, file, start, end))
        return suffix

    def lambda_instance(self, usr: str, cursor, pattern: dict) -> None:
        body = next((child for child in cursor.get_children() if child.kind in self._bodies), None)

        if body is None:
            return

        origin = self.lambda_key(cursor.location)
        self.enter_instance(cursor.location.file.name, *pattern["range"])
        key = self.lambda_key(cursor.location)
        pattern["instances"][usr] = key
        self.lambdas[key] = {**pattern, "params": self.parameters(cursor), "instances": {}, "open": False, "pattern": origin, "outputs": self.outputs(cursor)}
        named = dict(zip((name for name, _kind in pattern["params"]), (name for name, _kind in self.lambdas[key]["params"])))
        self.lambdas[key]["mutexes"] = frozenset((".".join([named.get(way.split(".")[0], way.split(".")[0]), *way.split(".")[1:]]), is_shared) for way, is_shared in pattern["mutexes"])
        self._result = cursor.result_type
        self._copies = [(*pattern["range"], pattern["copied"])]
        self.lambdas[key]["body"] = self.statement(body)
        self._result, self._copies = None, []

    def parameters(self, cursor) -> list[tuple[str, str]]:
        """Parameters with their kinds; the ones that a pack stands for all have the place of the pack, and numbers."""

        result: list[tuple[str, str]] = []

        for child in cursor.get_children():
            if child.kind != self.kinds.PARM_DECL:
                continue

            name = self.variable(child)
            result.append((name, self.object_kind(child.type)))
            self.remember_origin(name, child)

            if self.has_lock_scope(child.type):
                self.give_up(child, "a lock scope that is given by value")

        return result

    def function(self, cursor, pattern: str = "") -> None:
        """Record a declaration, and the body of a definition; *pattern* names the template that an instance comes from."""

        usr = self.identity(cursor)
        display = self.place(cursor)[0]
        parent_cursor = cursor.semantic_parent
        original = self.template_of(cursor) if pattern else None
        parent = parent_cursor.spelling if parent_cursor is not None and parent_cursor.kind in self._class_kinds else ""
        name = cursor.spelling.split("<")[0] if not cursor.spelling.startswith("operator") else cursor.spelling
        qualified = f"{parent}::{name}" if parent else name
        marks = self.annotations(cursor)
        start = cursor.extent.start
        line, column = start.line, start.column

        # Clang 20 gives no range to a function with a constrained `auto` parameter
        if start.file is None:
            line = cursor.location.line
        if start.file is None or cursor.kind == self.kinds.FUNCTION_TEMPLATE:
            column = 0

        template = self.is_template(cursor)
        parameters = [child for child in cursor.get_children() if child.kind == self.kinds.PARM_DECL]

        if not pattern:
            promises = {"accepts": set(), "no_scripts": set(), "owns": set(), "covers": set(), "world": set(), "pack": None}
            self.read_parameters(cursor, promises)
            self.declarations.setdefault(usr, []).append({
                "accepts_this": "accepts_destroyed" in marks, "accepts": promises["accepts"], "world": promises["world"],
                "name": qualified, "class": self.key_of(parent_cursor) if parent else "", "path": display, "line": line, "column": column, "definition": cursor.is_definition(),
                "runs_scripts": "runs_scripts" in marks, "provides_cover": "provides_cover" in marks, "template": template, "trusted": self.trust_in(marks),
                "pure": cursor.is_pure_virtual_method(),
                "copies": not cursor.is_deleted_method() and (name == "operator=" or cursor.is_copy_constructor() or cursor.is_move_constructor()),  # Whether it gives an object the parts of another one
                "before_destruction": {slot for slot, item in (("this", cursor), *enumerate(parameters)) if "before_destruction" in self.annotations(item)},
            })

        for parameter in parameters if not pattern else ():
            self.judge_promise(parameter)

        if cursor.kind in self._method_kinds:
            self.collect_overrides(cursor, usr)
        if not cursor.is_definition():
            return

        body = next((child for child in cursor.get_children() if child.kind in self._bodies), None)

        if body is None:
            # A coroutine wraps its body into something that Clang does not name
            if any(child.kind.is_statement() for child in cursor.get_children()):
                self.give_up(cursor, "a function whose body no proof can follow")

            return

        declared = {*marks, *(self.annotations(cursor.canonical) if cursor.canonical is not None else ()), *(self.annotations(original) if original is not None else ())}
        contract = {"accepts": set(), "no_scripts": set(), "owns": set(), "covers": set(), "world": set(), "pack": None}
        self.read_parameters(cursor, contract)

        if cursor.canonical is not None and cursor.canonical != cursor:
            self.read_parameters(cursor.canonical, contract)
        if original is not None:
            self.read_parameters(original, contract)

        text, header = self.text(cursor, body), self.header(cursor, body)
        self.judge_scope_guard(cursor, cursor.result_type)
        export = EXPORT.search(header) is not None or self.is_exported(cursor.canonical)
        # Nobody but the generator of the script API reads the comment
        flags = self.export_flags(cursor) if export else set()

        if TAKES_DESTROYED in flags:
            contract["accepts"].update(range(1, len(parameters)))

        named = self.parameters(cursor)
        self._result = cursor.result_type
        around, self._built, self._owner = (self._built, self._owner), parent_cursor if cursor.kind == self.kinds.CONSTRUCTOR else None, parent_cursor if parent else None
        initializers = self.initializers(cursor, line)
        statement = self.statement(body)
        self._result, (self._built, self._owner) = None, around

        if COROUTINE.search(text) is not None:
            self.give_up(cursor, "a coroutine")
        if initializers and body.kind != self.kinds.COMPOUND_STMT:
            self.give_up(cursor, "a constructor with a try block around its initializers")

        if template and not pattern:
            self._templates_at[self.first_place(cursor)] = usr

        self.functions[usr] = {
            "usr": usr, "name": qualified, "parent": parent, "path": display, "line": line, "end": cursor.extent.end.line, "params": named,
            "trusted": self.trust_in({*marks, *(self.annotations(original) if original is not None else ())}),
            "pattern": pattern, "open": template and not pattern, "implicit": False, "speaks": template and not pattern and self.runs_unseen(cursor),
            "export": export, "locks_for_scripts": "locks_for_scripts" in declared,
            "owns_this": cursor.kind in (self.kinds.CONSTRUCTOR, self.kinds.DESTRUCTOR),
            "body": ("seq", [*initializers, statement]) if initializers else statement,
            "accepts": contract["accepts"], "no_scripts": contract["no_scripts"], "owns": contract["owns"], "covers": contract["covers"], "world": contract["world"],
            "world_locked": "world_locked" in declared, "accepts_this": "accepts_destroyed" in declared, "before_destruction": "before_destruction" in declared,
            "mutexes": self.held_by_function(cursor, named, HELD_BY_CALLER), "asserted": self.held_by_function(cursor, named, HELD_ANYWAY), "guard_this": bool(parent) and self.is_guard_class(parent_cursor),
            "holder_cover": "holder_cover" in declared, "gives_access": self.gives_access(cursor.result_type),
            "builds": self.key_of(parent_cursor) if cursor.kind == self.kinds.CONSTRUCTOR else "",
            "view": self.ways_of(parent_cursor.type if cursor.kind == self.kinds.CONSTRUCTOR else cursor.result_type),
            "outlet": self.outlet_of(cursor.result_type) if cursor.kind != self.kinds.CONSTRUCTOR else NO_TYPES,
            "reach": {index: self.reach_of(item.type) for index, item in enumerate(parameters) if self.is_view(item.type)},
            "types": [item.type.get_canonical().spelling for item in parameters], "outputs": self.outputs(cursor), "keeps": self.keeps_entities(cursor.result_type),
            "lends_result": self.lent_to_caller(cursor.result_type), "lends_outputs": [item.spelling for item in parameters if self.is_assigned(item.type) and self.borrows_entity(self.behind(item.type))],
            "gives_reference": GIVES_REFERENCE in flags and self.borrowed_target(cursor.result_type) is not None,
            "idle_tag": GIVES_REFERENCE in flags and self.borrowed_target(cursor.result_type) is None,
            "returns_place": cursor.result_type.get_canonical().kind == self.ci.TypeKind.LVALUEREFERENCE,
            **self.facts_of_owner(parent_cursor if parent else None),
        }

    def runs_unseen(self, cursor) -> bool:
        """Whether a function of a template runs without a call that names an instance: its destructor has none, nor has a constructor that the compiler calls, and a base may stand for its class."""

        is_special = cursor.kind == self.kinds.CONSTRUCTOR and self.is_special_constructor(cursor)
        return is_special or cursor.kind == self.kinds.DESTRUCTOR or (cursor.kind in self._method_kinds and self.is_virtual(cursor))

    def is_virtual(self, cursor) -> bool:
        """Whether a base may stand for the class of a method; in a template Clang says so only where the word is written."""

        attributes = (self.kinds.CXX_OVERRIDE_ATTR, self.kinds.CXX_FINAL_ATTR)
        return cursor.is_virtual_method() or any(child.kind in attributes for child in cursor.get_children()) or bool(self.overridden(cursor))

    def source_of(self, field) -> str:
        """Who covers what a field keeps, by its marks and its type."""

        marks = self.annotations(field)
        return (
            "link" if "provides_cover" in marks and self.is_linked(field) else "owner" if "provides_cover" in marks
            else "holder" if "holder_cover" in marks and self.names_one_entity(field) else "near" if "holder_cover" in marks
            else "free" if "any_thread" in marks and self.type_kind(field.type) == "function" else "shared" if self.has_own_lock(field) and not self.only_counts(field.type)
            else "plain" if field.kind == self.kinds.FIELD_DECL and not self.keeps_entities(field.type) else ""
        )

    def first_value_of(self, field, line: int) -> tuple:
        """The target of an initializer; a field that says who holds whom has to say the truth from its first value on."""

        marks = self.annotations(field)
        guarded, source = (self.guarded_field(field), self.source_of(field)) if marks & HOLDER_MARKS else ("", "parts" if self.has_lists(field.type) else "")

        # Another file may be the first that uses the field
        if field.kind == self.kinds.FIELD_DECL:
            self.remember_ways(field.spelling, field.type, self.view_fields)

        return "member", field.spelling, ("var", "this"), "no_scripts" in marks, self.type_kind(field.type), guarded, line, source

    def initializers(self, cursor, line: int) -> list:
        """Constructor initializers as assignments, so a callback stored in a field is checked like any other."""

        result = []
        field = None

        for child in cursor.get_children():
            if child.kind == self.kinds.MEMBER_REF:
                field = child.referenced
            elif child.kind.is_expression():
                self.judge_way(field.type if field is not None else child.type, child, is_leaving=True)

                if field is not None:
                    self.mark_bound(field.type, [child])

                value = self.expression(child)

                if field is not None and self.opens_functions(field.type):
                    self.lend_callbacks(child)
                if field is None and value is not None and (value[0] != "call" or value[2] != value[3]) and self.has_lists(child.type):
                    field = child.type.get_canonical().get_declaration()  # A base class that no constructor makes
                if field is not None:
                    result.append(("expr", ("assign", self.first_value_of(field, line), value), line))
                elif value is not None:
                    result.append(("expr", value, line))

                field = None

        return result

    def collect_overrides(self, cursor, usr: str) -> None:
        for base in self.overridden(cursor):
            # A call may name the method of an instance or that of its template
            self.overrides.update((usr, self.identity(item)) for item in (base, self.template_of(base)) if item is not None)

            if self.place(base)[1] != "audited":
                self.called_by_libraries.add(usr)

        if self.is_template(cursor) and any(base.get_declaration().kind not in self._class_kinds for base in self.bases_of(cursor.semantic_parent)):
            self.give_up(cursor, "a method of a template whose base class is known to its instances only")

    def overridden(self, cursor) -> list:
        """The methods that one overrides."""

        lib = self.ci.conf.lib
        count = ctypes.c_uint()
        items = ctypes.POINTER(self.ci.Cursor)()
        lib.clang_getOverriddenCursors(cursor, ctypes.byref(items), ctypes.byref(count))
        result = [self.ci.Cursor.from_buffer_copy(items[index]) for index in range(count.value)]

        for base in result:
            base._tu = cursor._tu

        if count.value:
            lib.clang_disposeOverriddenCursors(items)

        # In a template Clang links no method to a base that depends on the arguments, so the name has to tell
        return [*result, *self.namesakes(cursor, cursor.semantic_parent)] if self.is_template(cursor) else result

    def namesakes(self, cursor, declaration) -> list:
        """The virtual methods in the bases of a class that are called like a method and take as many arguments."""

        result = []

        for owner in (base.get_declaration() for base in self.bases_of(declaration)):
            source = self.definition_of(self.template_of(owner) or owner)
            methods = [child for child in source.get_children() if child.kind == cursor.kind and child.spelling == cursor.spelling] if source is not None else []
            result.extend(method for method in methods if self.count_parameters(method) == self.count_parameters(cursor) and self.is_virtual(method))
            result.extend(self.namesakes(cursor, owner))

        return result

    def count_parameters(self, cursor) -> int:
        return sum(child.kind == self.kinds.PARM_DECL for child in cursor.get_children())


def extract(request: dict) -> dict:
    cindex = load_clang(request.get("libclang"))
    unit = cindex.Index.create().parse(request["source"], args=request["arguments"])
    errors = [str(item) for item in unit.diagnostics if item.severity >= cindex.Diagnostic.Error]
    extractor = Extractor(cindex, request)

    if not errors:
        extractor.walk(unit.cursor)
        extractor.read_instances()
        extractor.judge_instances()

    return {
        "errors": errors, "functions": extractor.functions, "lambdas": extractor.lambdas, "closures": extractor.closures, "overrides": extractor.overrides,
        "called_by_libraries": extractor.called_by_libraries,
        "declarations": extractor.declarations, "callees": extractor.callees, "captures": extractor.captures,
        "quiet_variables": extractor.quiet_variables, "exposed": extractor.exposed, "addressed": extractor.addressed, "fixed": extractor.fixed, "snapshots": extractor.snapshots, "loners": extractor.loners, "near": extractor.near, "lineages": extractor.lineages, "bindings": extractor.bindings, "taken": extractor.taken,
        "borrowed": extractor.borrowed, "handles": extractor.handles, "nullable": extractor.nullable, "stray_lambdas": extractor.stray_lambdas,
        "borrowers": extractor.borrowers, "unheld_fields": extractor.unheld_fields, "links": extractor.links, "engine_classes": extractor.engine_classes, "homes": extractor.homes,
        "references": extractor.references, "iterators": extractor.iterators, "loose_variables": extractor.loose_variables,
        "unread": extractor.unread, "outside": extractor.outside, "heirs": extractor.heirs, "opaque_fields": extractor.opaque_fields, "clear_fields": extractor.clear_fields,
        "open_ways": extractor.open_ways, "open_classes": extractor.open_classes, "views": extractor.views, "view_fields": extractor.view_fields,
        "trusted_classes": extractor.trusted_classes, "static_lists": extractor.static_lists, "contents": extractor.contents, "outlets": extractor.outlets, "targets": extractor.targets, "renames": extractor.renames,
        "lasting": extractor.lasting, "kept_lists": extractor.kept_lists, "insides": extractor.insides, "passing": extractor.passing, "loose_classes": extractor.loose_classes,
    }


def main(argv: list[str]) -> int:
    request = json.loads(Path(argv[0]).read_text(encoding="utf-8"))
    sys.setrecursionlimit(10000)
    response = extract(request)
    Path(argv[1]).write_bytes(pickle.dumps(response))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
