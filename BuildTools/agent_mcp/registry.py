"""Tools, resources, prompts, profiles and project extension points of the agent MCP gateway.

A game project extends the gateway with a Python module that defines ``register(registry)``. The module
receives a ``ToolRegistry`` and adds composite tools, resources, prompts, profiles, app tool mappings, a
readiness gate, launch recipes, call observers and a launch profile. The tools an application registers
through its agent host reach MCP without project code: the gateway generates them from the host catalog.
Registration happens before the gateway serves; afterwards the registry is only read.
"""

from __future__ import annotations

import hashlib
import importlib
import importlib.util
import json
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path
from types import ModuleType
from typing import TYPE_CHECKING, Any, Callable

from agent_client import SCOPES

if TYPE_CHECKING:
    from agent_mcp.context import ToolContext
    from agent_mcp.session import Endpoint


TOOL_NAME_PATTERN = re.compile(r"^[A-Za-z0-9_.-]{1,128}$")
TOOL_PREFIX_PATTERN = re.compile(r"^[A-Za-z0-9_.-]{0,64}$")
GROUP_NAME_PATTERN = re.compile(r"^[a-z][a-z0-9_-]{0,63}$")
MODULE_NAME_PATTERN = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*(\.[A-Za-z_][A-Za-z0-9_]*)*$")
RESOURCE_URI_PATTERN = re.compile(r"^[A-Za-z][A-Za-z0-9+.-]*:\S+$")
SCHEMA_TYPES = {"string", "integer", "number", "boolean", "object", "array", "null"}
CORE_GROUPS = ("gateway", "operations", "events", "resources", "launch")
PROJECT_GROUP = "project"
DEFAULT_PROFILE = "full"

MAX_TOOL_TIMEOUT_MS = 24 * 60 * 60 * 1000

ToolHandler = Callable[["ToolContext", dict[str, Any]], Any]
ReadinessCheck = Callable[["ToolContext", "Endpoint", dict[str, Any]], list[str]]
CallObserver = Callable[["CallRecord"], None]


class InvalidArguments(ValueError):
    """Tool arguments the caller must fix; reported as JSON-RPC error -32602."""


class ToolFailure(Exception):
    """A tool ran and failed; reported as a tool result with isError set."""

    def __init__(self, message: str, payload: dict[str, Any] | None = None) -> None:
        super().__init__(message)
        self.payload = payload if payload is not None else {"error": message}


class ProjectModuleError(RuntimeError):
    pass


@dataclass(frozen=True)
class ToolResult:
    content: list[dict[str, Any]]
    is_error: bool = False

    @staticmethod
    def json(payload: Any, is_error: bool = False) -> ToolResult:
        # Compact text: tool results land in agent context windows, where indentation only costs tokens
        text = json.dumps(payload, ensure_ascii=False, separators=(",", ":"))
        return ToolResult([{"type": "text", "text": text}], is_error)

    @staticmethod
    def text(text: str, is_error: bool = False) -> ToolResult:
        return ToolResult([{"type": "text", "text": text}], is_error)

    def to_mcp(self) -> dict[str, Any]:
        return {"content": list(self.content), "isError": self.is_error}


@dataclass(frozen=True)
class Tool:
    name: str
    description: str
    input_schema: dict[str, Any]
    handler: ToolHandler
    annotations: dict[str, Any] | None = None
    group: str = PROJECT_GROUP
    title: str | None = None
    # Schema the gateway enforces before the handler runs; generated app tools leave argument checks to the host
    validation_schema: dict[str, Any] | None = None
    # Deadline of every call in milliseconds; handlers honor it through their ToolContext
    timeout_ms: int | None = None

    def to_mcp(self) -> dict[str, Any]:
        result: dict[str, Any] = {"name": self.name, "description": self.description, "inputSchema": self.input_schema}

        if self.title:
            result["title"] = self.title

        if self.annotations:
            result["annotations"] = dict(self.annotations)

        return result

    def enforced_schema(self) -> dict[str, Any]:
        return self.input_schema if self.validation_schema is None else self.validation_schema


