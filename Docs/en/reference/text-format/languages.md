---
title: Languages And Normalization
document_id: generated-text-format-languages
locale: en
generated: true
---

# Languages And Normalization

> Generated reference. Do not edit directly. Update `BuildTools/TextFormatInterface.json`, then run `python BuildTools/docs_text_format.py --write`.

[Index](index.md) | [Syntax](syntax.md) | [Languages](languages.md) | [Prototype text](proto-text.md) | [Runtime](runtime.md) | [Validation](validation.md) | [Canonical JSON](../../../generated/text-format.json) | [Guide](../../how-to/content/text-and-localization.md)

Language fallback is materialized by the bakers. Runtime lookup reads the selected binary language pack and does not consult the base pack.

## Engine defaults

| Setting | Source default | Meaning |
| --- | --- | --- |
| `Baking.BakeLanguages` | <code>engl</code> | Ordered output languages; the first is the normalization base. |
| `Client.Language` | <code>engl</code> | Initial current-language pack loaded by the client. |

| Stable ID | Rule | Requirement | Why | Source |
| --- | --- | --- | --- | --- |
| <a id="entry-text-format-language-filename-978417b676"></a><code>text-format.language.filename</code> | Source filename | A .fotxt basename contains exactly two dot-separated segments: text-pack name and language identifier. | TextBaker rejects every other basename shape. | [Source/Tools/TextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/TextBaker.cpp) |
| <a id="entry-text-format-language-identifier-ce551dd6b3"></a><code>text-format.language.identifier</code> | Language identifier | The Engine treats the filename suffix as an opaque configured string and imposes no fixed character count. | Acceptance is equality against the language names parsed from Baking.BakeLanguages; no length or locale-shape validator exists. | [Source/Tools/TextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/TextBaker.cpp) |
| <a id="entry-text-format-language-base-c0360baaa0"></a><code>text-format.language.base</code> | Base language | Baking.BakeLanguages must be non-empty and its first bare language is the default normalization base. | TextPack::ParseBakeLanguages validates the ordered declarations before either text baker consumes them. | [Source/Tools/TextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/TextBaker.cpp), [Source/Common/TextPack.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/TextPack.cpp) |
| <a id="entry-text-format-language-fallback-declaration-48971fa338"></a><code>text-format.language.fallback-declaration</code> | Fallback declaration | Each BakeLanguages entry is language or child:parent; names are unique and a parent must appear before its child. | An explicit parent forms an ordered bake-time fallback chain, while a bare non-first language falls back to the first language. | [Source/Common/TextPack.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/TextPack.cpp), [Source/Tests/Test_TextPack.cpp](https://github.com/cvet/fonline/blob/master/Source/Tests/Test_TextPack.cpp) |
| <a id="entry-text-format-language-default-source-required-002dd0909e"></a><code>text-format.language.default-source-required</code> | Base source required | For every changed raw text pack, the selected file set must contain the base-language source. | TextBaker cannot normalize a changed pack without the base language and throws before parsing output. | [Source/Tools/TextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/TextBaker.cpp) |
| <a id="entry-text-format-language-incremental-pack-set-df1a474be2"></a><code>text-format.language.incremental-pack-set</code> | Incremental pack completion | When one language file of a text pack changes, TextBaker includes every configured language file for that same pack in the rebake. | A partial language update must still pass complete-pack normalization. | [Source/Tools/TextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/TextBaker.cpp), [Source/Tests/Test_TextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tests/Test_TextBaker.cpp) |
| <a id="entry-text-format-language-unsupported-237d34519f"></a><code>text-format.language.unsupported</code> | Unsupported language | A raw text file whose suffix is absent from Baking.BakeLanguages is warned and skipped. | Unsupported raw languages do not create binary packs. | [Source/Tools/TextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/TextBaker.cpp) |
| <a id="entry-text-format-language-bake-time-fallback-7fa08c4b83"></a><code>text-format.language.bake-time-fallback</code> | Bake-time fallback | Missing packs and keys are copied from each language's configured fallback during baking; packs and keys absent from that fallback are removed. | Runtime lookup loads already-normalized binary packs and does not perform fallback. | [Source/Common/TextPack.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/TextPack.cpp) |
| <a id="entry-text-format-language-variant-cardinality-5ec37b5527"></a><code>text-format.language.variant-cardinality</code> | Variant cardinality | Normalization aligns key presence, not the number or ordering of duplicate variants under an existing key. | FixStr tests only whether a key count is zero and preserves all existing variants when the key exists. | [Source/Common/TextPack.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/TextPack.cpp) |
| <a id="entry-text-format-language-binary-name-b4b2342893"></a><code>text-format.language.binary-name</code> | Baked filename | Raw and prototype text bakers name every output through BakingContext::GetTextOutputName: &lt;ResourcePack&gt;.&lt;TextPack&gt;.&lt;Language&gt;.fotxt-bin, or the fotxt-bin-server extension for a pack listed in Baking.ServerTextCollections. | TextPack::LoadFromResources later requires exactly those three basename segments and loads one extension; the -server suffix keeps server text collections out of client and mapper packages. | [Source/Tools/BakingContext.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/BakingContext.cpp), [Source/Tools/TextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/TextBaker.cpp), [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp), [Source/Common/ResourceDefaults.h](https://github.com/cvet/fonline/blob/master/Source/Common/ResourceDefaults.h), [Source/Common/TextPack.cpp](https://github.com/cvet/fonline/blob/master/Source/Common/TextPack.cpp) |
