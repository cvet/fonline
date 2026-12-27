"""Brace-to-ini `.fotxt` conversion checked against the Engine reader in `fo_formats`.

Temporary compatibility `FO_TEMPORARY_COMPAT(FotxtBraceSyntax, "2027-03-31")`: deleted together with the converter.

Every converted body is read back with `fo_formats.parse_fotxt`, the port of `ParseFotxt`, so a
conversion that changes a key or a value fails here rather than at the next bake.
"""

from __future__ import annotations

import sys
from pathlib import Path

import pytest


BUILDTOOLS_DIR = Path(__file__).resolve().parents[1]

sys.path.insert(0, str(BUILDTOOLS_DIR))
import convert_fotxt_syntax as cfs  # noqa: E402
import fo_formats as ff  # noqa: E402


def read_back(text: str) -> list[tuple[str, str, str]]:
    text_file = ff.parse_fotxt(cfs.add_section(text, "Game engl"))
    assert text_file.issues == []
    return [(entry.key1, entry.key2, entry.text) for entry in text_file.entries]


def test_entries_keep_keys_and_values() -> None:
    conversion = cfs.convert_text("{100}{}{Hello}\n{QuestName}{Short}{A \"difficult\" choice}\n{Path}{}{C:\\games\\n}\n{Empty}{}{}\n")

    assert conversion.text == '100 = "Hello"\nQuestName Short = "A \\"difficult\\" choice"\nPath = "C:\\\\games\\\\n"\nEmpty = ""\n'
    assert conversion.entries == 4
    assert conversion.notes == []
    assert read_back(conversion.text) == [("100", "", "Hello"), ("QuestName", "Short", 'A "difficult" choice'),
                                          ("Path", "", "C:\\games\\n"), ("Empty", "", "")]


def test_multiline_values_become_escaped_line_breaks_without_carriage_returns() -> None:
    conversion = cfs.convert_text("{Long}{}{First line\r\n  Second line\r\n}\r\n{Next}{}{x}\r\n")

    assert conversion.text == 'Long = "First line\\n  Second line\\n"\r\nNext = "x"\r\n'
    assert read_back(conversion.text) == [("Long", "", "First line\n  Second line\n"), ("Next", "", "x")]


def test_comments_blank_lines_and_stray_text() -> None:
    conversion = cfs.convert_text("# Heading\n\nPlain prose line\n  {Indented}{}{kept} trailing\n")

    assert conversion.text == '# Heading\n\n# Plain prose line\nIndented = "kept"\n'
    assert conversion.notes == ["line 3: non-entry text turned into a comment",
                                "line 4: text outside the entry braces was ignored by the old parser and is dropped"]
    assert read_back(conversion.text) == [("Indented", "", "kept")]


def test_comments_lose_a_trailing_continuation() -> None:
    conversion = cfs.convert_text("# Wrapped heading \\\n{A}{}{One}\nStray prose \\\n{B}{}{Two}\n")

    assert conversion.text == '# Wrapped heading\nA = "One"\n# Stray prose\nB = "Two"\n'
    assert conversion.notes == ["line 1: trailing continuation backslash removed from a comment",
                                "line 3: non-entry text turned into a comment",
                                "line 3: trailing continuation backslash removed from a comment"]
    assert read_back(conversion.text) == [("A", "", "One"), ("B", "", "Two")]


def test_bom_is_preserved() -> None:
    conversion = cfs.convert_text("\ufeff{A}{}{One}\n")

    assert conversion.text == '\ufeffA = "One"\n'
    assert read_back(conversion.text) == [("A", "", "One")]


def test_conversion_is_idempotent() -> None:
    # The second value spans a line starting with a brace; the converted value keeps it behind an escaped line break
    converted = cfs.convert_text("{A}{}{One}\n{B}{}{Two\n{continued}\n").text

    assert converted == 'A = "One"\nB = "Two\\n{continued"\n'
    assert read_back(converted) == [("A", "", "One"), ("B", "", "Two\n{continued")]
    assert cfs.is_converted(converted)
    assert not cfs.is_converted("# Header\n{A}{}{One}\n")
    assert not cfs.is_converted('A = "One"\n  {B}{}{Two}\n')
    assert cfs.is_converted('A = "Wrapped \\\n{continues the value}"\n')