@dataclass(frozen=True)
class CallRecord:
    """One finished tools/call request as observers see it; response is None when the client cancelled it."""

    request_id: Any
    tool: str
    arguments: dict[str, Any]
    response: dict[str, Any] | None
    endpoint_ids: tuple[str, ...]
    started_at: float
    duration_ms: int
    cancelled: bool
    annotations: dict[str, Any] = field(default_factory=dict)

    @property
    def is_error(self) -> bool:
        """A JSON-RPC error or a tool result with isError set."""
        if self.response is None:
            return False

        result = self.response.get("result")
        return "error" in self.response or (isinstance(result, dict) and bool(result.get("isError")))

    @property
    def error(self) -> dict[str, Any] | None:
        """The JSON-RPC error object, if the request failed before or around the tool."""
        return None if self.response is None else self.response.get("error")

    def payload(self) -> Any:
        """The decoded JSON of the first text content, or None without a JSON text result."""
        result = None if self.response is None else self.response.get("result")
        content = result.get("content") if isinstance(result, dict) else None

        if not isinstance(content, list) or not content or not isinstance(content[0], dict):
            return None

        try:
            return json.loads(str(content[0].get("text", "")))
        except json.JSONDecodeError:
            return None


@dataclass(frozen=True)
class Resource:
    uri: str
    name: str
    description: str
    mime_type: str
    reader: Callable[["ToolContext"], str]

    def to_mcp(self) -> dict[str, Any]:
        return {"uri": self.uri, "name": self.name, "description": self.description, "mimeType": self.mime_type}


@dataclass(frozen=True)
class Prompt:
    name: str
    description: str
    arguments: list[dict[str, Any]]
    render: Callable[[dict[str, str]], str]

    def to_mcp(self) -> dict[str, Any]:
        return {"name": self.name, "description": self.description, "arguments": list(self.arguments)}


@dataclass(frozen=True)
class ToolProfile:
    """Named exposure: which gateway tool groups, which session scopes and which app tools reach the client."""

    name: str
    description: str
    groups: tuple[str, ...] | None = None
    scopes: tuple[str, ...] | None = None
    app_tools: bool = True
    app_groups: tuple[str, ...] | None = None

    def public(self) -> dict[str, Any]:
        return {
            "name": self.name,
            "description": self.description,
            "groups": None if self.groups is None else list(self.groups),
            "scopes": None if self.scopes is None else list(self.scopes),
            "appTools": self.app_tools,
            "appGroups": None if self.app_groups is None else list(self.app_groups),
        }


@dataclass(frozen=True)
class LaunchRecipe:
    name: str
    description: str
    arguments: dict[str, Any]


@dataclass(frozen=True)
class ReadinessGate:
    check: ReadinessCheck | None = None
    fields: tuple[str, ...] = ()
    resource: str | None = None


BUILTIN_PROFILES = (
    ToolProfile(DEFAULT_PROFILE, "Every gateway tool group and every scope the token grants."),
    ToolProfile(
        "operations",
        "Observation and audited operations of running applications: no launch tools, scopes limited to observe and operate.",
        groups=("gateway", "operations", "events", "resources"),
        scopes=("observe", "operate"),
    ),
)


