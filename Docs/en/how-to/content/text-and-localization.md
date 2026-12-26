---
layout: default
title: Text and Localization
locale: en
document_id: text-and-localization-guide
permalink: /Docs/en/how-to/content/text-and-localization.html
---

# Text And Localization

Engine owns raw `.fotxt`, prototype `$Text`, the text baking rules through which a
project binds raw entries to prototypes and filters packs, baking, lookup and inline
color tags.
Exact rules: [text-format reference](../../reference/text-format/index.md) and
[JSON](../../../generated/text-format.json). [Font Formats And Text Layout](font-format.md)
owns bitmap descriptors, slots, glyphs, measurement, wrapping and render flags.
Projects own languages, catalogs, keys, translations and formatters; this contract
does not depend on a project's packs or lexems.

## Text pack model

Every text value is stored under a `TextPackKey`:

```text
Collection + Key1 + Key2 + Key3
```

`Collection` is a `TextPackName`; the remaining fields are `hstring` values.
Language is deliberately not part of the key. The same key may therefore exist
in each baked language pack.

A complete-key-sorted vector stores adjacent variants. Successful loads, merges
and fallback repair restore order; reads verify it and binary-search without repairing shared
state. `Game.GetTextCount(key)` counts variants; `Game.GetText(key, index)` indexes from zero.

Native `TextPack::LoadFromBinaryData` takes `const_span<uint8_t>` by value. It reads
the buffer during the call and stores owned strings; it does not retain the view.
Vectors, arrays and slices of larger buffers can supply the encoded bytes.

### Decide how the client gets a line

