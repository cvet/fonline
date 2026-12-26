"""libclang worker of the entity-lifetime audit: one translation unit in, compact statement trees out.

Every unit runs in its own process (``python entity_lifetime_ast.py <request.json> <response.pickle>``), so a crash
inside libclang names its file instead of taking the audit down.  The analysis itself lives in ``entity_lifetime.py``.

Expressions and statements are nested tuples whose first element is the node kind:

- ``('var', id)``, ``('bool', value)``, ``('member', name, base, quiet, kind)``, ``('lambda', key)``, ``('other', [exprs])``;
- ``('record', [(field, expr)])`` for a braced record that holds entities;
- ``('call', usr, name, parent, object, [arguments], line, returns)`` with ``returns`` in ``'entity' | 'list' | ''``;
- ``('and' | 'or', left, right)``, ``('not', expr)``, ``('cond', test, yes, no)``, ``('assign', target, value)``,
  ``('throw', [exprs], line)``;
- ``('seq', [stmts])``, ``('decls', [stmts])``, ``('expr', expr, line)``, ``('decl', id, kind, init, line)``, ``('ban',)``,
  ``('if', test, then, else, line)``, ``('range', [ids], kind, expr, body, line)``,
  ``('loop', [init], test, [step], body, line)``,
  ``('do', body, test, line)``, ``('ret', expr, line)``, ``('break',)``, ``('continue',)``,
  ``('try', body, [handlers], line)``, ``('switch', expr, body)``, ``('case', stmt)``.
"""

from __future__ import annotations

import ctypes
import json
import pickle
import re
import sys
from pathlib import Path


ANNOTATION_PREFIX = "fo::"
SMART_POINTERS = {"ptr", "nptr", "refcount_ptr", "refcount_nptr", "propagate_const"}
CONTAINERS = {
    "vector", "small_vector", "span", "array", "map", "unordered_map", "multimap", "set", "unordered_set", "optional",
    "pair", "tuple", "deque", "list", "subrange", "ref_view", "owning_view",
}
FUNCTION_OBJECTS = {"function", "copyable_function", "move_only_function", "function_ref", "fu2_function"}
MARKER = re.compile(r"\bFO_VALIDATE_ENTITY\s*\(([^)]*)\)")
EXPORT = re.compile(r"\bFO_SCRIPT_API\b")
DEFERRED = re.compile(rb"\bFO_DEFERRED\b")
BAN_CLASS = "EntityDestructionBan"
UNARY_NOT = 10
BINARY_MEMBER_POINTERS = (1, 2)
BINARY_AND, BINARY_OR, BINARY_ASSIGN = 20, 21, 22