@dataclass
class ToolRegistry:
    prefix: str = "fo_"
    app_prefix: str | None = None
    instructions: str = ""
    launch_profile: dict[str, Any] | None = None
    readiness: ReadinessGate = field(default_factory=ReadinessGate)
    actor: dict[str, Any] = field(default_factory=dict)
    _tools: dict[str, Tool] = field(default_factory=dict)
    _resources: dict[str, Resource] = field(default_factory=dict)
    _prompts: dict[str, Prompt] = field(default_factory=dict)
    _profiles: dict[str, ToolProfile] = field(default_factory=dict)
    _recipes: dict[str, LaunchRecipe] = field(default_factory=dict)
    project_root: Path | None = None
    _app_tool_names: dict[str, str] = field(default_factory=dict)
    _app_tool_namer: Callable[[str], str | None] | None = None
    _hidden_app_tools: set[str] = field(default_factory=set)
    _call_observers: list[CallObserver] = field(default_factory=list)
    _active: ToolProfile | None = None

    def __post_init__(self) -> None:
        for prefix in (self.prefix, self.app_prefix):
            if prefix is not None and not TOOL_PREFIX_PATTERN.fullmatch(prefix):
                raise ValueError(f"tool prefix must match {TOOL_PREFIX_PATTERN.pattern}: {prefix!r}")

        for profile in BUILTIN_PROFILES:
            self._profiles[profile.name] = profile

    @property
    def app_tool_prefix(self) -> str:
        return self.prefix if self.app_prefix is None else self.app_prefix

    def core_name(self, base_name: str) -> str:
        return self.prefix + base_name

    # Tools, resources and prompts

    def add_tool(
        self,
        name: str,
        handler: ToolHandler,
        *,
        description: str,
        input_schema: dict[str, Any] | None = None,
        annotations: dict[str, Any] | None = None,
        group: str = PROJECT_GROUP,
        title: str | None = None,
        replace: bool = False,
        timeout_ms: int | None = None,
    ) -> Tool:
        if not TOOL_NAME_PATTERN.fullmatch(name):
            raise ValueError(f"tool name must match {TOOL_NAME_PATTERN.pattern}: {name!r}")
        if not callable(handler):
            raise ValueError(f"tool {name} handler must be callable")
        if not isinstance(description, str) or not description.strip():
            raise ValueError(f"tool {name} needs a non-empty description")
        if not GROUP_NAME_PATTERN.fullmatch(group):
            raise ValueError(f"tool {name} group must match {GROUP_NAME_PATTERN.pattern}: {group!r}")
        if replace and name not in self._tools:
            raise ValueError(f"tool {name} cannot replace a tool that is not registered")
        if not replace and name in self._tools:
            raise ValueError(f"tool {name} is already registered; pass replace=True to override it explicitly")
        if timeout_ms is not None and (isinstance(timeout_ms, bool) or not isinstance(timeout_ms, int) or not 1 <= timeout_ms <= MAX_TOOL_TIMEOUT_MS):
            raise ValueError(f"tool {name} timeout_ms must be an integer between 1 and {MAX_TOOL_TIMEOUT_MS}")

        schema = object_schema({}) if input_schema is None else input_schema
        check_schema(schema, f"tool {name} inputSchema")
        tool = Tool(name, description.strip(), schema, handler, annotations, group, title, timeout_ms=timeout_ms)
        self._tools[name] = tool
        return tool

    def tool(
        self,
        name: str,
        *,
        description: str,
        input_schema: dict[str, Any] | None = None,
        annotations: dict[str, Any] | None = None,
        group: str = PROJECT_GROUP,
        title: str | None = None,
        replace: bool = False,
        timeout_ms: int | None = None,
    ) -> Callable[[ToolHandler], ToolHandler]:
        def decorator(handler: ToolHandler) -> ToolHandler:
            self.add_tool(
                name,
                handler,
                description=description,
                input_schema=input_schema,
                annotations=annotations,
                group=group,
                title=title,
                replace=replace,
                timeout_ms=timeout_ms,
            )
            return handler

        return decorator

    def add_resource(
        self, uri: str, reader: Callable[["ToolContext"], str], *, name: str, description: str, mime_type: str = "text/markdown"
    ) -> None:
        if not RESOURCE_URI_PATTERN.fullmatch(uri):
            raise ValueError(f"resource uri must be an absolute URI: {uri!r}")
        if uri in self._resources:
            raise ValueError(f"resource {uri} is already registered")
        if not callable(reader):
            raise ValueError(f"resource {uri} reader must be callable")

        self._resources[uri] = Resource(uri, name, description, mime_type, reader)

    def add_prompt(
        self,
        name: str,
        render: Callable[[dict[str, str]], str],
        *,
        description: str,
        arguments: list[dict[str, Any]] | None = None,
    ) -> None:
        if not TOOL_NAME_PATTERN.fullmatch(name):
            raise ValueError(f"prompt name must match {TOOL_NAME_PATTERN.pattern}: {name!r}")
        if name in self._prompts:
            raise ValueError(f"prompt {name} is already registered")
        if not callable(render):
            raise ValueError(f"prompt {name} renderer must be callable")

        self._prompts[name] = Prompt(name, description, list(arguments or []), render)

    # App tool exposure

    def map_app_tool(self, app_name: str, mcp_name: str) -> None:
        """Expose the application tool app_name under an explicit MCP name instead of the generated one."""
        if not TOOL_NAME_PATTERN.fullmatch(app_name) or not TOOL_NAME_PATTERN.fullmatch(mcp_name):
            raise ValueError(f"app tool mapping needs valid tool names: {app_name!r} -> {mcp_name!r}")
        if mcp_name in self._app_tool_names.values() and self._app_tool_names.get(app_name) != mcp_name:
            raise ValueError(f"MCP name {mcp_name} is already mapped to another app tool")

        self._app_tool_names[app_name] = mcp_name

    def set_app_tool_namer(self, namer: Callable[[str], str | None] | None) -> None:
        """Name generated application tools by a rule: namer returns the MCP name, or None for the default name.

        An explicit map_app_tool mapping and hide_app_tool take precedence over the rule.
        """
        self._app_tool_namer = namer

    def hide_app_tool(self, app_name: str) -> None:
        """Keep an application tool out of the generated MCP tools; the generic call tool can still reach it."""
        if not TOOL_NAME_PATTERN.fullmatch(app_name):
            raise ValueError(f"app tool name must match {TOOL_NAME_PATTERN.pattern}: {app_name!r}")

        self._hidden_app_tools.add(app_name)

    def app_tool_name(self, app_name: str) -> str | None:
        """MCP name of an application tool, or None when the project hides it."""
        if app_name in self._hidden_app_tools:
            return None

        mapped = self._app_tool_names.get(app_name)

        if mapped is not None:
            return mapped

        if self._app_tool_namer is not None:
            named = self._app_tool_namer(app_name)

            if named is not None:
                if not TOOL_NAME_PATTERN.fullmatch(named):
                    raise ValueError(f"app tool namer returned an invalid MCP name for {app_name}: {named!r}")

                return named

        return self.app_tool_prefix + app_name.replace(".", "_").replace("-", "_")

    # Profiles

    def add_profile(
        self,
        name: str,
        *,
        description: str,
        groups: list[str] | tuple[str, ...] | None = None,
        scopes: list[str] | tuple[str, ...] | None = None,
        app_tools: bool = True,
        app_groups: list[str] | tuple[str, ...] | None = None,
    ) -> ToolProfile:
        if not GROUP_NAME_PATTERN.fullmatch(name):
            raise ValueError(f"profile name must match {GROUP_NAME_PATTERN.pattern}: {name!r}")
        if name in self._profiles:
            raise ValueError(f"profile {name} is already registered")

        profile = ToolProfile(
            name,
            description,
            None if groups is None else _names(groups, "profile groups"),
            None if scopes is None else _scopes(scopes),
            bool(app_tools),
            None if app_groups is None else tuple(app_groups),
        )
        self._profiles[name] = profile
        return profile

    def profiles(self) -> list[ToolProfile]:
        return list(self._profiles.values())

    def activate(self, name: str, *, groups: list[str] | None = None, scopes: list[str] | None = None) -> ToolProfile:
        """Select the profile served to the MCP client; explicit groups or scopes override the profile's own."""
        profile = self._profiles.get(name)

        if profile is None:
            raise ValueError(f"unknown profile {name!r}; known: {', '.join(self._profiles)}")

        if groups is not None:
            profile = ToolProfile(profile.name, profile.description, _names(groups, "groups"), profile.scopes, profile.app_tools, profile.app_groups)

        if scopes is not None:
            profile = ToolProfile(profile.name, profile.description, profile.groups, _scopes(scopes), profile.app_tools, profile.app_groups)

        self._active = profile
        return profile

    @property
    def active_profile(self) -> ToolProfile:
        return self._active or self._profiles[DEFAULT_PROFILE]

    # Launch, readiness, actor and instructions

    def set_launch_profile(self, profile: dict[str, Any]) -> None:
        if not isinstance(profile, dict):
            raise ValueError("launch profile must be a JSON object")

        self.launch_profile = profile

    def add_launch_recipe(self, name: str, *, description: str, arguments: dict[str, Any]) -> None:
        """A named set of launch arguments, for example a role with its sub-configs and client count."""
        if not GROUP_NAME_PATTERN.fullmatch(name):
            raise ValueError(f"launch recipe name must match {GROUP_NAME_PATTERN.pattern}: {name!r}")
        if name in self._recipes:
            raise ValueError(f"launch recipe {name} is already registered")
        if not isinstance(arguments, dict) or "recipe" in arguments:
            raise ValueError(f"launch recipe {name} arguments must be an object without a nested recipe")

        self._recipes[name] = LaunchRecipe(name, description, dict(arguments))

    def launch_recipes(self) -> list[LaunchRecipe]:
        return list(self._recipes.values())

    def launch_recipe(self, name: str) -> LaunchRecipe | None:
        return self._recipes.get(name)

    def set_readiness(
        self, check: ReadinessCheck | None = None, *, fields: list[str] | tuple[str, ...] = (), resource: str | None = None
    ) -> None:
        """Install the project readiness gate.

        Without a check, every named field must be truthy in the readiness document: the JSON of the app resource
        when one is named, otherwise the host status. Without fields the host status must report ready. A check is
        called as check(context, endpoint, arguments) and returns the names of the conditions still missing.
        """
        if check is not None and not callable(check):
            raise ValueError("readiness check must be callable")
        if any(not isinstance(name, str) or not name for name in fields):
            raise ValueError("readiness fields must be non-empty strings")
        if resource is not None and "://" not in resource:
            raise ValueError("readiness resource must be an application resource URI")

        self.readiness = ReadinessGate(check, tuple(fields), resource)

    def set_actor(self, actor: dict[str, Any]) -> None:
        """Fields merged into the actor object the gateway declares on every tool call."""
        if not isinstance(actor, dict):
            raise ValueError("actor must be a JSON object")

        self.actor = {**self.actor, **actor}

    def set_instructions(self, text: str) -> None:
        self.instructions = str(text)

    def add_call_observer(self, observer: CallObserver) -> None:
        """Call observer(record) after every tools/call, for example to keep a session journal.

        Observers run on the request thread after the response is decided; an exception is reported on stderr
        and never changes the response.
        """
        if not callable(observer):
            raise ValueError("call observer must be callable")

        self._call_observers.append(observer)

    def call_observers(self) -> list[CallObserver]:
        return list(self._call_observers)

    # Lookup

    def tools(self) -> list[Tool]:
        """Gateway and project tools the active profile exposes."""
        groups = self.active_profile.groups
        return [tool for tool in self._tools.values() if groups is None or tool.group in groups]

    def all_tools(self) -> list[Tool]:
        return list(self._tools.values())

    def get_tool(self, name: str) -> Tool | None:
        tool = self._tools.get(name)
        groups = self.active_profile.groups

        if tool is None or (groups is not None and tool.group not in groups):
            return None

        return tool

    def resources(self) -> list[Resource]:
        return list(self._resources.values())

    def get_resource(self, uri: str) -> Resource | None:
        return self._resources.get(uri)

    def prompts(self) -> list[Prompt]:
        return list(self._prompts.values())

    def get_prompt(self, name: str) -> Prompt | None:
        return self._prompts.get(name)