| First use | Delivery choice |
| --- | --- |
| The client constructs the key, displays it before connecting, or Mapper needs it | Put the collection in `Baking.ClientTextCollections`. Everyone with that package can read the entire collection. |
| A server action reveals a line to one player | Keep the collection outside that list. Send a typed `TextPackKey` in a remote call or a synced property visible to the intended recipient. See [server text collections](#server-text-collections). |

The Engine default is an empty list. A client lookup only reads texts already available to it. It sends no request for a missing key.

Trace `TutorialSupply` through [Minimal Multiplayer](../../../../Examples/MinimalMultiplayer/README.md) to diagnose an empty label.

1. In [StarterContent.fopro](../../../../Examples/MinimalMultiplayer/Content/StarterContent.fopro), `$Text engl` supplies the English name. The default `Item:Items` mapping gives the key collection `Items`, with `TutorialSupply` in `Key1` and two empty parts.
2. In [generate_config.py](../../../../Examples/MinimalMultiplayer/generate_config.py), the `Texts` resource pack runs `ProtoText` over `Content` and `Maps`. `Baking.ClientTextCollections = Items` produces `Texts.Items.engl.fotxt-bin` for the English client. `Texts` is the resource pack name. Putting it in the collection list would leave `Items` on the server.
3. In [Tutorial.fos](../../../../Examples/MinimalMultiplayer/Scripts/Tutorial.fos), `WorldReady` receives just an `hstring` and constructs the key locally. A server-only copy of `Items` would not accompany that argument.
4. Check the [client marker](../../tutorials/first-content.md) against the selected language. A passed server content test proves the item exists. An empty `GetText` result can mean a missing key **or** an authored empty value. Use `IsTextPresent` on the same side and check `GetLanguage()` before changing the text.

## Raw `.fotxt` files

Name every source:

```text
<TextPack>.<Language>.fotxt
```

Require exactly two basename segments. Language is opaque, with no four-character
restriction; additional naming conventions are project-owned.

### Raw `.fotxt` syntax

A `.fotxt` file is an ordinary config file without sections: `ParseFotxt` in
`Source/Common/TextPack.cpp` reads it with the Engine `ConfigFile`, the same parser
as `.fomain` and prototype files, and keeps every entry in file order. Each entry
is one logical line that assigns a value to one to three key parts:

```text
Key1 [Key2 [Key3]] = "Text"
```

For example:

```text
# Greetings shown on the first visit
Welcome = "Welcome to the wasteland."
QuestName Short = "A difficult choice"   # trailing comment
LaserRifle Desc Short = "Compact rifle"
LongMessage = "First line\nSecond line"
WrappedMessage = "A long text may be wrapped \
    over several source lines."
Hint = Press \"Use\" to open the door
```

The Engine reads no key convention of its own: an entry belongs to the pack its file
names unless the project's raw text binder binds it to a prototype or drops it, and
only such a bound entry may use a fourth key part; see
[Prototype texts in raw files](#prototype-texts-in-raw-files).

The filename supplies `Collection`; an entry supplies `Key1`, the optional `Key2`
and `Key3`, and the value. The rules:

- **Keys.** Everything before the first `=` is the key. Its parts are separated by
  spaces; extra spaces around them are ignored. `Key1` is required, at most three
  parts are allowed (four for an entry the binder binds to a prototype), unused parts stay empty, and
  a part must not contain `"` or a tab. A `#` cannot be part of a key because it starts a comment.
- **Quoted values.** A value that starts with `"` ends at the first unescaped `"`,
  which must be the last character of the line once a comment is removed. It keeps
  its leading and trailing spaces and any `#`. A quoted value never spans a physical
  line break: write a line break inside a text as `\n`.
- **Unquoted values.** Any other value runs to the first unescaped `#` and is
  trimmed. Quotes are optional, but only a quoted value can keep `#` or edge spaces;
  write quotes when in doubt. An empty value (`Key =` or `Key = ""`) is valid.
- **Line wrapping.** A physical line that ends with a backslash preceded by a space
  or tab continues on the next line, inside quotes as well as outside. The text
  before the backslash and the next line are both trimmed and joined with exactly
  one space, so `"wrapped \` + `over"` reads as `"wrapped over"`. Errors report the
  first physical line of the entry. The continuation applies to every line, a
  comment line included: a comment ending with ` \` also swallows the next line.
- **Escapes.** Values decode with `StringEscaping::DecodeString`, exactly like
  prototype `$Text` values: `\n` is a newline, `\"` a quote, `\\` a backslash,
  `\r` is dropped, and any other `\x` is kept as the two characters `\x`.
- **Comments.** Blank lines and lines whose first non-blank character is `#` are
  skipped. An unescaped `#` outside double quotes starts a comment anywhere else
  too, so a comment may follow an entry; inside a quoted value `#` is ordinary text.
- **Variants.** A repeated complete key adds a variant in file order; it does not
  replace the earlier value as a repeated key does in other config files.
- **No sections, no appends.** A `[Section]` header and a `Key += Value` line are
  errors: a text file is one flat list of entries, and a text is written whole in
  one entry.
- **Encoding.** Files are UTF-8. A leading byte-order mark is skipped and a carriage
  return that ends a physical line is dropped, so CRLF files read like LF files.

Errors fail the bake with `TextPackException` naming the file and the 1-based line
of the entry (a section error names the section instead); the file contributes no
entries:

| Input | Diagnostic |
|---|---|
| A `[Section]` header | `Text file declares a section, text files have no sections` |
| A line starting with `{` | `Text entry uses the removed brace syntax, write it as 'Key1 Key2 Key3 = "Text"'` |
| A line without a key and `=`, nothing before `=`, or a `[` header without `]` or a name | `Text entry is not a 'Key1 Key2 Key3 = "Text"' line` |
| `Key += Value` | `Text entry appends with '+=', write the whole text in one entry` |
| Five or more key parts | `Text entry key has more than four parts` |
| Four key parts in an entry that stays in its pack | `Text entry key has more than three parts` |
| `"` or a tab inside a key part | `Text entry key part contains a quote or tab` |
| A quoted value without its closing quote on its line, such as a literal line break inside quotes | `Quoted text value is not closed, a line break inside a text is written as \n` |
| Text after the closing quote that is not a `#` comment | `Unexpected characters after the closing quote of a text value` |
| An unquoted value ending with an odd number of backslashes | `Unquoted text value ends with an unfinished escape sequence` |

A section header fails the file before any other entry is checked; otherwise the
first failing entry in file order is reported.

### Variants

Duplicate complete keys remain separate variants in file order:

```text
Ambient Dust = "The wind scrapes across the road."
Ambient Dust = "A sheet of dust hides the horizon."
```

`Game.GetText(key)` selects a uniformly random variant; explicit-language lookup
does so too. Use `Game.GetText(key, index)` for stable zero-based selection; query
`Game.GetTextCount(key)` before choosing a project-owned index.

Do not assume that every language has the same number or ordering of variants.
Language normalization aligns key presence, not duplicate cardinality.

### Migrating from the brace syntax

The previous `{Key1}{Key2}{Text}` syntax is removed: a line that starts with `{`
fails the bake instead of being read with another meaning. Convert old files with
the Engine helper, which rewrites each entry as a single-line `Key1 Key2 = "Text"`,
escapes `\` and `"`, writes every line break of a multiline value as `\n` (dropping
carriage returns inside it), keeps blank and `#` lines, and leaves already converted
files untouched:

```powershell
python Engine\BuildTools\convert_fotxt_syntax.py --check Texts
python Engine\BuildTools\convert_fotxt_syntax.py Texts
```

`--check` lists files that still use the brace syntax and exits with 1. Lines the old
parser skipped (text without `{`) become `#` comments, and text outside the braces of
an entry, which the old parser ignored, is dropped; both are reported per line. Text
that a brace value could never contain (a key with spaces, an unclosed field) stops
the conversion of that file with an error. Values were not escape-decoded before,
so a literal `\n` in an old value becomes `\\n` and still bakes as backslash and
`n`. Kept comment lines are copied verbatim, except that a trailing continuation
backslash is removed and reported: such a comment would now swallow the next entry. See the
[changelog migration record](../../reference/changelog.md) for the complete procedure.

The converter, its tests and the dedicated brace-syntax diagnostic of the reader are temporary
compatibility `FO_TEMPORARY_COMPAT(FotxtBraceSyntax, "2027-03-31")` and are removed after that date
under the [temporary-compatibility removal gate](../../reference/native/essentials.md#temporary-compatibility).

## Language normalization

`Baking.BakeLanguages` is ordered and must not be empty. Each entry is either a
bare `language` or `child:parent`. The first entry is the default base language;
an explicit parent must appear earlier, and language names must be unique. A
bare later language falls back to the first language. For example,
`russ engl ru18:russ en18:engl` creates two adult-overlay fallback chains. The
Engine default is `engl`; embedding projects normally override it in their
`.fomain`.

Each raw collection handled by `TextBaker` needs its own base-language file.
For example, with `russ engl ru18:russ en18:engl`, both `Game` and `Notes`
need a `.russ.fotxt` source. The baker warns and skips files with unsupported
language suffixes.

On every run, `TextBaker` registers one output per configured language for
each collection. Even without `Game.en18.fotxt`, the `en18` pack remains in
the resource usage manifest. Its freshness check uses the latest write time
of `Game.engl.fotxt` (if present), `Game.russ.fotxt` and excluded content.
An authored `Game.en18.fotxt` also contributes its own write time. If any
output is missing or stale, the baker reads all configured sources of that
collection and rebuilds all its languages. Other collections stay current
unless their own checks require a rebake.

`TextPack::FixPacks` then normalizes every non-base language against its explicit
parent, or against the first language when no parent is declared:

1. remove languages not listed in `Baking.BakeLanguages`;
2. add missing configured languages;
3. remove packs that do not exist in the selected fallback language;
4. copy packs missing from the child language;
5. add keys missing from a child pack using fallback-language values;
6. remove keys that are absent from the fallback pack.

This fallback is completed during baking. Runtime lookup does not consult the
base language after a binary pack is loaded.

For collections listed in `Baking.ClientTextCollections` the binary has this name. Other collections use the [server suffix](#server-text-collections).

```text
<ResourcePack>.<TextPack>.<Language>.fotxt-bin
```

`TextPack::LoadFromResources` requires those three basename segments. It appends
all language-matching files before one stable sort; duplicates retain existing,
file and entry order. Empty language selects every language without fallback.
Storage grows geometrically. Counts/key/value lengths are bounded before
allocation. Decode errors raise `DataReadingException`. An explicit final
`EnsureSorted()` sorts only completed loads; failures neither sort nor roll back. Dirty reads reject;
a successful retry sorts retained entries. Sort errors propagate normally.
Empty packs and unused trailing bytes remain accepted.

## Prototype `$Text` fields

Prototype sections can author localized values without separate raw text files:

```ini
[ProtoItem]
$Name = LaserRifle
$Text engl Name = Laser rifle
$Text engl Desc Short = Compact description
$Text russ Name = Localized name
```

The grammar is:

```text
$Text [Language] [Key2] [Key3] = Value
```

There may be at most four key tokens including `$Text`. The prototype id
becomes `Key1`. When `Language` is omitted, the field uses the first
`Baking.BakeLanguages` entry. Values pass through
`StringEscaping::DecodeString`, so sequences such as `\n` become actual
newlines.

Parent texts are collected recursively before child texts. A child inherits
missing exact keys and replaces an inherited value when it defines the same
`Language Key2 Key3` key, whether a `$Text` field or a bound raw entry supplies
either of them. A key the child defines in one language also hides the value of
that `Key2 Key3` inherited in every language whose fallback chain passes through
it, so normalization fills those languages from the child's own text. The
nearest prototype that defines the key in a language or anywhere along its
fallback chain therefore supplies the value; within one prototype the language
itself wins over its fallbacks. With `russ engl ru18:russ en18:engl`, a child
that overrides `russ Desc` and `engl Desc` but no adult key gets its own
descriptions in `ru18` and `en18` instead of the parent's adult wording. A child
without `Desc` keys still inherits all four parent values. Because a bare later
language falls back to the first one, a child that defines only the base
language also shows that text in every other language until it gains its own
translation.

### Prototype text packs

`Baking.ProtoTextPacks` names the text pack of every prototype type as `Type:Pack`
entries. `ProtoTextBaker` bakes a prototype's texts into the pack of its type and
emits every named pack for every configured language, empty packs included. The
Engine default is:

```ini
Baking.ProtoTextPacks = Item:Items Critter:Critters Map:Maps Location:Locations
```

| Prototype type | Text pack by default |
|---|---|
| Item | `Items` |
| Critter | `Critters` |
| Map | `Maps` |
| Location | `Locations` |

A project adds its own prototype types, or routes several types to one pack, in its
config: `Baking.ProtoTextPacks = Item:Items Critter:Critters Map:Maps Location:Locations Gizmo:Protos`.
There is no implicit fallback pack. Each entry is split at its first `:` and both
sides are trimmed; an entry that is not `Type:Pack`, a type named twice, or a type
that is not an entity type with prototypes fails the bake. An entity prototype
whose type has no pack fails the bake once it has any own or inherited text
(`Prototype <Type> <Name> has texts but Baking.ProtoTextPacks names no text pack for its type`);
prototypes of an unmapped type without texts are accepted.

Fixed types (`[TypeName]` sections without the `Proto` prefix) contribute no
prototype text. Unsupported `$Text` languages are warned and omitted. If prototypes
of several types that share a pack generate the same complete key in one language,
baking fails instead of depending on iteration order.

### Prototype texts in raw files

The Engine has no convention for prototype texts in raw `<Pack>.<Language>.fotxt`
files. A project that keeps them there registers a raw text binder in
`TextBakingRules` (`Source/Tools/TextBakingRules.h`). Every baker of a resource pack
shares these rules through `BakingContext::GetTextRules()`. The usual place to
register them is the project's `SetupBakersHook`, which receives each resource
pack's context:

```cpp
void SetupBakersHook(const_span<string> request_bakers, vector<unique_ptr<BaseBaker>>& bakers, shared_ptr<BakingContext> ctx)
{
    ctx->GetTextRules().SetRawTextBinder([](const FotxtEntry& entry, const RawTextSource& source) {
        ignore_unused(source);

        if (entry.Key1 != "Item" && entry.Key1 != "Location") {
            return RawTextBinding {.Kind = RawTextKind::PackText};
        }

        return RawTextBinding {.Kind = RawTextKind::ProtoText, .ProtoType = entry.Key1, .ProtoName = entry.Key2, .Key2 = entry.Key3, .Key3 = entry.Key4};
    });
}
```

The binder receives each parsed entry with its `RawTextSource` (`Pack`, `Language`,
`Path`, and `Context`, the context of the baker reading the file) and answers with a
`RawTextBinding`:

- `RawTextKind::PackText`: the entry belongs to the pack its file names, under its
  own key.
- `RawTextKind::ProtoText`: the entry is an own text of the prototype `ProtoType` /
  `ProtoName`, and `Key2` and `Key3` are the `$Text` sub keys. A binding without a
  type or a name throws `TextBakingRulesException`.
- `RawTextKind::Dropped`: the entry enters no pack.

Without a binder every raw entry is a pack entry. A second binder throws
`TextBakingRulesException` (`Raw text binder is already set`).

A binder that finds a content error in an entry reports it at the entry with
`source.Context->ReportDiagnostic(source.Path, entry.Line, severity, code, text)` before
it throws. The log line, the agent `diagnostic` event and the bake report counters then
name the file, the line and the code of the finding.

The binder may decide by `RawTextSource.Pack` instead of the first key part. When
`Baking.ProtoTextPacks` gives a pack to exactly one type, a binder can bind every entry
of that pack's files to the type with `ProtoName = entry.Key1`, `Key2 = entry.Key2` and
`Key3 = entry.Key3`; the key written in the file is then the key baked into the pack.
Such a binder must refuse a pack that two types share, because the file would no longer
name the type.

With the binder above, a project writes:

```text
# Game.engl.fotxt
Item LaserRifle Name = "Laser rifle"
Item LaserRifle Desc Short = "Compact description"
Item Knife Desc = "A plain knife."
Location Camp Entrance Name = "Camp gate"
```

`Item LaserRifle Name` is the same text as `$Text engl Name = Laser rifle` on
`[ProtoItem] LaserRifle`, and the four-part `Location Camp Entrance Name` is
`$Text engl Entrance Name` of `[ProtoLocation] Camp`. A bound entry is the only
entry that may have four key parts. The runtime key does not change: both bake to
`{Items}{LaserRifle}{Name}` and `{Locations}{Camp}{Entrance}{Name}`. The pack is
the one `Baking.ProtoTextPacks` names for the type, whichever file holds the entry.
The merge contract:

- **Bound entries.** An entry bound to a prototype belongs to the prototype of
  `ProtoType` named `ProtoName`, after proto `MigrationRule` renames, wherever the
  file is and whatever its pack. The file's language replaces the `$Text` language
  token, `Key2` and `Key3` are the `$Text` sub keys, and a repeated key adds a variant
  in file order. A binding to a type that `Baking.ProtoTextPacks` maps to no pack fails
  the bake with
  `Text file <file> line <n> binds to prototype type <Type> that Baking.ProtoTextPacks maps to no text pack`.
  A binding naming no loaded prototype of the type fails the bake with
  `Text file <file> line <n> binds to unknown prototype <Type> <Name>`. A binding to a
  prototype that `Baking.ExcludeContent` leaves out is no error and enters no pack
  (see [Excluded content and text filters](#excluded-content-and-text-filters)).
- **Inheritance.** Bound entries inherit along `$Parent` exactly like `$Text`: a
  child without its own value for a language and key receives the parent's value
  (all its variants), whichever source declared it, and the child's own text from
  either source replaces it.
- **Collision.** The same prototype declaring the same language, `Key2` and `Key3`
  both in `$Text` and in a bound entry fails the bake with
  `Text file <file> line <n> repeats text <language> <Key2> <Key3> already declared by prototype <name> as $Text`.
  Overriding an inherited parent value is not a collision.
- **Pack entries.** A pack entry in a file whose pack is one of the
  `Baking.ProtoTextPacks` packs (`Items.engl.fotxt` by default) is added to that pack
  unchanged in the file's language. It must not repeat a complete key that a
  prototype text already has in that pack and language:
  `Raw text entries of pack <Pack> language <language> repeat prototype text keys`.
  Pack entries of other files belong to `TextBaker`.
- **Languages and rebakes.** A raw file of a language outside
  `Baking.BakeLanguages` is warned and skipped. The write time of every raw file
  of the resource pack takes part in the incremental output check. Editing only a
  raw file therefore rebakes the prototype text packs, and so does a change of an
  excluded file. A change of the binder's code alone does not: force the bake
  (`Baking.ForceBaking`) after changing the rules.
- **Ownership.** When one resource pack requests both `Text` and `ProtoText`,
  `TextBaker` skips the raw files of the `Baking.ProtoTextPacks` packs, which
  `ProtoTextBaker` alone writes. In every other file `TextBaker` leaves the bound
  entries to `ProtoTextBaker`. A resource pack that requests `Text` without
  `ProtoText` bakes those packs as ordinary raw packs. An entry bound to a prototype
  that the bake does not exclude then fails the bake with
  `Prototype text needs the ProtoText baker in the same resource pack`. Keep
  prototype texts in the resource pack that bakes the prototypes.

### Excluded content and text filters

`MasterBaker` collects what `Baking.ExcludeContent` leaves out of every resource
pack (`Source/Tools/ExcludedContent.h`):

- the files, by stem;
- the prototypes that their `Baking.ProtoFileExtensions` files declare, by type
  (`[Proto<Type>]`, otherwise the section name) and name (`$Name`, otherwise the
  file stem);
- the names of those prototypes regardless of type (`ProtoNames`).

Every baker of the bake shares this one collection, so a text is judged against the
content of every resource pack.

- **Bound entries.** An entry bound to an excluded prototype (`IsProtoExcluded`)
  enters no pack and is no error, also when the resource pack requests `Text`
  without `ProtoText`. A binding to any other unknown prototype still fails the bake.
- **Text filters.** `TextBakingRules::AddTextFilter(name, filter)` adds a named
  filter. `BakingContext::WriteTextPack` is the write path of `TextBaker`,
  `ProtoTextBaker` and project text bakers. It runs every filter, in the order they
  were added, on each written language pack after language normalization. A filter
  receives a `TextPackOutput` (`Collection`, `Language`, `ServerOnly` and the
  `Excluded` content), the entry's `TextPackKey` and its text. It returns `false`
  for an entry that the pack leaves out. Typical rule: a pack whose first key part
  names the owning record leaves out every entry of an excluded owner, tested with
  `IsProtoNameExcluded(*output.Excluded, key.Key1.as_str())`. Each filter adds its
  dropped count to the bake report counter
  `TextFilter.<Name>.<Collection>.<Language>` and logs
  `Text filter <Name> left <n> entries out of <Collection> <Language>`. An empty filter
  or a name that is already added throws `TextBakingRulesException`. Without filters
  every pack is written as it is.
- **Rebakes.** The newest excluded file write time takes part in the text output
  checks of `TextBaker` and `ProtoTextBaker`. A project text baker reads it through
  `BakingContext::GetExcludedContentWriteTime()`.


## Runtime script API

The generated [method reference](../../../generated/api/methods.md) owns exact exported
signatures. The important behavioral contract is:

| API | Sides | Behavior |
|---|---|---|
| `Game.GetLanguage()` | server, client, mapper | Return the Engine instance’s live language as `LanguageName`. |
| `Game.GetText(key)` | client, mapper | Return a uniformly random variant from the current language. A missing key returns an empty string. |
| `Game.GetText(key, index)` | client, mapper | Return the zero-based indexed variant from the current language. Missing or out-of-range returns an empty string; negative index throws. |
| `Game.GetText(langName, key)` | client, mapper | Use the current pack when `langName` is empty or current; otherwise load/cache that language and select uniformly among its variants. No runtime fallback is applied for an absent non-empty language. |
| `Game.GetTextCount(key)` | server, client, mapper | Return variant count, or zero when absent. |
| `Game.IsTextPresent(key)` | server, client, mapper | Return whether at least one variant exists. |
| `Game.ChangeLanguage(langName)` | client, mapper | Replace the current runtime pack; the immutable startup setting is unchanged. |

Startup `Client.Language` initializes live `Game.CurrentLanguage`/`GetLanguage()`
state. `ChangeLanguage` validates no identifier and calls no GUI refresh callback.
Projects own selection, persistence and GUI refresh/rebuild.

A `Client.Language` read from the player's local config (`LocalSettings.focfg`)
is applied only when `Baking.BakeLanguages` declares it. Otherwise the client
logs a warning and falls back to the first `Baking.BakeLanguages` language, so a
saved code the build no longer carries cannot start the client without texts.
The command line overrides the local config afterwards and is not checked.

The server initializes its default language from `Client.Language`. If there are server-only collections, that language must be in `Baking.BakeLanguages` or `ServerEngine::InitLanguageJob` fails. Server `Game.IsTextPresent` and `Game.GetTextCount` query the default pack even when a particular connection selects another language. There is no server-side `Game.GetText` overload.

On the client, `Game.GetText(key)`, `GetText(key, index)`, `GetTextCount` and
`IsTextPresent` read the baked packs of the current language first and the
entries the server delivered for a key those packs lack; see the next section.

## Server text collections

`Baking.ClientTextCollections` names the collections a client package carries. Every
other collection is baked for the server alone, such as dialog lines and story text a
player has not reached, so a collection nobody lists stays off the clients: an empty list
sends none. Every text baker names its outputs through `BakingContext::GetTextOutputName`;
a collection outside the list is written as:

```text
<ResourcePack>.<TextPack>.<Language>.fotxt-bin-server
```

The `-server` suffix keeps the file out of client and mapper packages, and
`TextPack::LoadFromResources` loads only the extension it is given
(`ResourceExtensions::FotxtBin` by default), so a client does not load those entries even from
an unpackaged bake. A project baker of its own text collections uses the same
helper. Changing the list rebuilds every resource, so no output of a moved
collection stays under its previous extension.

The server needs no list of its own: it takes the collection names from the baked
`.fotxt-bin-server` files, loads them for every bake language with
`ResourceExtensions::FotxtBinServer`, and its default language pack holds them too next to
the client packs, so the server knows every text and `Game.IsTextPresent` and
`GetTextCount` on the server see every key.

Delivery follows typed keys. `OutboundHashCollector` finds each `TextPackKey`
value belonging to a server-only collection in remote-call arguments, synced entity properties
and property updates, beside the hashes it already collects. The connection's
`NetTextDelivery` puts a `NetMessage::TextList` with every variant of each entry
the client has not received in front of the message, behind the `HashList` that
teaches the key strings. A connection receives an entry once; an entry without
text in its language arrives empty. The client keeps the entries in a separate
delivered pack and clears it on disconnect.

The client sends `NetMessage::SendLanguage` after the handshake and, while
connected, at the start of a frame that follows a `Game.ChangeLanguage` to another
language than the server last heard, so switching back and forth within one frame
sends nothing. The server switches the connection to that language (a language
without server texts reads the default one, with a warning) and sends every
delivered entry again as one replacing `TextList`; the client then fires
`OnServerTextsReplaced`, and text resolved from the old entries should be resolved
again. A connection gets ten changes a minute: a request over that waits for the
next minute, a later request replaces the waiting one, and a request back to the
language in force is dropped.

The contract for a project:

- a client sees a server text only through a `TextPackKey` the server sent typed:
  an argument, a synced property, or a value nested in them;
- a key the client builds from other data, or one written inside a string (a
  project lexem in a text argument), is not delivered; send it typed alongside;
- `Game.GetText(langName, key)` for another language and the mapper, which has
  no connection, see no delivered entries.

## Engine and project formatting boundary

`TextPack` stores opaque strings. Engine does not define `@pname@`, `@nname@`,
`@sex@`, `@rnd@`, `@arg@`, `@text@`, variant separators, named-argument serialization
or dialog lexems; those belong to project scripts/docs.

Client font rendering owns inline colors; see byte order/flags in the
[font rendering reference](../../reference/font-format/rendering.md):

```text
@color:BBGGRR@
@color:AABBGGRR@
@color:0xBBGGRR@
@color:0xAABBGGRR@
@color@
```

Six hex digits omit alpha, eight include it; `@color@` restores the prior color.
Formatting strips tags. `FontFlag.NoColorize` still strips valid tags but uses the base color.

For project formatting, document/test its side, order relative to retrieval,
nested lookups, escaping/invalid input, random-choice owner and color-tag interaction.

## Authoring workflow

1. Choose the owning pack and semantic complete key.
2. Author the base language, then configured translations using its keys.
3. Use duplicates only for deliberate variants; quote values that contain `#`,
   edge spaces or line breaks.
4. Keep prototype-owned names and descriptions in `$Text` or in raw entries the
   project binder binds to the prototype, never the same key in both.
5. Bake; repair parser, missing-base, collision and intersection failures in sources.
6. Visually check language switching and every project formatter.

## Validation workflow

Engine maintainers changing `TextPack`, `TextBaker`, `ProtoTextBaker`, language
settings, script text methods, or inline color parsing must update
`BuildTools/TextFormatInterface.json`, this guide, and generated outputs in the
same change:

```powershell
python BuildTools\docs_text_format.py --write
python BuildTools\docs_text_format.py --check
python -m unittest BuildTools.tests.test_docs_text_format
```

Run focused native tests for `TextPack`, `TextBaker`, and `ProtoTextBaker` when
their behavior changes. Validate color-parser changes through the nearest
rendering tests and a visible client. Then rebake an embedding project.
Project-owned pack catalogs, translation guards, lexem formatters, and GUI
refresh behavior require project tests rather than Engine fixtures.

Before baking, an embedding project lints its raw `.fotxt` files with
`BuildTools/check_text_packs.py`. It parses each file as `ParseFotxt` does,
simulates the language normalization above for the ordered
`Baking.BakeLanguages` list, and reports parse errors, unknown languages,
duplicates, letters of a disallowed script, and keys or packs that the fallback
would drop or copy; see
[Text Pack, Move Sync and Managed Project Tools](../project/content-and-diagnostics-tools.md#lint-text-packs-before-baking).
Project tools that read raw packs or prototype texts use `BuildTools/fo_formats.py`
(`parse_fotxt`, `parse_text_pack`, `collect_prototype_texts`,
`bake_prototype_text_packs`, `load_text_rules`), which ports the parser,
`Baking.ProtoTextPacks`, the text baking rules and the merge of bound entries; see
[Reading Engine Formats](../project/reading-engine-formats.md).

## Maintenance routing

- raw syntax, key identity, variants, binary loading, or normalization:
  `Source/Common/TextPack.*`;
- filename selection, incremental pack completion, or raw output:
  `Source/Tools/TextBaker.cpp`;
- prototype `$Text`, bound raw entries, inheritance, `Baking.ProtoTextPacks`
  routing, collisions, or intersections: `Source/Tools/ProtoTextBaker.*`;
- the raw text binder and text filters: `Source/Tools/TextBakingRules.*` and
  `BakingContext::GetTextRules`;
- excluded content or the text pack writing point:
  `Source/Tools/ExcludedContent.*`, `BakingContext::WriteTextPack` and
  `MasterBaker::PreparePackContexts`;
- which baker owns a raw pack in a shared resource pack:
  `Source/Tools/TextBaker.cpp` and `BakingContext::IsBakerRequested`;
- script lookup and switching: `Source/Scripting/*GlobalScriptMethods.cpp` plus
  `Source/Client/Client.cpp` or `Source/Server/Server.cpp`;
- inline color tags and all font layout/rendering behavior:
  `Source/Client/FontManager.*` and [Font Formats And Text Layout](font-format.md);
- project pack names, language order, translations, lexems, or GUI refresh:
  the embedding project.
