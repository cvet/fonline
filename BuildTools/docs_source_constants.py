from __future__ import annotations

import re
from pathlib import Path

DEFAULTS_PATH = "Source/Common/ResourceDefaults.h"
NAMESPACES = ("ResourceExtensions", "ResourcePrefixes", "ResourceSuffixes")

_CONSTANT_RE = re.compile(r'string(?:_view)?\s+(\w+)\s*\{"([^"]*)"\}')


def _namespace_literals(defaults: str, namespace: str) -> dict[str, str]:
    block = re.search(
        rf"namespace {namespace}\s*\{{(?P<body>.*?)\n\}}", defaults, re.DOTALL
    )
    if block is None:
        raise ValueError(f"unable to read {namespace} from {DEFAULTS_PATH}")
    return dict(_CONSTANT_RE.findall(block.group("body")))


def inline_resource_constants(root: Path, text: str) -> str:
    """Replace resource-name constants in native source text with their literals.

    Documentation generators derive formats from source text; the named constants
    keep that text equivalent to the literal form they parse.
    """
    if not any(f"{namespace}::" in text for namespace in NAMESPACES):
        return text

    defaults = (root / DEFAULTS_PATH).read_text(encoding="utf-8")
    result = text

    for namespace in NAMESPACES:
        literals = _namespace_literals(defaults, namespace)

        def literal(match: re.Match[str], literals: dict[str, str] = literals) -> str:
            name = match.group("name")
            if name not in literals:
                return match.group(0)

            return '"' + literals[name] + '"'

        result = re.sub(
            rf"string\s*\{{{namespace}::(?P<name>\w+)\}}", literal, result
        )
        result = re.sub(rf"{namespace}::(?P<name>\w+)", literal, result)

    return result