def _names(values: list[str] | tuple[str, ...], label: str) -> tuple[str, ...]:
    if isinstance(values, str) or any(not isinstance(value, str) or not GROUP_NAME_PATTERN.fullmatch(value) for value in values):
        raise ValueError(f"{label} must be a list of group names")

    return tuple(values)


def _scopes(values: list[str] | tuple[str, ...]) -> tuple[str, ...]:
    if isinstance(values, str) or any(value not in SCOPES for value in values):
        raise ValueError(f"scopes must be a list of: {', '.join(SCOPES)}")

    return tuple(scope for scope in SCOPES if scope in values)


def object_schema(properties: dict[str, Any], required: list[str] | None = None, *, additional: bool = False) -> dict[str, Any]:
    schema: dict[str, Any] = {"type": "object", "properties": dict(properties), "additionalProperties": additional}

    if required:
        schema["required"] = list(required)

    return schema


def check_schema(schema: Any, label: str) -> None:
    """Reject schemas that use keywords the gateway's validator does not enforce."""
    if not isinstance(schema, dict):
        raise ValueError(f"{label} must be an object")

    supported = {
        "type", "description", "properties", "required", "additionalProperties", "items", "enum",
        "minimum", "maximum", "minLength", "maxLength", "minItems", "maxItems", "default", "title",
    }
    unknown = sorted(set(schema) - supported)

    if unknown:
        raise ValueError(f"{label} uses unsupported schema keywords: {', '.join(unknown)}")

    types = schema.get("type")

    if types is not None:
        for name in types if isinstance(types, list) else [types]:
            if name not in SCHEMA_TYPES:
                raise ValueError(f"{label} has unsupported type {name!r}")

    for name, child in (schema.get("properties") or {}).items():
        check_schema(child, f"{label}.properties.{name}")

    if isinstance(schema.get("items"), dict):
        check_schema(schema["items"], f"{label}.items")

    additional = schema.get("additionalProperties")

    if isinstance(additional, dict):
        check_schema(additional, f"{label}.additionalProperties")


