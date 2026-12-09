---
title: Generated Text And Localization Reference
document_id: generated-text-format-index
locale: en
generated: true
---

# Generated Text And Localization Reference

> Generated reference. Do not edit directly. Update `BuildTools/TextFormatInterface.json`, then run `python BuildTools/docs_text_format.py --write`.

[Index](index.md) | [Syntax](syntax.md) | [Languages](languages.md) | [Prototype text](proto-text.md) | [Runtime](runtime.md) | [Validation](validation.md) | [Canonical JSON](../../../generated/text-format.json) | [Guide](../../how-to/content/text-and-localization.md)

This reference describes the reusable Engine-owned text-pack, language, prototype-text, runtime lookup, and inline color contract. Concrete game pack catalogs and formatting lexems remain project-owned.

## Contract status

| Field | Value |
| --- | --- |
| Stability | <code>experimental</code> |
| Support policy | The contract is generated for a pinned Engine revision. Projects own language policy, pack catalogs, translation workflow, semantic key conventions, and any game-specific lexem or argument formatter. |
| Source manifest | [BuildTools/TextFormatInterface.json](https://github.com/cvet/fonline/blob/master/BuildTools/TextFormatInterface.json) |
| Contract digest | <code>b60e29040925cb40734db70a6e5b336b9ded7135f702521b7312ca2381c99830</code> |
| Source filename | <code>&lt;TextPack&gt;.&lt;Language&gt;.fotxt</code> |
| Baked filename | <code>&lt;ResourcePack&gt;.&lt;TextPack&gt;.&lt;Language&gt;.fotxt-bin</code> |
| Raw entry | <code>Key1 [Key2 [Key3]] = "Text"</code> |
| Typed prototype entry | <code>Type Proto [Key2 [Key3]] = "Text"</code> |
| Prototype text packs | <code>Baking.ProtoTextPacks</code> |

| Reference | Entries | Purpose |
| --- | --- | --- |
| [Syntax](syntax.md) | 10 | Raw entries, key identity, quoted values, line continuation, escapes, comments, and variants. |
| [Languages](languages.md) | 11 | Filename selection, defaults, rebakes, and normalization. |
| [Prototype text](proto-text.md) | 13 | $Text grammar, typed raw entries, inheritance, pack routing, and decoding. |
| [Runtime](runtime.md) | 9 methods / 2 rendering rules | Script lookup, language switching, server boundary, and color tags. |

## Boundary

Included:

- .fotxt file naming, the section-less ConfigFile grammar of Key1 [Key2 [Key3]] = "Text" entries, ' \' line continuation, escaped \n line breaks, comments, structured keys, and duplicate variants
- BakeLanguages ordering, incremental rebakes, bake-time language normalization, and binary output names
- $Text prototype fields, typed raw prototype entries Type Proto [Key2 [Key3]] in any raw file, Baking.ProtoTextPacks pack routing, inheritance, escape decoding, and validation
- client and server script lookup surfaces, language switching, and inline renderer color tags
- the excluded content of the bake, the texts of its prototypes left out of every pack, and Baking.OwnerKeyedTextPacks packs that leave out the entries of excluded owners
- text collections outside Baking.ClientTextCollections baked for the server alone and their per-connection delivery to clients

Excluded:

- project language priorities, translation ownership, terminology, and release-readiness policy
- project-specific lexems, argument substitution, random-choice syntax, dialog formatting, and chat wrappers
- concrete pack names beyond the Engine defaults of Baking.ProtoTextPacks
- font selection, layout, shaping, and general GUI authoring
