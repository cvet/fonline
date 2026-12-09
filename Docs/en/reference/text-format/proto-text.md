---
title: Prototype Text
document_id: generated-text-format-proto-text
locale: en
generated: true
---

# Prototype Text

> Generated reference. Do not edit directly. Update `BuildTools/TextFormatInterface.json`, then run `python BuildTools/docs_text_format.py --write`.

[Index](index.md) | [Syntax](syntax.md) | [Languages](languages.md) | [Prototype text](proto-text.md) | [Runtime](runtime.md) | [Validation](validation.md) | [Canonical JSON](../../../generated/text-format.json) | [Guide](../../how-to/content/text-and-localization.md)

Prototype-localized text is authored inside any valid prototype section:

```ini
[ProtoItem]
$Name = LaserRifle
$Text engl Name = Laser rifle
$Text engl Desc Short = Compact description
$Text russ Name = Localized name
```

The complete key is the type's text pack, prototype id, optional Key2, and optional Key3. Omitting the language selects the first configured BakeLanguages entry.

The same texts may live in any raw text file of that language as typed entries, the type and the prototype id before Key2 and Key3:

```text
# Game.engl.fotxt
Item LaserRifle Name = "Laser rifle"
Item LaserRifle Desc Short = "Compact description"
```

A typed entry naming a prototype that `Baking.ExcludeContent` leaves out of the bake is left out of every pack and is no error, so the text of excluded content leaves the bake with it; an entry naming any other unknown prototype fails the bake.

## Prototype text packs

`Baking.ProtoTextPacks` maps each prototype type to its text pack as `Type:Pack`; several types may share a pack. Engine defaults:

| Type | Text pack |
| --- | --- |
| <code>Item</code> | <code>Items</code> |
| <code>Critter</code> | <code>Critters</code> |
| <code>Map</code> | <code>Maps</code> |
| <code>Location</code> | <code>Locations</code> |