@pytest.mark.parametrize(("text", "message"), [
    ("{Unterminated\n", "line 1: unterminated first key"),
    ("{OnlyKey}\n", "line 1: missing second key"),
    ("{Key}{Two}\n", "line 1: missing text"),
    ("{Key}{}{never closed\nmore\n", "line 1: text is not closed"),
    ("{Two words}{}{x}\n", "contains a space"),
    ("{A}{B#}{x}\n", "contains a space, tab, quote, '#' or '='"),
    ("{}{}{x}\n", "empty first key"),
])
def test_entries_the_old_parser_rejected_fail(text: str, message: str) -> None:
    with pytest.raises(cfs.ConversionError, match=message):
        cfs.convert_text(text)


def test_section_from_name_and_detection() -> None:
    assert cfs.section_from_name(Path("Texts/Game.engl.fotxt")) == "Game engl"
    assert cfs.section_from_name(Path("Game.fotxt")) is None
    assert cfs.section_from_name(Path("A.b.c.fotxt")) is None
    assert cfs.add_section('\ufeffA = "One"\r\n', "Game engl") == '\ufeff[Game engl]\r\nA = "One"\r\n'
    assert cfs.has_section('# Header\n[Game engl]\nA = "One"\n')
    assert not cfs.has_section('A = "Wrapped \\\n[continues the value]"\n')


def test_command_line_converts_checks_and_reports(tmp_path: Path, capsys: pytest.CaptureFixture[str]) -> None:
    texts = tmp_path / "Texts"
    (texts / "Nested").mkdir(parents=True)
    old = texts / "Game.engl.fotxt"
    old.write_bytes(b"{A}{}{One}\n")
    unsectioned = texts / "Nested" / "Dialogs.engl.fotxt"
    unsectioned.write_bytes(b'A = "Already converted"\n')
    current = texts / "Nested" / "Lore.fotxt"
    current.write_bytes(b'[Lore engl]\nA = "Current"\n')
    broken = tmp_path / "Broken.engl.fotxt"
    broken.write_bytes(b"{A}{}{never closed\n")
    unnamed = tmp_path / "Unnamed.fotxt"
    unnamed.write_bytes(b'A = "No pack in the name"\n')

    assert cfs.main(["--check", str(texts)]) == 1
    assert capsys.readouterr().out == f"{old}: uses the removed brace syntax\n{old}: has no section\n{unsectioned}: has no section\n"
    assert old.read_bytes() == b"{A}{}{One}\n"

    assert cfs.main([str(texts)]) == 0
    assert capsys.readouterr().out == f"{old}: converted 1 entries\n{old}: added section [Game engl]\n{unsectioned}: added section [Dialogs engl]\n"
    assert old.read_bytes() == b'[Game engl]\nA = "One"\n'
    assert unsectioned.read_bytes() == b'[Dialogs engl]\nA = "Already converted"\n'
    assert current.read_bytes() == b'[Lore engl]\nA = "Current"\n'

    assert cfs.main(["--check", str(texts)]) == 0
    assert cfs.main([str(texts)]) == 0
    assert capsys.readouterr().out == ""
    assert old.read_bytes() == b'[Game engl]\nA = "One"\n'

    assert cfs.main([str(broken), str(unnamed), str(tmp_path / "Missing.engl.fotxt")]) == 1
    errors = capsys.readouterr().err.splitlines()
    assert errors[0] == f"{broken}: line 1: text is not closed"
    assert errors[1] == f"{unnamed}: has no section and its name is not <Pack>.<Language>.fotxt"
    assert errors[2].startswith(f"{tmp_path / 'Missing.engl.fotxt'}: ")
    assert broken.read_bytes() == b"{A}{}{never closed\n"
