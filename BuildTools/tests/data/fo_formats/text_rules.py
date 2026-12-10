"""Text rules of the golden project: `Type Proto [Key2 [Key3]]` with a type of the Engine default
`Baking.ProtoTextPacks` is an own text of that prototype. The convention belongs to the project, not to the Engine."""

from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))

import fo_formats as ff  # noqa: E402


def bind_typed_proto_text(entry: ff.TextEntry, pack: ff.TextPack) -> ff.RawTextBinding:
    del pack
    if entry.key1 not in ff.DEFAULT_PROTO_TEXT_PACKS:
        return ff.PACK_TEXT
    return ff.RawTextBinding('proto', entry.key1, entry.key2, entry.key3, entry.key4)


def register_text_rules(rules: ff.TextBakingRules) -> None:
    rules.set_raw_text_binder(bind_typed_proto_text)