def load_clang(library: str | None):
    import clang.cindex as cindex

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
    return cindex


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
        self.overrides: set[tuple[str, str]] = set()
        self.declarations: dict[str, list[dict]] = {}
        self.callees: dict[str, dict] = {}
        self.quiet_variables: set[str] = set()
        self.captures: dict[str, tuple] = {}
        self._entity_classes: dict[str, bool] = {}
        self._kinds_of_types: dict[str, str] = {}
        self._paths: dict[str, tuple[str, str]] = {}
        self._texts: dict[str, list[str]] = {}
        self._bytes: dict[str, bytes] = {}
        self._function_kinds = {
            self.kinds.CXX_METHOD, self.kinds.FUNCTION_DECL, self.kinds.CONSTRUCTOR, self.kinds.DESTRUCTOR,
            self.kinds.FUNCTION_TEMPLATE, self.kinds.CONVERSION_FUNCTION,
        }
        self._class_kinds = {
            self.kinds.CLASS_DECL, self.kinds.STRUCT_DECL, self.kinds.CLASS_TEMPLATE,
            self.kinds.CLASS_TEMPLATE_PARTIAL_SPECIALIZATION,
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

    def variable(self, cursor) -> str:
        location = cursor.location
        name = f"{cursor.spelling}@{location.line}:{location.column}"

        if "no_scripts" in self.annotations(cursor):
            self.quiet_variables.add(name)

        return name

    def annotations(self, cursor) -> set[str]:
        return {
            child.spelling[len(ANNOTATION_PREFIX):]
            for child in cursor.get_children()
            if child.kind == self.kinds.ANNOTATE_ATTR and child.spelling.startswith(ANNOTATION_PREFIX)
        }

    def text(self, function, body) -> str:
        name = function.location.file.name

        if name not in self._texts:
            self._texts[name] = Path(name).read_text(encoding="utf-8-sig", errors="replace").split("\n")

        start = function.extent.start if function.extent.start.file is not None else function.location
        return "\n".join(self._texts[name][start.line - 1:body.extent.end.line])

    # Types

    def is_entity_class(self, declaration) -> bool:
        """Whether a class derives from Entity and no class on the way is marked as living for the whole session."""

        usr = declaration.get_usr()

        if usr in self._entity_classes:
            return self._entity_classes[usr]

        self._entity_classes[usr] = False
        definition = declaration.get_definition()
        result = declaration.spelling == "Entity" and declaration.semantic_parent.kind in (self.kinds.NAMESPACE, self.kinds.TRANSLATION_UNIT)

        if definition is not None:
            if "never_destroyed" in self.annotations(definition):
                self._entity_classes[usr] = False
                return False

            for child in definition.get_children():
                if child.kind != self.kinds.CXX_BASE_SPECIFIER:
                    continue

                base = child.type.get_canonical().get_declaration()

                if self._derives_from_session_class(base):
                    result = False
                    break
                if self.is_entity_class(base):
                    result = True

        self._entity_classes[usr] = result
        return result

    def _derives_from_session_class(self, declaration) -> bool:
        definition = declaration.get_definition()

        if definition is None:
            return False
        if "never_destroyed" in self.annotations(definition):
            return True

        return any(
            self._derives_from_session_class(child.type.get_canonical().get_declaration())
            for child in definition.get_children()
            if child.kind == self.kinds.CXX_BASE_SPECIFIER
        )

    def type_kind(self, value_type) -> str:
        """'entity' for one entity handle, 'list' for a container of handles, 'function' for a function object, else ''."""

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

        declaration = value_type.get_declaration()

        if declaration.kind not in self._class_kinds:
            return ""
        if self.is_entity_class(declaration):
            return "entity" if indirect else ""

        name = declaration.spelling
        count = value_type.get_num_template_arguments()

        if name in FUNCTION_OBJECTS:
            return "function"

        if name in SMART_POINTERS and count > 0:
            target = value_type.get_template_argument_type(0).get_canonical().get_declaration()
            return "entity" if target.kind in self._class_kinds and self.is_entity_class(target) else ""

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

    def group(self, items: list):
        return items[0] if len(items) == 1 else ("other", items) if items else None

    def expression(self, cursor):
        kinds = self.kinds
        kind = cursor.kind

        if kind == kinds.CXX_THIS_EXPR:
            return ("var", "this")
        if kind == kinds.DECL_REF_EXPR:
            return self.reference(cursor)
        if kind == kinds.MEMBER_REF_EXPR:
            base = self.expressions(self.children(cursor))
            referenced = cursor.referenced
            quiet = referenced is not None and "no_scripts" in self.annotations(referenced)
            return ("member", cursor.spelling, base[0] if base else ("var", "this"), quiet, self.type_kind(cursor.type))
        if kind == kinds.CALL_EXPR:
            return self.call(cursor)
        if kind == kinds.UNARY_OPERATOR:
            items = self.expressions(cursor.get_children())

            if self.ci.conf.lib.clang_getCursorUnaryOperatorKind(cursor) == UNARY_NOT:
                return ("not", items[0] if items else None)

            return self.group(items)
        if kind == kinds.BINARY_OPERATOR:
            operator = self.ci.conf.lib.clang_getCursorBinaryOperatorKind(cursor)
            items = [self.expression(child) for child in cursor.get_children()]

            if len(items) == 2 and operator in (BINARY_AND, BINARY_OR, BINARY_ASSIGN):
                name = {BINARY_AND: "and", BINARY_OR: "or", BINARY_ASSIGN: "assign"}[operator]
                return (name, items[0], items[1])

            return self.group([item for item in items if item is not None])
        if kind == kinds.CONDITIONAL_OPERATOR:
            items = [self.expression(child) for child in cursor.get_children()]
            return ("cond", *items) if len(items) == 3 else self.group([item for item in items if item is not None])
        if kind == kinds.CXX_THROW_EXPR:
            return ("throw", self.expressions(cursor.get_children()), cursor.extent.start.line)
        if kind == kinds.LAMBDA_EXPR:
            return self.lambda_expression(cursor)
        if kind == kinds.INIT_LIST_EXPR:
            record = self.record(cursor)

            if record is not None:
                return record
        if kind == kinds.CXX_BOOL_LITERAL_EXPR:
            token = next(iter(cursor.get_tokens()), None)
            return ("bool", token is not None and token.spelling == "true")

        return self.group(self.expressions(self.children(cursor)))

    def record(self, cursor):
        """A braced record with entity fields, so the fields can be followed back to the values they were built from."""

        declaration = cursor.type.get_canonical().get_declaration()

        if declaration.kind not in (self.kinds.STRUCT_DECL, self.kinds.CLASS_DECL) or declaration.get_num_template_arguments() > 0:
            return None

        fields = list(cursor.type.get_canonical().get_fields())
        children = self.children(cursor)

        # The fields of a closure have no names: a braced lambda is the lambda itself
        if len(fields) != len(children) or not all(field.spelling for field in fields) or not any(self.type_kind(field.type) == "entity" for field in fields):
            return None

        return ("record", [(field.spelling, self.expression(child)) for field, child in zip(fields, children)])

    def reference(self, cursor):
        referenced = cursor.referenced

        if referenced is None:
            return None

        kinds = self.kinds

        if referenced.kind in (kinds.VAR_DECL, kinds.PARM_DECL, kinds.UNEXPOSED_DECL) or "BINDING" in str(referenced.kind):
            name = self.variable(referenced)

            # An init-capture has no declaration statement: its initializer is found through the variable itself
            if referenced.kind == kinds.VAR_DECL and referenced.semantic_parent is not None and name not in self.captures:
                if referenced.semantic_parent.kind == kinds.CXX_METHOD and referenced.semantic_parent.spelling == "operator()":
                    self.captures[name] = ()
                    items = self.expressions(self.children(referenced))
                    self.captures[name] = (self.group(items), self.type_kind(referenced.type))

            return ("var", name)

        return None

    def lambda_expression(self, cursor):
        kinds = self.kinds
        start = cursor.extent.start
        key = f"lambda@{start.line}:{start.column}:{start.offset}"

        if key not in self.lambdas:
            entry = {"params": [], "body": None, "line": start.line, "path": self.place(cursor)[0], "deferred": False}
            self.lambdas[key] = entry

            for child in cursor.get_children():
                if child.kind == kinds.PARM_DECL:
                    entry["params"].append((self.variable(child), self.type_kind(child.type)))
                elif child.kind == kinds.COMPOUND_STMT:
                    entry["deferred"] = DEFERRED.search(self.header_text(cursor, child)) is not None
                    entry["body"] = self.statement(child)

        return ("lambda", key)

    def header_text(self, cursor, body) -> bytes:
        """Source between the start of a lambda or a loop and its body."""

        name = cursor.extent.start.file.name

        if name not in self._bytes:
            self._bytes[name] = Path(name).read_bytes()

        return self._bytes[name][cursor.extent.start.offset:body.extent.start.offset]

    def call(self, cursor):
        kinds = self.kinds
        referenced = cursor.referenced
        children = self.children(cursor)
        line = cursor.extent.start.line
        returns = self.type_kind(cursor.type)

        if referenced is None:
            if children and self.is_member_pointer(children[0]):
                return ("call", "", "operator()", "function", self.expression(children[0]), self.expressions(children[1:]), line, returns)

            return self.group(self.expressions(children))

        arguments = [argument for argument in cursor.get_arguments() if argument is not None]

        # A call through a function pointer: the callee is a variable, not a function
        if referenced.kind in (kinds.VAR_DECL, kinds.PARM_DECL, kinds.FIELD_DECL):
            target = self.expression(children[0]) if children else None
            return ("call", "", "operator()", "function", target, [self.expression(item) for item in arguments], line, returns)

        usr = self.identity(referenced)
        name = referenced.spelling if referenced.spelling.startswith("operator") else referenced.spelling.split("<")[0]
        parent_cursor = referenced.semantic_parent
        parent = parent_cursor.spelling if parent_cursor is not None else ""
        is_member = referenced.kind in (kinds.CXX_METHOD, kinds.CONVERSION_FUNCTION, kinds.DESTRUCTOR) or (
            referenced.kind == kinds.FUNCTION_TEMPLATE and parent_cursor is not None and parent_cursor.kind in self._class_kinds)
        target = None

        if is_member:
            if name.startswith("operator") and children:
                target = self.expression(children[0])
                arguments = [argument for argument in arguments if argument != children[0]]
            else:
                probe = next((child for child in children if child.kind == kinds.MEMBER_REF_EXPR), children[0] if children else None)

                while probe is not None and probe.kind != kinds.MEMBER_REF_EXPR:
                    probe = next(iter(probe.get_children()), None)

                if probe is not None:
                    base = self.expressions(self.children(probe))
                    target = base[0] if base else ("var", "this")
                elif not referenced.is_static_method():
                    target = ("var", "this")

        self.remember_callee(usr, name, parent, referenced)
        return ("call", usr, name, parent, target, [self.expression(item) for item in arguments], line, returns)

    def identity(self, cursor) -> str:
        """The key of a function in every table; Clang names no member of a class template with a class-type argument."""

        usr = cursor.get_usr()

        if usr:
            return usr

        template = self.template_of(cursor)
        usr = template.get_usr() if template is not None else ""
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
            "accepts": set(), "no_scripts": set(), "owns": set(), "covers": set(), "provides_cover": False, "pack": None,
            "template": template.get_usr() if template is not None else "",
        }
        self.callees[usr] = entry

        for source in sources:
            if source is None:
                continue

            marks = self.annotations(source)
            entry["runs_scripts"] |= "runs_scripts" in marks
            entry["provides_cover"] |= "provides_cover" in marks
            self.read_parameters(source, entry)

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

            for mark, field in (("accepts_destroyed", "accepts"), ("no_scripts", "no_scripts"), ("owns_destruction", "owns"), ("requires_cover", "covers")):
                if mark in marks:
                    entry[field].add(index)

                    if parameter.type.kind == self.ci.TypeKind.UNEXPOSED and "..." in parameter.type.spelling:
                        entry["pack"] = index if entry["pack"] is None else min(entry["pack"], index)

    # Statements

    def declaration(self, cursor):
        kinds = self.kinds
        items = []

        for child in ([cursor] if cursor.kind == kinds.VAR_DECL else cursor.get_children()):
            if child.kind == kinds.VAR_DECL and child.type.get_canonical().get_declaration().spelling == BAN_CLASS:
                items.append(("ban",))
            elif child.kind == kinds.VAR_DECL or child.kind == kinds.UNEXPOSED_DECL or "BINDING" in str(child.kind):
                initializers = self.expressions(self.children(child))
                initializer = initializers[-1] if len(initializers) == 1 else ("other", initializers) if initializers else None
                items.append(("decl", self.variable(child), self.type_kind(child.type), initializer, child.extent.start.line))

        return ("decls", items)

    def statement(self, cursor):
        kinds = self.kinds
        kind = cursor.kind
        children = list(cursor.get_children())
        line = cursor.extent.start.line

        if kind == kinds.COMPOUND_STMT:
            return ("seq", [self.statement(child) for child in children])
        if kind in (kinds.DECL_STMT, kinds.VAR_DECL):
            return self.declaration(cursor)
        if kind == kinds.IF_STMT:
            return self.if_statement(children, line)
        if kind == kinds.CXX_FOR_RANGE_STMT:
            return self.range_statement(children, line)
        if kind == kinds.FOR_STMT:
            return self.for_statement(cursor, children, line)
        if kind == kinds.WHILE_STMT:
            return ("loop", [self.statement(child) for child in children[:-2]], self.expression(children[-2]), [], self.statement(children[-1]), line)
        if kind == kinds.DO_STMT:
            return ("do", self.statement(children[0]), self.statement(children[-1]), line)
        if kind == kinds.RETURN_STMT:
            return ("ret", self.expression(children[0]) if children else None, line)
        if kind == kinds.BREAK_STMT:
            return ("break",)
        if kind == kinds.CONTINUE_STMT:
            return ("continue",)
        if kind == kinds.CXX_TRY_STMT:
            return ("try", self.statement(children[0]), [self.statement(child) for child in children[1:]], line)
        if kind == kinds.CXX_CATCH_STMT:
            return self.statement(children[-1])
        if kind == kinds.SWITCH_STMT:
            return ("switch", self.expression(children[-2]) if len(children) > 1 else None, self.statement(children[-1]))
        if kind in (kinds.CASE_STMT, kinds.DEFAULT_STMT):
            return ("case", self.statement(children[-1]) if children else ("seq", []))
        if kind.is_statement():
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

        test = self.group(self.expressions(parts[1]))
        return ("loop", [self.statement(item) for item in parts[0]], test, [self.statement(item) for item in parts[2]], self.statement(body), line)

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

    def if_statement(self, children: list, line: int):
        split = next((index for index, child in enumerate(children) if index > 0 and child.kind.is_statement()), None)

        if split is None:
            return ("seq", [self.statement(child) for child in children])

        head = children[:split]
        other = self.statement(children[split + 1]) if split + 1 < len(children) else None
        node = ("if", self.expression(head[-1]), self.statement(children[split]), other, line)
        prefix = [self.statement(child) for child in head[:-1]]
        return ("seq", [*prefix, node]) if prefix else node

    def range_statement(self, children: list, line: int):
        variable = next((child for child in children if child.kind == self.kinds.VAR_DECL), None)
        names: list[str] = []
        kind = ""

        if variable is not None:
            kind = self.type_kind(variable.type)
            names = [self.variable(variable), *(self.variable(child) for child in variable.get_children() if "BINDING" in str(child.kind))]

        source = self.expressions(child for child in children[:-1] if child is not variable and child.kind.is_expression())
        return ("range", names, kind, ("other", source), self.statement(children[-1]), line)

    # Functions

    def walk(self, cursor) -> None:
        kinds = self.kinds

        for child in cursor.get_children():
            if child.kind in (kinds.NAMESPACE, kinds.UNEXPOSED_DECL, kinds.LINKAGE_SPEC):
                self.walk(child)
                continue
            if self.place(child)[1] != "audited":
                continue
            if child.kind in self._class_kinds:
                self.walk(child)
                continue
            if child.kind in self._function_kinds:
                self.function(child)

    def function(self, cursor) -> None:
        usr = self.identity(cursor)
        display = self.place(cursor)[0]
        parent_cursor = cursor.semantic_parent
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

        self.declarations.setdefault(usr, []).append({
            "name": qualified, "path": display, "line": line, "column": column, "definition": cursor.is_definition(),
            "runs_scripts": "runs_scripts" in marks, "provides_cover": "provides_cover" in marks,
            "template": cursor.kind == self.kinds.FUNCTION_TEMPLATE or (
                bool(parent) and parent_cursor.kind not in (self.kinds.CLASS_DECL, self.kinds.STRUCT_DECL)),
        })

        if cursor.kind == self.kinds.CXX_METHOD:
            self.collect_overrides(cursor, usr)
        if not cursor.is_definition():
            return

        body = next((child for child in cursor.get_children() if child.kind == self.kinds.COMPOUND_STMT), None)

        if body is None:
            return

        contract = {"accepts": set(), "no_scripts": set(), "owns": set(), "covers": set(), "pack": None}
        self.read_parameters(cursor, contract)

        if cursor.canonical is not None and cursor.canonical != cursor:
            self.read_parameters(cursor.canonical, contract)

        text = self.text(cursor, body)
        marker = MARKER.search(text)
        parameters = [child for child in cursor.get_children() if child.kind == self.kinds.PARM_DECL]
        initializers = self.initializers(cursor, line)
        statement = self.statement(body)
        self.functions[usr] = {
            "usr": usr, "name": qualified, "parent": parent, "path": display, "line": line,
            "params": [(self.variable(item), self.type_kind(item.type)) for item in parameters],
            "flags": tuple(flag.strip() for flag in marker.group(1).split(",")) if marker else (),
            "export": EXPORT.search(text.split("{", maxsplit=1)[0]) is not None,
            "entity_this": bool(parent) and self.is_entity_class(parent_cursor),
            "body": ("seq", [*initializers, statement]) if initializers else statement,
            "accepts": contract["accepts"], "owns": contract["owns"], "covers": contract["covers"],
            "types": [item.type.spelling for item in parameters],
        }

    def initializers(self, cursor, line: int) -> list:
        """Constructor initializers as assignments, so a callback stored in a field is checked like any other."""

        result = []
        field = None

        for child in cursor.get_children():
            if child.kind == self.kinds.MEMBER_REF:
                field = child.referenced
            elif child.kind.is_expression():
                value = self.expression(child)

                if field is not None:
                    target = ("member", field.spelling, ("var", "this"), "no_scripts" in self.annotations(field), self.type_kind(field.type))
                    result.append(("expr", ("assign", target, value), line))
                elif value is not None:
                    result.append(("expr", value, line))

                field = None

        return result

    def collect_overrides(self, cursor, usr: str) -> None:
        lib = self.ci.conf.lib
        count = ctypes.c_uint()
        items = ctypes.POINTER(self.ci.Cursor)()
        lib.clang_getOverriddenCursors(cursor, ctypes.byref(items), ctypes.byref(count))

        for index in range(count.value):
            base = items[index]
            base._tu = cursor._tu
            self.overrides.add((usr, base.get_usr()))

        if count.value:
            lib.clang_disposeOverriddenCursors(items)


def extract(request: dict) -> dict:
    cindex = load_clang(request.get("libclang"))
    unit = cindex.Index.create().parse(request["source"], args=request["arguments"])
    errors = [str(item) for item in unit.diagnostics if item.severity >= cindex.Diagnostic.Error]
    extractor = Extractor(cindex, request)

    if not errors:
        extractor.walk(unit.cursor)

    return {
        "errors": errors, "functions": extractor.functions, "lambdas": extractor.lambdas, "overrides": extractor.overrides,
        "declarations": extractor.declarations, "callees": extractor.callees, "captures": extractor.captures,
        "quiet_variables": extractor.quiet_variables,
    }


def main(argv: list[str]) -> int:
    request = json.loads(Path(argv[0]).read_text(encoding="utf-8"))
    sys.setrecursionlimit(10000)
    response = extract(request)
    Path(argv[1]).write_bytes(pickle.dumps(response))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