| Stable ID | Rule | Requirement | Why | Source |
| --- | --- | --- | --- | --- |
| <a id="entry-text-format-proto-syntax-712e1b0662"></a><code>text-format.proto.syntax</code> | Prototype text key | Prototype text uses $Text [Language] [Key2] [Key3] = Value and accepts at most four key tokens including $Text. | The prototype id becomes Key1 and the optional trailing tokens become Key2 and Key3. | [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp) |
| <a id="entry-text-format-proto-default-language-38c15ef84b"></a><code>text-format.proto.default-language</code> | Omitted language | When the language token is omitted, a $Text field belongs to the first Baking.BakeLanguages entry. | The same ordered base-language contract is shared with raw text packs. | [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp) |
| <a id="entry-text-format-proto-escape-decoding-c7c388d194"></a><code>text-format.proto.escape-decoding</code> | Escaped value decoding | Prototype $Text values pass through StringEscaping::DecodeString before entering the text pack. | Sequences such as \n become actual newline characters in the baked value. | [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp), [Source/Tests/Test_ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tests/Test_ProtoTextBaker.cpp) |
| <a id="entry-text-format-proto-inheritance-bf3c06135b"></a><code>text-format.proto.inheritance</code> | Inherited text | Own texts of the parents, from $Text fields and typed raw entries alike, apply recursively before the child's own texts; an own text replaces every inherited variant of the same language, Key2, and Key3. | A child inherits missing exact text keys while its own exact key replaces the inherited value, whichever source declares either of them. | [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp), [Source/Tests/Test_ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tests/Test_ProtoTextBaker.cpp) |
| <a id="entry-text-format-proto-typed-entry-b8627db65e"></a><code>text-format.proto.typed-entry</code> | Typed prototype entries | ProtoTextBaker reads every &lt;Pack&gt;.&lt;Language&gt;.fotxt of its resource pack. An entry Type Proto [Key2 [Key3]] whose first key part is a Baking.ProtoTextPacks type is the own text of the migration-resolved prototype Proto of that type in the file's language, wherever the file is: Key2 and Key3 become the $Text sub keys, a repeated key adds a variant, and the baked key stays &#123;Pack&#125;&#123;Proto&#125;&#123;Key2&#125;&#123;Key3&#125;. | Prototype text can live in translator-friendly text files instead of prototype sections, while keeping the runtime key, inheritance, and output of $Text; the type prefix makes the binding independent of the file name. | [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp), [Source/Tests/Test_ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tests/Test_ProtoTextBaker.cpp) |
| <a id="entry-text-format-proto-excluded-content-8be83d30e3"></a><code>text-format.proto.excluded-content</code> | Excluded prototype texts | Before baking, MasterBaker collects the files Baking.ExcludeContent leaves out of every resource pack, by file stem, and the prototypes their Baking.ProtoFileExtensions files declare, by type (a [Proto&lt;Type&gt;] section, otherwise the section name) and name ($Name, otherwise the file stem), into one ExcludedContent shared by every baker. A typed prototype entry naming a prototype of that collection is left out of every pack and is no error, whether or not the resource pack requests ProtoText. The newest excluded file write time takes part in the text output checks of TextBaker and ProtoTextBaker. | A text may name content of another resource pack, so the decision needs what the whole bake leaves out; a text of a prototype the profile leaves out must leave with it, and changing the excluded set must rebake the texts it shapes. | [Source/Tools/Baker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/Baker.cpp), [Source/Tools/ExcludedContent.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ExcludedContent.cpp), [Source/Tools/BakingContext.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/BakingContext.cpp), [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp), [Source/Tools/TextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/TextBaker.cpp), [Source/Tests/Test_TextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tests/Test_TextBaker.cpp), [Source/Tests/Test_ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tests/Test_ProtoTextBaker.cpp) |
| <a id="entry-text-format-proto-raw-unbound-2c7aabe023"></a><code>text-format.proto.raw-unbound</code> | Untyped raw entries | An untyped entry of a raw file whose pack is one of the Baking.ProtoTextPacks packs enters that pack unchanged, in the file's language; ProtoTextBaker ignores the untyped entries of other files. | Prototype text packs may also carry auxiliary keys, while every other pack stays with TextBaker. | [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp), [Source/Tests/Test_ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tests/Test_ProtoTextBaker.cpp) |
| <a id="entry-text-format-proto-text-baker-delegation-ebdf6df21e"></a><code>text-format.proto.text-baker-delegation</code> | TextBaker delegation | When one resource pack requests both Text and ProtoText, TextBaker skips the raw files of the Baking.ProtoTextPacks packs, which ProtoTextBaker owns, and drops the typed prototype entries of every other file; without ProtoText, TextBaker bakes those packs as ordinary raw packs and a typed prototype entry fails the bake unless it names an excluded prototype. | Each binary pack has exactly one writer, and the merge with prototype texts happens only where prototypes are baked. | [Source/Tools/TextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/TextBaker.cpp), [Source/Tests/Test_TextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tests/Test_TextBaker.cpp) |
| <a id="entry-text-format-proto-raw-incremental-85c64a35f4"></a><code>text-format.proto.raw-incremental</code> | Raw prototype-pack rebakes | The write time of every raw &lt;Pack&gt;.&lt;Language&gt;.fotxt file of the resource pack takes part in the ProtoText output check, together with the newest excluded file write time, and an unsupported raw-file language is warned and skipped. | Editing only a raw text file must rebake the prototype text packs, as editing a prototype does. | [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp), [Source/Tests/Test_ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tests/Test_ProtoTextBaker.cpp) |
| <a id="entry-text-format-proto-pack-routing-e03d4dcd20"></a><code>text-format.proto.pack-routing</code> | Prototype text pack routing | Baking.ProtoTextPacks maps each prototype type to its text pack as Type:Pack, by default Item:Items, Critter:Critters, Map:Maps, and Location:Locations; several types may share a pack, and fixed types contribute no prototype text. | Projects choose the pack of every prototype type, including their own types, without an implicit fallback pack. | [Source/Common/Settings.inc](https://github.com/cvet/fonline/blob/master/Source/Common/Settings.inc), [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp), [Source/Tests/Test_ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tests/Test_ProtoTextBaker.cpp) |
| <a id="entry-text-format-proto-complete-output-set-fafcdb598b"></a><code>text-format.proto.complete-output-set</code> | Complete output set | ProtoTextBaker creates every pack named by Baking.ProtoTextPacks for every configured language, including empty packs. | The binary output shape is deterministic across projects and language sets. | [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp) |
| <a id="entry-text-format-proto-intersections-9cf6753839"></a><code>text-format.proto.intersections</code> | Cross-type intersections | Two prototype sources may not emit the same complete key into one generated pack and language. | Intersections are counted as errors and abort prototype text baking. | [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp) |
| <a id="entry-text-format-proto-unsupported-language-b3301197c5"></a><code>text-format.proto.unsupported-language</code> | Unsupported prototype language | A $Text language absent from Baking.BakeLanguages is warned and omitted. | Prototype-localized text follows the configured output-language set. | [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp) |
