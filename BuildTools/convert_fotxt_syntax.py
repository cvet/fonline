"""Convert raw ``.fotxt`` text packs from the removed brace syntax to the config-file syntax.

The whole converter, its tests and its CLI manifest entry are temporary compatibility
``FO_TEMPORARY_COMPAT(FotxtBraceSyntax, "2027-03-31")``: delete them together with the native marker.

Old entry: ``{Key1}{Key2}{Text}``, the value running to the first ``}``, possibly across lines.
New entry: ``Key1 Key2 = "Text"`` on one line, with ``\\`` and ``"`` escaped and every line break
of the value written as the two characters ``\\n``. Carriage returns that the old parser kept
inside multiline values are dropped, as the new parser drops them. Lines without an entry are
kept when blank or a ``#`` comment and are turned into comments otherwise, with a report line,
because the new parser rejects them. The conversion is deterministic and idempotent: an already
converted file (no brace entry) is left untouched.

Usage: ``python BuildTools/convert_fotxt_syntax.py [--check] <file-or-dir>...``. The exit status is 1
when ``--check`` finds a brace-syntax file or a file cannot be read or converted, otherwise 0.
"""

from __future__ import annotations

import argparse
import sys
from dataclasses import dataclass
from pathlib import Path

INVALID_KEY_CHARS = frozenset(' \t"#=')
BOM = "\ufeff"


@dataclass
class Conversion:
    text: str
    entries: int
    notes: list[str]


class ConversionError(Exception):
    pass


def _find_token(line: str, offset: int) -> tuple[str, int] | None:
    first = line.find("{", offset)
    if first < 0:
        return None
    last = line.find("}", first)
    if last < 0:
        return None
    return line[first + 1:last], last + 1


def escape_value(value: str) -> str:
    """Quoted single-line form of a value: ``\\``, ``"`` and line breaks escaped, carriage returns dropped."""
    escaped = value.replace("\r", "").replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n")
    return '"' + escaped + '"'


def format_entry(key1: str, key2: str, value: str) -> str:
    for part in (key1, key2):
        if any(ch in INVALID_KEY_CHARS for ch in part):
            raise ConversionError(f"key part {part!r} contains a space, tab, quote, '#' or '='")
    if not key1:
        raise ConversionError("entry has an empty first key")
    keys = f"{key1} {key2}" if key2 else key1
    return f"{keys} = {escape_value(value)}"


def convert_text(text: str) -> Conversion:
    """Convert one file body; raises ConversionError where the old parser failed too."""
    newline = "\r\n" if "\r\n" in text else "\n"
    bom = BOM if text.startswith(BOM) else ""
    body = text[len(bom):]
    lines = body.split("\n")
    out: list[str] = []
    notes: list[str] = []
    entries = 0
    index = 0

    while index < len(lines):
        line = lines[index].rstrip("\r")
        line_number = index + 1
        index += 1

        first = _find_token(line, 0)
        if line.find("{") < 0:
            stripped = line.strip()
            if stripped and not stripped.startswith("#"):
                line = "# " + line
                notes.append(f"line {line_number}: non-entry text turned into a comment")
            # A comment ending in a continuation would swallow the next entry
            if _is_continued(line):
                line = line.rstrip(" \t").removesuffix("\\").rstrip(" \t")
                notes.append(f"line {line_number}: trailing continuation backslash removed from a comment")
            out.append(line)
            continue

        if first is None:
            raise ConversionError(f"line {line_number}: unterminated first key")
        key1, offset = first

        second = _find_token(line, offset)
        if second is None:
            raise ConversionError(f"line {line_number}: missing second key")
        key2, offset = second

        value_start = line.find("{", offset)
        if value_start < 0:
            raise ConversionError(f"line {line_number}: missing text")

        raw = line[value_start + 1:]
        value_end = raw.find("}")
        while value_end < 0:
            if index >= len(lines):
                raise ConversionError(f"line {line_number}: text is not closed")
            raw += "\n" + lines[index].rstrip("\r")
            index += 1
            value_end = raw.find("}")

        prefix = line[:line.find("{")].strip()
        suffix = raw[value_end + 1:].strip()
        if prefix or suffix:
            notes.append(f"line {line_number}: text outside the entry braces was ignored by the old parser and is dropped")

        out.append(format_entry(key1, key2, raw[:value_end]))
        entries += 1

    return Conversion(bom + newline.join(out), entries, notes)


def _is_continued(line: str) -> bool:
    """True when the config reader joins the next physical line to this one (a trailing backslash after a blank)."""
    stripped = line.strip()
    return len(stripped) >= 2 and stripped[-1] == "\\" and stripped[-2] in " \t"


def is_converted(text: str) -> bool:
    """True when no logical line starts with ``{``; a line continued by a trailing `` \\`` joins the next one."""
    continued = False

    for line in text.removeprefix(BOM).split("\n"):
        if not continued and line.strip().startswith("{"):
            return False
        continued = _is_continued(line)

    return True


def iter_files(paths: list[Path]) -> list[Path]:
    files: list[Path] = []
    for path in paths:
        if path.is_dir():
            files.extend(sorted(path.rglob("*.fotxt")))
        else:
            files.append(path)
    return files


def create_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="convert_fotxt_syntax.py", description="Convert brace-syntax .fotxt files to the config-file syntax.")
    parser.add_argument("--check", action="store_true", help="Only report files that still use the brace syntax.")
    parser.add_argument("paths", nargs="+", type=Path, help="Files or directories with .fotxt files.")
    return parser


def main(argv: list[str] | None = None) -> int:
    args = create_parser().parse_args(argv)

    for stream in (sys.stdout, sys.stderr):
        reconfigure = getattr(stream, "reconfigure", None)
        if reconfigure is not None:
            reconfigure(encoding="utf-8", errors="replace")

    failed = False
    for path in iter_files(args.paths):
        try:
            text = path.read_bytes().decode("utf-8")
        except (OSError, UnicodeDecodeError) as error:
            print(f"{path}: {error}", file=sys.stderr)
            failed = True
            continue
        if is_converted(text):
            continue
        if args.check:
            print(f"{path}: uses the removed brace syntax")
            failed = True
            continue
        try:
            conversion = convert_text(text)
        except ConversionError as error:
            print(f"{path}: {error}", file=sys.stderr)
            failed = True
            continue
        path.write_bytes(conversion.text.encode("utf-8"))
        print(f"{path}: converted {conversion.entries} entries")
        for note in conversion.notes:
            print(f"  {note}")

    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