def validate_arguments(schema: dict[str, Any], value: Any, path: str = "arguments") -> None:
    """Validate a value against the supported JSON Schema subset; raise InvalidArguments on the first mismatch."""
    types = schema.get("type")

    if types is not None:
        allowed = types if isinstance(types, list) else [types]

        if not any(_matches_type(value, name) for name in allowed):
            raise InvalidArguments(f"{path} must be {' or '.join(allowed)}")

    if "enum" in schema and value not in schema["enum"]:
        raise InvalidArguments(f"{path} must be one of {json.dumps(schema['enum'], ensure_ascii=False)}")

    if _matches_type(value, "number"):
        if "minimum" in schema and value < schema["minimum"]:
            raise InvalidArguments(f"{path} must be >= {schema['minimum']}")
        if "maximum" in schema and value > schema["maximum"]:
            raise InvalidArguments(f"{path} must be <= {schema['maximum']}")

    if isinstance(value, str):
        if "minLength" in schema and len(value) < schema["minLength"]:
            raise InvalidArguments(f"{path} must have at least {schema['minLength']} characters")
        if "maxLength" in schema and len(value) > schema["maxLength"]:
            raise InvalidArguments(f"{path} must have at most {schema['maxLength']} characters")

    if isinstance(value, list):
        if "minItems" in schema and len(value) < schema["minItems"]:
            raise InvalidArguments(f"{path} must have at least {schema['minItems']} items")
        if "maxItems" in schema and len(value) > schema["maxItems"]:
            raise InvalidArguments(f"{path} must have at most {schema['maxItems']} items")

        items = schema.get("items")

        if isinstance(items, dict):
            for index, item in enumerate(value):
                validate_arguments(items, item, f"{path}[{index}]")

    if isinstance(value, dict):
        properties = schema.get("properties") or {}

        for name in schema.get("required") or []:
            if name not in value:
                raise InvalidArguments(f"{path}.{name} is required")

        additional = schema.get("additionalProperties", True)

        for name, item in value.items():
            if name in properties:
                validate_arguments(properties[name], item, f"{path}.{name}")
            elif additional is False:
                raise InvalidArguments(f"{path}.{name} is not a known argument")
            elif isinstance(additional, dict):
                validate_arguments(additional, item, f"{path}.{name}")


def _matches_type(value: Any, name: str) -> bool:
    if name == "string":
        return isinstance(value, str)
    if name == "integer":
        return isinstance(value, int) and not isinstance(value, bool)
    if name == "number":
        return isinstance(value, (int, float)) and not isinstance(value, bool)
    if name == "boolean":
        return isinstance(value, bool)
    if name == "object":
        return isinstance(value, dict)
    if name == "array":
        return isinstance(value, list)
    return value is None


def load_project_module(spec: str, search_paths: list[Path]) -> ModuleType:
    """Import a project module by dotted name or by ``.py`` file path."""
    if spec.endswith(".py") or "/" in spec or "\\" in spec:
        path = Path(spec).resolve()

        if not path.is_file():
            raise ProjectModuleError(f"project module file not found: {path}")

        module_name = "agent_mcp_project_" + hashlib.sha256(str(path).encode("utf-8")).hexdigest()[:16]
        module_spec = importlib.util.spec_from_file_location(module_name, path)

        if module_spec is None or module_spec.loader is None:
            raise ProjectModuleError(f"project module cannot be loaded: {path}")

        module = importlib.util.module_from_spec(module_spec)
        # A project module may import its sibling helper modules
        sys.path.insert(0, str(path.parent))
        sys.modules[module_name] = module
        module_spec.loader.exec_module(module)
        return module

    if not MODULE_NAME_PATTERN.fullmatch(spec):
        raise ProjectModuleError(f"project module must be a dotted module name or a .py file path: {spec!r}")

    for search_path in reversed(search_paths):
        sys.path.insert(0, str(search_path.resolve()))

    try:
        return importlib.import_module(spec)
    except ModuleNotFoundError as exception:
        raise ProjectModuleError(f"project module {spec!r} was not found: {exception}") from exception


def register_project_module(registry: ToolRegistry, module: ModuleType) -> None:
    register = getattr(module, "register", None)

    if not callable(register):
        raise ProjectModuleError(f"project module {module.__name__} must define register(registry)")

    register(registry)
