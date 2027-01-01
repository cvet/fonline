"""Engine-format readers checked against values derived from the Engine parsers and their tests.

Each case names the Engine source or the `Source/Tests` section that fixes the expected value, so a
disagreement points at either the reader or the Engine rather than at this file.
"""

from __future__ import annotations

import ast
import json
import sys
from pathlib import Path

import pytest


ENGINE_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ENGINE_ROOT / 'BuildTools'))

import fo_formats as ff  # noqa: E402


DATA = Path(__file__).resolve().parent / 'data' / 'fo_formats'
PROJECT = DATA / 'Project'
EXPECTED = json.loads((DATA / 'expected.json').read_text(encoding='utf-8'))
TEXT_RULES = DATA / 'text_rules.py'
GOLDEN_RULES = ff.load_text_rules(TEXT_RULES)


def typed_rules(text_packs=ff.DEFAULT_PROTO_TEXT_PACKS) -> ff.TextBakingRules:
    # The rules these tests register, as SetTypedProtoTextBinder does: `Type Proto [Key2 [Key3]]` with a mapped type
    def bind_typed(entry: ff.TextEntry) -> ff.RawTextBinding:
        if entry.key1 not in text_packs:
            return ff.PACK_TEXT
        return ff.RawTextBinding('proto', entry.key1, entry.key2, entry.key3, entry.key4)

    rules = ff.TextBakingRules()
    rules.set_raw_text_binder(bind_typed)
    return rules


def section(text: str, name: str = '', **options: bool) -> dict[str, str]:
    found = ff.parse_config_text(text, **options).first(name)
    assert found is not None
    return found.values


def _reading(document: ff.ConfigDocument) -> list[tuple[str, dict[str, str]]]:
    return [(item.name, item.values) for item in document.sections]


# ---------- configuration grammar: Source/Tests/Test_ConfigFile.cpp ----------

@pytest.mark.parametrize('suffix', ['', '\n'])
def test_terminal_continuation_with_or_without_final_newline(suffix):
    # PreservesTerminalContinuationWithOrWithoutFinalNewline
    assert section('Size = \\' + suffix) == {'Size': ''}
    assert section('Name = first \\' + suffix) == {'Name': 'first'}


def test_append_joins_with_one_space_and_starts_a_missing_key():
    # StoresViewsIntoOwnedInput, AppendsIntoMissingKeyWithoutLeadingSpace, IgnoresEmptyAppendedValueForExistingKey
    assert section('[ProtoItem]\nName = Base\nName += Extra\n', 'ProtoItem')['Name'] == 'Base Extra'
    assert section('[ProtoItem]\nName += Two\n', 'ProtoItem')['Name'] == 'Two'
    assert section('[ProtoItem]\nName = Base\nName +=    # ignored\n', 'ProtoItem')['Name'] == 'Base'


def test_repeated_key_replaces_the_earlier_value():
    # ConfigFile stores (*cur_section)[key] = value
    assert section('[S]\nKey = one\nKey = two\n', 'S') == {'Key': 'two'}


def test_crlf_lines_and_continuation():
    # ParsesCrLfLinesAndContinuation
    values = section('[Section]\r\nline = 1 \\\r\n2\r\nKey = Value\r\n', 'Section')
    assert values == {'line': '1 2', 'Key': 'Value'}


def test_form_feed_and_vertical_tab_are_config_whitespace():
    # TreatsFormFeedAndVerticalTabAsConfigWhitespace
    values = section('[Section]\n\fCount\v=\f42\v\n\vEnabled\f=\vtrue\f\n', 'Section')
    assert values == {'Count': '42', 'Enabled': 'true'}


@pytest.mark.parametrize(('line', 'expected'), [
    ('Text = keep\\#hash # strip this', 'keep\\#hash'),
    ('Text = "quoted # hash" # strip this', '"quoted # hash"'),
    ('Text = "quoted \\" # hash" # strip this', '"quoted \\" # hash"'),
    ('Text = a#b', 'a'),
])
def test_comment_boundaries(line, expected):
    # PreservesEscapedCommentCharacters, PreservesCommentCharactersInsideDoubleQuotes,
    # PreservesCommentCharactersAfterEscapedQuotesInsideDoubleQuotes
    assert section(f'[Section]\n{line}\nOther = value\n', 'Section') == {'Text': expected, 'Other': 'value'}


@pytest.mark.parametrize(('line', 'expected'), [
    ('Formula = "a = b"', ('Formula', '"a = b"', False)),
    ('Path = C:\\"Dir', ('Path', 'C:\\"Dir', False)),
    ('List += x = y', ('List', 'x = y', True)),
    ('"Key" = 1 # a = b', ('"Key"', '1', False)),
    ('Key # = 1', None),
    ('# Key = 1', None),
    ('Key', None),
    (' = 1', None),
])
def test_first_separator_before_a_comment(line, expected):
    assert ff.parse_config_key_value_line(line) == expected


def test_quotes_survive_continuation_and_append():
    # PreservesCommentCharactersInsideDoubleQuotesAcrossContinuedLines, PreservesCommentCharactersInsideQuotedAppendedValues
    assert section('[S]\nText = "quoted # hash" \\\ncontinued # tail\n', 'S')['Text'] == '"quoted # hash" continued'
    assert section('[S]\nText = base\nText += "quoted # hash" # strip\n', 'S')['Text'] == 'base "quoted # hash"'


def test_brace_lines_and_malformed_entries_are_ignored():
    # SkipsBraceFormatLines, IgnoresMalformedSectionsAndEntries, IgnoresEntriesWithEmptyTrimmedKeys
    document = ff.parse_config_text('[]\nNoSeparator\n[ValidSection\n[Good]\n{100}{20}{Payload}\n   = Ignored\n\t+= IgnoredToo\nKey = Value\n')
    assert [item.name for item in document.sections] == ['', 'Good']
    assert document.first('Good').values == {'Key': 'Value'}


def test_header_without_name_keeps_following_keys_in_previous_section():
    # An ignored header does not open a section
    document = ff.parse_config_text('[A]\nx = 1\n[]\ny = 2\n[B\nz = 3\n')
    assert document.first('A').values == {'x': '1', 'y': '2', 'z': '3'}


def test_repeated_and_nested_sections_in_file_order():
    # ReturnsRepeatedSections, StoresNestedSectionNamesVerbatim, ExposesSectionsInFileOrder, SkipsNestedSectionsWhenRequested
    text = '[ProtoMap]\n$Name = MapOne\n[$Name/Item]\nKind = FromOne\n[ProtoMap]\n$Name = MapTwo\n[$Name/Critter]\nKind = Two\n'
    document = ff.parse_config_text(text)
    assert [item.name for item in document.sections] == ['', 'ProtoMap', '$Name/Item', 'ProtoMap', '$Name/Critter']
    assert [item.values['$Name'] for item in document.all('ProtoMap')] == ['MapOne', 'MapTwo']

    skipped = ff.parse_config_text(text, skip_nested_sections=True)
    assert [item.name for item in skipped.sections] == ['', 'ProtoMap', 'ProtoMap']
    assert skipped.sections[1].values == {'$Name': 'MapOne'}


def test_key_lines_cover_continuations_and_appends():
    document = ff.parse_config_text('[S]\nA = 1 \\\n2\nB = x\nB += y\n')
    assert document.first('S').key_lines == {'A': (2, 3), 'B': (4, 5)}


def test_byte_order_mark_is_not_stripped():
    # ConfigFile reads bytes: a BOM keeps the first header from starting with '['
    document = ff.parse_config_text('\ufeff[ProtoItem]\n$Name = X\n')
    assert [item.name for item in document.sections] == ['']
    assert document.main.values == {'$Name': 'X'}


def test_foconfig_reads_through_the_engine_grammar():
    import foconfig

    parser = foconfig.ConfigParser()
    parser.loadFromLines(['Key = "a # b" # c\n', 'List = one\n', 'List += two\n', '[Pack] trailing\n', 'Name = P\n'])
    assert parser.mainSection().content == {'Key': '"a # b"', 'List': 'one two'}
    assert parser.getSections('Pack')[0].getStr('Name') == 'P'


def test_form_feed_and_vertical_tab_are_not_line_whitespace():
    # The constructor trims whole lines and section names with strvex::trim (space, LF, CR, tab); only key and
    # value ranges use TrimConfigRange, which also strips form feed and vertical tab
    text = '[A]\n\f[B]\nx = 1\n[\vC\f]\ny = a \\\f\nz = 2\n'
    expected = [('', {}), ('A', {'x': '1'}), ('\vC\f', {'y': 'a \\', 'z': '2'})]
    assert _reading(ff.parse_config_text(text)) == expected

    import foconfig

    parser = foconfig.ConfigParser()
    parser.loadFromText(text)
    assert [(item.name, item.content) for item in parser.sections] == expected


@pytest.mark.parametrize('suffix', ['', '\n'])
def test_terminal_continuation_ends_on_the_last_physical_line(suffix):
    document = ff.parse_config_text('[S]\nA = 1 \\' + suffix)
    assert document.first('S').key_lines == {'A': (2, 2)}
    assert [(line.physical, line.text, line.first_line, line.last_line) for line in ff.iter_config_lines(ff.split_config_lines('[S]\nA = 1 \\' + suffix))] == [
        (['[S]'], '[S]', 1, 1),
        (['A = 1 \\'], 'A = 1 ', 2, 2),
    ]


# ---------- one grammar behind every entry point ----------

def _format_content_inputs() -> list[str]:
    # Every config text the format_content tests feed or expect: string and bytes literals with a line break, and
    # literal line lists joined the way its fomain_lines helper joins them
    tree = ast.parse(Path(__file__).with_name('test_format_content.py').read_text(encoding='utf-8'))
    texts: list[str] = []

    for node in ast.walk(tree):
        if isinstance(node, ast.Constant) and isinstance(node.value, (str, bytes)):
            value = node.value.decode('utf-8') if isinstance(node.value, bytes) else node.value
            if '\n' in value:
                texts.append(value)
        elif isinstance(node, ast.List) and node.elts and all(isinstance(item, ast.Constant) and isinstance(item.value, str) for item in node.elts):
            texts.append('\n'.join(item.value for item in node.elts))

    return texts


GOLDEN_CONFIG_FILES = sorted(path for path in PROJECT.rglob('*') if path.suffix in ('.fomain', '.fopro', '.fomap'))
FORMAT_CONTENT_INPUTS = _format_content_inputs()
GRAMMAR_CASES = [
    *((path.relative_to(DATA).as_posix(), ff.read_text(path)) for path in GOLDEN_CONFIG_FILES),
    *((f'test_format_content#{index}', text) for index, text in enumerate(FORMAT_CONTENT_INPUTS)),
    *((f'test_format_content#{index}-crlf', text.replace('\n', '\r\n')) for index, text in enumerate(FORMAT_CONTENT_INPUTS)),
]


def test_grammar_cases_cover_the_fixtures():
    assert len(GOLDEN_CONFIG_FILES) >= 10
    assert len(FORMAT_CONTENT_INPUTS) >= 50
    assert any(name.endswith('Golden.fomain') for name, _ in GRAMMAR_CASES)


@pytest.mark.parametrize(('name', 'text'), GRAMMAR_CASES, ids=[name for name, _ in GRAMMAR_CASES])
def test_foconfig_and_format_content_read_like_fo_formats(tmp_path, name, text):
    import foconfig
    import format_content as fc

    expected = _reading(ff.parse_config_text(text))

    def foconfig_reading(load) -> list[tuple[str, dict[str, str]]]:
        parser = foconfig.ConfigParser()
        load(parser)
        return [(item.name, item.content) for item in parser.sections]

    pieces = text.split('\n')
    lines = [piece + '\n' for piece in pieces[:-1]] + ([pieces[-1]] if pieces[-1] else [])
    path = tmp_path.resolve() / 'Config.fomain'
    path.write_bytes(text.encode('utf-8'))
    bom_path = tmp_path.resolve() / 'Bom.fomain'
    bom_path.write_bytes(b'\xef\xbb\xbf' + text.encode('utf-8'))

    assert foconfig_reading(lambda parser: parser.loadFromText(text)) == expected
    assert foconfig_reading(lambda parser: parser.loadFromLines(lines)) == expected
    assert _reading(ff.read_config_file(path)) == expected

    # loadFromFile drops one leading BOM, the Engine reader and read_config_file keep it
    without_bom = _reading(ff.parse_config_text(text.removeprefix('\ufeff')))
    assert foconfig_reading(lambda parser: parser.loadFromFile(path)) == without_bom
    assert foconfig_reading(lambda parser: parser.loadFromFile(bom_path)) == expected
    assert _reading(ff.read_config_file(bom_path)) == _reading(ff.parse_config_text('\ufeff' + text))

    # The formatter's line model classifies every logical line the way the reader applies it
    replayed: list[tuple[str, dict[str, str]]] = [('', {})]
    for line in fc.read_lines(text):
        if line.kind == fc.HEADER:
            replayed.append((line.name, {}))
        elif line.kind == fc.ENTRY and line.entry is not None:
            values = replayed[-1][1]
            if line.entry.append and line.entry.key in values:
                if line.entry.value:
                    values[line.entry.key] += ' ' + line.entry.value
            else:
                values[line.entry.key] = line.entry.value
    assert replayed == expected


# ---------- setting directives: Source/Common/Settings.cpp ResolveSettingValue ----------

def test_env_and_file_directives(tmp_path):
    (tmp_path / 'VERSION').write_text('  4.5.6 \n', encoding='utf-8')
    warnings: list[str] = []

    assert ff.resolve_setting_value('S', 'v$ENV{GAME}-$FILE{VERSION}', tmp_path, environ={'GAME': 'x'}, warnings=warnings) == 'vx-4.5.6'
    assert warnings == []
    assert ff.resolve_setting_value('S', '$ENV{MISSING} $FILE{none.txt}', tmp_path, environ={}, warnings=warnings) == '$ENV{MISSING} $FILE{none.txt}'
    assert len(warnings) == 2
    assert ff.resolve_setting_value('S', 'cost $5 and $OTHER{x}', tmp_path, environ={}) == 'cost $5 and $OTHER{x}'


def test_target_directives_stay_verbatim_only_while_baking(tmp_path):
    assert ff.resolve_setting_value('S', '$TARGET_ENV{HOME}', tmp_path, environ={'HOME': '/h'}) == '$TARGET_ENV{HOME}'
    assert ff.resolve_setting_value('S', '$TARGET_ENV{HOME}', tmp_path, baking_mode=False, environ={'HOME': '/h'}) == '/h'


def test_unclosed_directive_is_rejected(tmp_path):
    with pytest.raises(ff.FormatError, match='Not closed'):
        ff.resolve_setting_value('S', '$ENV{OPEN', tmp_path, environ={})


# ---------- project configuration, resource packs and file walk ----------

def test_golden_project_config():
    config = ff.load_project_config(PROJECT / 'Golden.fomain')
    expected = EXPECTED['config']

    assert config.settings == expected['settings']
    assert {pack.name: {'input_dirs': [path.relative_to(PROJECT.resolve()).as_posix() for path in pack.input_dirs],
                        'bakers': pack.bakers, 'client_only': pack.client_only}
            for pack in config.resource_packs} == expected['packs']
    assert config.setting('Baking.AllowRepeatedProtoParents') == 'True'
    assert config.setting_list('Baking.ProtoFileExtensions') == ['fopro', 'fomap']


def test_golden_project_sub_config():
    config = ff.load_project_config(PROJECT / 'Golden.fomain', sub_config='Smoke')
    expected = EXPECTED['config_smoke']

    assert {key: config.settings[key] for key in expected['settings']} == expected['settings']
    protos = next(pack for pack in config.resource_packs if pack.name == 'Protos')
    assert [path.relative_to(PROJECT.resolve()).as_posix() for path in protos.input_dirs] == expected['protos_input_dirs']
    assert len(next(pack for pack in config.declared_resource_packs if pack.name == 'Protos').input_dirs) == 2


def test_config_rejections(tmp_path):
    cases = {
        '[ResourcePack]\nInputDirs = A\n': 'Resource pack name not specified',
        '[ResourcePack]\nName = P\nServerOnly = True\nClientOnly = True\n': 'common or server',
        '[SubConfig]\nParent = Missing\nName = X\n': 'Parent sub config not found',
        'Baking.IgnoreInputDirs = Nope\n[ResourcePack]\nName = P\nInputDirs = A\n': 'not an input directory',
    }
    for text, message in cases.items():
        path = tmp_path / 'Case.fomain'
        path.write_text(text, encoding='utf-8')
        with pytest.raises(ff.FormatError, match=message):
            ff.load_project_config(path)

    with pytest.raises(ff.FormatError, match='Sub config not found'):
        ff.load_project_config(PROJECT / 'Golden.fomain', sub_config='Absent')


@pytest.mark.parametrize(('path', 'pattern', 'expected'), [
    ('a.fopro', '*', True),
    ('d/a.fopro', '*', False),
    ('d/a.fopro', '**', True),
    ('a.fomap', '**/*.fomap', True),
    ('d/e/_x.fomap', '**/_*.fomap', True),
    ('d/x_.fomap', '**/_*.fomap', False),
    ('ab', 'a?', True),
    ('a/', 'a?', False),
    ('Scenery/House1/x.png', 'Scenery/House*/**', True),
])
def test_resource_glob(path, pattern, expected):
    # FileSystem.cpp MatchResourcePathGlob
    assert ff.match_resource_glob(path, pattern) is expected


def test_golden_prototype_files():
    config = ff.load_project_config(PROJECT / 'Golden.fomain')
    assert sorted(item.path for item in ff.project_prototype_files(config)) == EXPECTED['prototype_files']['files']


def test_first_input_dir_wins_and_missing_dir_fails(tmp_path):
    for root in ('A', 'B'):
        (tmp_path / root).mkdir()
        (tmp_path / root / 'same.fopro').write_text(root, encoding='utf-8')
    pack = ff.ResourcePack('P', tmp_path, [tmp_path / 'A', tmp_path / 'B'], [], [], [], ['Proto'])
    assert [item.file.parent.name for item in ff.pack_files(pack)] == ['A']

    missing = ff.ResourcePack('P', tmp_path, [tmp_path / 'Missing'], [], [], [], ['Proto'])
    with pytest.raises(ff.FormatError, match='Directory not found'):
        ff.pack_files(missing)

    archive = ff.ResourcePack('P', tmp_path, [], [tmp_path / 'data.zip'], [], [], ['Proto'])
    with pytest.raises(ff.FormatError, match='archive'):
        ff.pack_files(archive)
    assert ff.pack_files(archive, skip_archives=True) == []


# ---------- prototypes: Source/Tools/ProtoBaker.cpp, Source/Tests/Test_ProtoBaker.cpp ----------

def resolve_text(text: str, path: str = 'Items/Case.fopro', **options):
    prototypes = ff.collect_prototypes([(path, text)])
    resolved, issues = ff.resolve_prototypes(prototypes, **options)
    return resolved, prototypes.issues + issues


def test_golden_prototypes():
    config = ff.load_project_config(PROJECT / 'Golden.fomain')
    _, resolved, issues = ff.load_project_prototypes(config)
    expected = {key: value for key, value in EXPECTED['prototypes'].items() if key != 'derivation'}

    assert issues == []
    assert {f'{type_name} {name}': value.properties for (type_name, name), value in resolved.items()} == expected
    assert resolved[('Item', 'TwoParents')].property_sources == {'Weight': 'RightParent', 'Cost': 'TwoParents'}
    assert resolved[('Item', 'DiamondChild')].ancestors == ['DiamondBase', 'DiamondVariant', 'DiamondOther']


def test_golden_prototype_texts():
    config = ff.load_project_config(PROJECT / 'Golden.fomain')
    prototypes, resolved, _ = ff.load_project_prototypes(config)
    languages, texts = ff.load_project_prototype_texts(config, prototypes, rules=GOLDEN_RULES)

    assert sorted(pack_file.path for pack_file in ff.project_prototype_text_packs(config)) == ['Items.engl.fotxt', 'Items.russ.fotxt', 'Lore.engl.fotxt']
    assert texts.issues == []

    normalized, issues = ff.bake_prototype_text_packs(resolved, texts, languages)
    for language in ('engl', 'russ'):
        assert sorted(normalized[language]) == ['Critters', 'Items', 'Locations', 'Maps']
        actual: dict[str, list[str]] = {}
        for entry in normalized[language]['Items']:
            if entry.key1 == 'ChildItem':
                actual.setdefault(f'{entry.collection} {entry.key1} {entry.key2}', []).append(entry.text)
        assert actual == EXPECTED['prototype_texts'][language]

    unbound = [' '.join((entry.key1, entry.key2, entry.key3)) for entry in texts.unbound['engl']['Items']]
    assert unbound == EXPECTED['prototype_texts']['unbound_engl_items']
    assert 'Lore' not in texts.unbound['engl']
    assert [issue.code for issue in issues] == ['UNSUPPORTED_LANGUAGE']


def collect_texts(proto_text: str, raw: dict[str, str], languages: tuple[str, ...] = ('engl', 'russ'), text_packs: list[str] | None = None,
                  rules: ff.TextBakingRules | None = None):
    prototypes = ff.collect_prototypes([('Items/Case.fopro', proto_text)])
    resolved, issues = ff.resolve_prototypes(prototypes)
    assert issues == []
    bake_languages = ff.parse_bake_languages(list(languages))
    raw_files = []

    for name, content in raw.items():
        # The cases name a file <Collection>.<Language>.fotxt and get its single section from that name
        collection, language = name.split('.')[:2]
        raw_files.append(ff.parse_fotxt(f'[{collection} {language}]\n{content}', path=name))

    packs = ff.parse_proto_text_packs(text_packs) if text_packs is not None else ff.DEFAULT_PROTO_TEXT_PACKS
    if rules is None:
        rules = typed_rules(packs)
    return resolved, bake_languages, ff.collect_prototype_texts(prototypes, raw_files, bake_languages, text_packs=packs, rules=rules)


def test_bound_prototype_texts_bind_from_any_file_and_inherit():
    # ProtoTextBaker: an entry the binder binds to a prototype is its own text wherever the file is and inherits along $Parent like $Text
    resolved, languages, texts = collect_texts(
        '[ProtoItem]\n$Name = Base\n$Text engl Name = Base name\n[ProtoItem]\n$Name = Child\n$Parent = Base\n'
        '[ProtoCritter]\n$Name = Npc\n',
        {'Items.engl.fotxt': 'Item Base Desc = "Raw base"\nItem Child Name = "Child name"\nNpc = "Untyped, stays in Items"\n',
         'Critters.engl.fotxt': 'Critter Npc Desc Short = "Brief"\n',
         'Dialogs.engl.fotxt': 'Item Child Short = "Typed in another file"\nChild = "Untyped, ignored here"\n'})

    assert texts.issues == []
    child, _ = ff.prototype_text_entries(resolved[('Item', 'Child')], texts, languages)
    assert [(entry.collection, entry.key1, entry.key2, entry.text) for entry in child['engl']] == [
        ('Items', 'Child', 'Desc', 'Raw base'), ('Items', 'Child', 'Name', 'Child name'), ('Items', 'Child', 'Short', 'Typed in another file')]
    npc, _ = ff.prototype_text_entries(resolved[('Critter', 'Npc')], texts, languages)
    assert [(entry.collection, entry.key2, entry.key3, entry.text) for entry in npc['engl']] == [('Critters', 'Desc', 'Short', 'Brief')]
    assert [(entry.key1, entry.text) for entry in texts.unbound['engl']['Items']] == [('Npc', 'Untyped, stays in Items')]
    assert 'Dialogs' not in texts.unbound.get('engl', {})


def test_bound_texts_route_by_configured_packs():
    # RoutesBoundTextsByConfiguredPacks: the bound Key2 and Key3 are the $Text sub keys of the mapped pack
    resolved, languages, texts = collect_texts(
        '[ProtoItem]\n$Name = RoutedItem\n$Text engl Name = Routed item\n[ProtoLocation]\n$Name = RoutedLocation\n',
        {'Notes.engl.fotxt': 'Location RoutedLocation RoutedMap Name = "Map in location"\nNote = "Stays in its own pack"\n'},
        languages=('engl',), text_packs=['Item : Gear', 'Location:World', 'Map:World'])

    assert texts.issues == []
    packs, issues = ff.bake_prototype_text_packs(resolved, texts, languages)
    assert issues == []
    assert sorted(packs['engl']) == ['Gear', 'World']
    assert [(entry.key1, entry.key2, entry.key3, entry.text) for entry in packs['engl']['World']] == [('RoutedLocation', 'RoutedMap', 'Name', 'Map in location')]
    assert [(entry.key1, entry.key2, entry.text) for entry in packs['engl']['Gear']] == [('RoutedItem', 'Name', 'Routed item')]


def test_bound_text_naming_unknown_prototype_fails():
    # RejectsRawTextRepeatingPrototypeKey: a bound entry must name a loaded prototype of that type
    _, _, texts = collect_texts('[ProtoItem]\n$Name = Lamp\n', {'Items.engl.fotxt': 'Item Missing = "Nobody"\nCritter Lamp = "Wrong type"\n'})

    assert [(issue.code, issue.line, issue.message) for issue in texts.issues] == [
        ('UNKNOWN_TEXT_PROTO', 2, 'Text entry binds to unknown prototype Item Missing'),
        ('UNKNOWN_TEXT_PROTO', 3, 'Text entry binds to unknown prototype Critter Lamp')]


def test_binding_needs_a_mapped_type_and_a_prototype_name():
    # RejectsInvalidProtoTextPacks: a bound type needs a Baking.ProtoTextPacks pack, and a binding needs a type and a name
    rules = ff.TextBakingRules()
    rules.set_raw_text_binder(lambda entry: ff.RawTextBinding('proto', entry.key1, entry.key2))

    _, _, texts = collect_texts('[ProtoGizmo]\n$Name = SilentGizmo\n', {'Notes.engl.fotxt': 'Gizmo SilentGizmo = "Bound"\n'}, rules=rules)
    assert [(issue.code, issue.message) for issue in texts.issues] == [
        ('UNMAPPED_TEXT_TYPE', 'Text entry binds to prototype type Gizmo that Baking.ProtoTextPacks maps to no text pack')]

    with pytest.raises(ff.FormatError, match='prototype without type or name'):
        collect_texts('[ProtoItem]\n$Name = Lamp\n', {'Notes.engl.fotxt': 'Item = "No name"\n'}, rules=rules)


def test_binder_of_the_rules_decides_every_raw_entry():
    # FollowsTheBinderOfTheRules: the binder maps any key to a prototype text, a pack entry or a dropped entry
    def bind(entry: ff.TextEntry) -> ff.RawTextBinding:
        assert (entry.collection, entry.language, entry.path) == ('Items', 'engl', 'Items.engl.fotxt')
        if entry.key1 == 'Own':
            return ff.RawTextBinding('proto', 'Item', entry.key2, entry.key3)
        if entry.key1 == 'Drop':
            return ff.DROPPED_TEXT
        return ff.PACK_TEXT

    rules = ff.TextBakingRules()
    rules.set_raw_text_binder(bind)
    resolved, languages, texts = collect_texts('[ProtoItem]\n$Name = BoundItem\n',
                                               {'Items.engl.fotxt': 'Own BoundItem Desc = "Bound"\nDrop BoundItem = "Dropped"\nLoose = "Pack entry"\n'},
                                               languages=('engl',), rules=rules)

    assert texts.issues == []
    packs, issues = ff.bake_prototype_text_packs(resolved, texts, languages)
    assert issues == []
    assert sorted((entry.key1, entry.key2, entry.text) for entry in packs['engl']['Items']) == [('BoundItem', 'Desc', 'Bound'), ('Loose', '', 'Pack entry')]


def test_raw_entries_stay_in_their_pack_without_binder():
    # KeepsEveryRawEntryInItsPackWithoutBinder: the Engine reads no key convention of its own
    _, _, texts = collect_texts('[ProtoItem]\n$Name = Plain\n', {'Items.engl.fotxt': 'Item Plain Desc = "Pack entry"\n'}, languages=('engl',),
                                rules=ff.TextBakingRules())

    assert texts.issues == []
    assert texts.own[('Item', 'Plain')] == {}
    assert [(entry.key1, entry.key2, entry.key3) for entry in texts.unbound['engl']['Items']] == [('Item', 'Plain', 'Desc')]


def test_untyped_entries_of_output_pack_may_not_repeat_prototype_keys():
    # RejectsRawTextRepeatingPrototypeKey: an untyped entry of the pack may not take a key a prototype text already has
    def bake(raw: str) -> list[str]:
        resolved, languages, texts = collect_texts('[ProtoItem]\n$Name = Lamp\n$Text engl Name = Lamp\n', {'Items.engl.fotxt': raw}, languages=('engl',))
        return [issue.code for issue in texts.issues + ff.bake_prototype_text_packs(resolved, texts, languages)[1]]

    assert bake('Lamp Name = "Untyped"\n') == ['RAW_TEXT_INTERSECTION']
    assert bake('Lamp Other = "Untyped"\n') == []
    assert bake('Loose A B C = "Four parts"\n') == ['MALFORMED_ENTRY']


def test_prototypes_sharing_a_pack_may_not_share_a_name():
    # ProtoTextIntersection: prototypes of two types mapped to one pack emit the same complete key
    resolved, languages, texts = collect_texts('[ProtoGizmo]\n$Name = Shared\n$Text = Gizmo\n[ProtoWidget]\n$Name = Shared\n$Text = Widget\n', {},
                                               languages=('engl',), text_packs=['Gizmo:Protos', 'Widget:Protos'])

    _, issues = ff.bake_prototype_text_packs(resolved, texts, languages)
    assert [(issue.code, issue.message) for issue in issues] == [('PROTO_TEXT_INTERSECTION', 'Proto text intersection detected for proto Shared and pack Protos')]


def test_prototype_texts_need_a_configured_pack():
    # RejectsInvalidProtoTextPacks: an entity type with texts must be mapped; one without texts may stay unmapped
    resolved, languages, texts = collect_texts('[ProtoGizmo]\n$Name = PackGizmo\n$Text engl Name = Gizmo\n[ProtoGizmo]\n$Name = Child\n$Parent = PackGizmo\n'
                                               '[ProtoGadget]\n$Name = SilentGadget\n', {}, languages=('engl',), text_packs=['Item:Items'])

    _, issues = ff.bake_prototype_text_packs(resolved, texts, languages)
    assert [(issue.code, issue.message) for issue in issues] == [
        ('MISSING_TEXT_PACK', 'Prototype Gizmo Child has texts but Baking.ProtoTextPacks names no text pack for its type'),
        ('MISSING_TEXT_PACK', 'Prototype Gizmo PackGizmo has texts but Baking.ProtoTextPacks names no text pack for its type')]


@pytest.mark.parametrize(('declarations', 'message'), [
    (['Item'], 'entry is not Type:Pack: Item'),
    (['Item:'], 'entry is not Type:Pack: Item:'),
    ([' : Items'], 'entry is not Type:Pack:  : Items'),
    (['Item:Items', 'Item:Gear'], 'names a type twice: Item:Gear'),
])
def test_proto_text_packs_rejections(declarations, message):
    # ProtoTextBaker::ParseTextPacks
    with pytest.raises(ff.FormatError, match=message):
        ff.parse_proto_text_packs(declarations)


def test_proto_text_packs_parse_and_project_setting(tmp_path):
    assert ff.parse_proto_text_packs(['Item : Gear', 'Location:World', 'Map:World']) == {'Item': 'Gear', 'Location': 'World', 'Map': 'World'}
    assert ff.DEFAULT_PROTO_TEXT_PACKS == {'Item': 'Items', 'Critter': 'Critters', 'Map': 'Maps', 'Location': 'Locations'}

    (tmp_path / 'Main.fomain').write_text('Baking.ProtoTextPacks = Item:Gear Gizmo:Protos\n', encoding='utf-8')
    assert ff.project_proto_text_packs(ff.load_project_config(tmp_path / 'Main.fomain')) == {'Item': 'Gear', 'Gizmo': 'Protos'}


def test_text_baking_rules_registration(tmp_path):
    # TextBakingRules: one binder and uniquely named filters; no binder leaves every raw entry in its pack
    rules = ff.TextBakingRules()
    assert rules.bind_raw_text(ff.TextEntry('Items', 'Item', 'Knife', language='engl')) == ff.PACK_TEXT

    rules.set_raw_text_binder(lambda entry: ff.RawTextBinding('other'))
    with pytest.raises(ff.FormatError, match='already set'):
        rules.set_raw_text_binder(lambda entry: ff.PACK_TEXT)
    with pytest.raises(ff.FormatError, match='unknown kind'):
        rules.bind_raw_text(ff.TextEntry('Items', 'Item', language='engl'))

    # RunsTextFiltersOnEveryWrittenPack: filters run in order and report what each left out
    rules.add_text_filter('NoDrafts', lambda output, entry: not entry.key1.startswith('Draft'))
    rules.add_text_filter('ServerKeepsAll', lambda output, entry: output.server_only or entry.key2 != 'Secret')
    with pytest.raises(ff.FormatError, match='already added: NoDrafts'):
        rules.add_text_filter('NoDrafts', lambda output, entry: True)

    entries = [ff.TextEntry('Quest', 'Draft1'), ff.TextEntry('Quest', 'Gone', 'Secret'), ff.TextEntry('Quest', 'Kept')]
    kept, dropped = rules.filter_text_pack(ff.TextPackOutput('Quest', 'engl'), entries)
    assert [entry.key1 for entry in kept] == ['Kept'] and dropped == {'NoDrafts': 1, 'ServerKeepsAll': 1}
    kept, dropped = rules.filter_text_pack(ff.TextPackOutput('Quest', 'engl', server_only=True), entries)
    assert [entry.key1 for entry in kept] == ['Gone', 'Kept'] and dropped == {'NoDrafts': 1, 'ServerKeepsAll': 0}

    (tmp_path / 'no_rules.py').write_text('RULES = None\n', encoding='utf-8')
    with pytest.raises(ff.FormatError, match='no register_text_rules'):
        ff.load_text_rules(tmp_path / 'no_rules.py')
    assert GOLDEN_RULES.binder is not None and GOLDEN_RULES.filters == []


def test_fixed_type_prototypes_contribute_no_texts():
    # ProtoTextBaker get_text_pack_name: fixed types keep their texts out of every pack, and the binder leaves an unmapped Key1 in the pack
    prototypes = ff.collect_prototypes([('Protos/Mixed.fopro', '[Blueprint]\n$Name = Door\n$Text engl Name = Door\n'
                                                               '[ProtoGizmo]\n$Name = Gear\n')])
    resolved, _ = ff.resolve_prototypes(prototypes)
    languages = ff.parse_bake_languages(['engl'])
    raw = ff.parse_fotxt('[Protos engl]\nBlueprint Door Desc = "Loose"\nGizmo Gear Desc = "Bound"\n')
    texts = ff.collect_prototype_texts(prototypes, [raw], languages, text_packs={'Gizmo': 'Protos'}, rules=typed_rules({'Gizmo': 'Protos'}))

    assert ff.prototype_text_entries(resolved[('Blueprint', 'Door')], texts, languages) == ({}, [])
    assert [entry.text for entry in ff.prototype_text_entries(resolved[('Gizmo', 'Gear')], texts, languages)[0]['engl']] == ['Bound']
    assert [entry.key1 for entry in texts.unbound['engl']['Protos']] == ['Blueprint']


def test_raw_prototype_text_colliding_with_text_field_fails():
    # ProtoTextBaker: the same prototype may not declare one language and key in $Text and in a raw file
    _, _, texts = collect_texts('[ProtoItem]\n$Name = Lamp\n$Text engl Name = Lamp\n$Text russ = Лампа\n',
                                {'Items.engl.fotxt': '\nItem Lamp Name = "Raw lamp"\nItem Lamp Name = "Second"\n', 'Items.russ.fotxt': 'Item Lamp = "Сырая"\n',
                                 'Items.deu.fotxt': 'Item Lamp = "Lampe"\n'})

    assert [(issue.code, issue.path, issue.line) for issue in texts.issues] == [
        ('TEXT_COLLISION', 'Items.engl.fotxt', 3), ('TEXT_COLLISION', 'Items.russ.fotxt', 2), ('UNSUPPORTED_LANGUAGE', 'Items.deu.fotxt', 2)]


def test_project_text_packs_leave_prototype_packs_to_proto_text(tmp_path):
    # TextBaker leaves the entries of the Baking.ProtoTextPacks collections to ProtoTextBaker when the same resource pack requests ProtoText;
    # the collection comes from the section, whatever the file name
    (tmp_path / 'Shared').mkdir()
    (tmp_path / 'Plain').mkdir()
    for directory in ('Shared', 'Plain'):
        (tmp_path / directory / 'Mixed.fotxt').write_text('[Items engl]\nA = "a"\n[Game engl]\nB = "b"\nItem Knife Desc = "Typed"\n', encoding='utf-8')
    (tmp_path / 'Main.fomain').write_text('[ResourcePack]\nName = Shared\nInputDirs = Shared\nBakers = Text ProtoText\n'
                                         '[ResourcePack]\nName = Plain\nInputDirs = Plain\nBakers = Text\n', encoding='utf-8')
    config = ff.load_project_config(tmp_path / 'Main.fomain')

    assert [pack_file.file.relative_to(tmp_path).as_posix() for pack_file in ff.project_text_packs(config)] == ['Shared/Mixed.fotxt', 'Plain/Mixed.fotxt']
    assert [pack_file.file.relative_to(tmp_path).as_posix() for pack_file in ff.project_prototype_text_packs(config)] == ['Shared/Mixed.fotxt']
    selected = ff.project_text_baker_packs(config, rules=GOLDEN_RULES)
    assert [[(entry.collection, entry.key1) for entry in text_file.entries] for text_file in selected] == [
        [('Game', 'B')], [('Items', 'A'), ('Game', 'B')]]
    assert [[issue.code for issue in text_file.issues] for text_file in selected] == [[], ['PROTO_TEXT_WITHOUT_BAKER']]


def test_repeated_parent_forbidden():
    # RejectsRepeatedProtoParentWhenNotAllowed, AcceptsUnrelatedParentsAndPlainChainsWhenRepetitionIsForbidden
    config = ff.load_project_config(PROJECT / 'Golden.fomain')
    sources = ff.read_pack_files(ff.project_metadata_sources(config))
    migrations = ff.MigrationRules.from_tags(tag for path, text in sources for tag in ff.iter_metadata_tags(text, path))
    prototypes = ff.collect_prototypes(ff.read_pack_files(ff.project_prototype_files(config)), migrations=migrations)
    resolved, issues = ff.resolve_prototypes(prototypes, allow_repeated_parents=False, migrations=migrations)

    assert [(issue.code, issue.message.split()[1]) for issue in issues] == [('REPEATED_PARENT', 'DiamondChild')]
    assert ('Item', 'DiamondChild') not in resolved
    assert resolved[('Item', 'DiamondVariant')].properties['LightDistance'] == '2'


@pytest.mark.parametrize('allow_repeated', [True, False])
@pytest.mark.parametrize('text', [
    '[ProtoItem]\n$Name = SelfCycle\n$Parent = SelfCycle\n',
    '[ProtoItem]\n$Name = CycleA\n$Parent = CycleB\n[ProtoItem]\n$Name = CycleB\n$Parent = CycleA\n',
    '[ProtoItem]\n$Name = LongA\n$Parent = LongC\n[ProtoItem]\n$Name = LongB\n$Parent = LongA\n[ProtoItem]\n$Name = LongC\n$Parent = LongB\n',
])
def test_parent_cycles_fail_under_every_setting(text, allow_repeated):
    # RejectsProtoParentCycleUnderEverySetting: every prototype on the cycle fails
    resolved, issues = resolve_text(text, allow_repeated_parents=allow_repeated)
    assert resolved == {}
    assert issues and {issue.code for issue in issues} == {'PARENT_CYCLE'}


def test_missing_and_cross_type_parents():
    # RejectsMissingDirectProtoParent, RejectsProtoParentFromAnotherType
    _, issues = resolve_text('[ProtoItem]\n$Name = Orphan\n$Parent = Missing\n')
    assert [issue.code for issue in issues] == ['MISSING_PARENT']

    _, issues = resolve_text('[ProtoItem]\n$Name = SharedBase\n[ProtoCritter]\n$Name = WrongChild\n$Parent = SharedBase\n')
    assert [issue.code for issue in issues] == ['MISSING_PARENT']

    _, issues = resolve_text('[ProtoItem]\n$Name = A\n$Parent = B\n[ProtoItem]\n$Name = B\n$Parent = Gone\n')
    assert [issue.code for issue in issues] == ['MISSING_PARENT', 'MISSING_PARENT']
    assert 'parent of B' in issues[0].message


def test_rightmost_parent_wins_and_child_replaces_whole_values():
    resolved, issues = resolve_text('[ProtoItem]\n$Name = A\nList = 1 2\nX = a\n[ProtoItem]\n$Name = B\nX = b\n'
                                    '[ProtoItem]\n$Name = C\n$Parent = A B\nList = 3\n')
    assert issues == []
    assert resolved[('Item', 'C')].properties == {'List': '3', 'X': 'b'}


def test_name_rules_and_duplicates():
    # RejectsWhitespaceInExplicitProtoName, RejectsWhitespaceInFileStemProtoName, RejectsDuplicateProtoIdsAcrossFiles,
    # RejectsCollidingAnonymousMapAnchors
    prototypes = ff.collect_prototypes([
        ('Items/Bad.fopro', '[ProtoItem]\n$Name = Bad Name\n'),
        ('Items/Bad Name.fopro', '[ProtoItem]\n'),
        ('Items/Slash.fopro', '[ProtoItem]\n$Name = A/B\n'),
        ('Items/One.fopro', '[ProtoItem]\n$Name = Duplicate\n'),
        ('Items/Two.fopro', '[ProtoItem]\n$Name = Duplicate\n'),
        ('Maps/Collide.fomap', '[ProtoMap]\nOutside = True\n[ProtoMap]\nOutside = False\n'),
    ])
    assert [issue.code for issue in prototypes.issues] == ['INVALID_PROTO_NAME', 'INVALID_PROTO_NAME', 'INVALID_PROTO_NAME',
                                                          'DUPLICATE_PROTO', 'DUPLICATE_PROTO']
    assert set(prototypes.prototypes) == {('Item', 'Duplicate'), ('Map', 'Collide')}


def test_section_typing():
    # RejectsInvalidProtoSectionNames; BakesDynamicFixedTypeProtos
    files = [('Protos/Mixed.fopro', '[Blueprint]\n$Name = Door\n[BrokenSection]\n$Name = Broken\n[Proto]\n$Name = Bare\n')]
    strict = ff.collect_prototypes(files, fixed_types={'Blueprint'})
    assert set(strict.prototypes) == {('Blueprint', 'Door')}
    assert [issue.code for issue in strict.issues] == ['INVALID_SECTION', 'INVALID_SECTION']

    lenient = ff.collect_prototypes(files)
    assert set(lenient.prototypes) == {('Blueprint', 'Door'), ('BrokenSection', 'Broken'), ('Proto', 'Bare')}


def test_migration_resolves_identity_before_duplicate_detection():
    rules = ff.MigrationRules.from_tags(ff.iter_metadata_tags('///@ MigrationRule Proto Item Rename Old New\n'))
    prototypes = ff.collect_prototypes([('a.fopro', '[ProtoItem]\n$Name = Old\n'), ('b.fopro', '[ProtoItem]\n$Name = New\n')], migrations=rules)
    assert [issue.code for issue in prototypes.issues] == ['DUPLICATE_PROTO']
    assert prototypes.prototypes[('Item', 'New')].authored_name == 'Old'


FALLBACK_CHAIN_LANGUAGES = ('russ', 'engl', 'ru18:russ', 'en18:engl')


def test_nearest_level_with_text_along_fallback_chain_supplies_value():
    # NearestLevelWithTextAlongFallbackChainSuppliesValue
    resolved, languages, texts = collect_texts(
        '[ProtoCritter]\n$Name = Gunner\n$Text russ = Gunner ru\n$Text engl = Gunner en\n$Text ru18 = Gunner ru18\n'
        '$Text russ Desc = Gunner desc ru\n$Text engl Desc = Gunner desc en\n$Text ru18 Desc = Gunner desc ru18\n$Text en18 Desc = Gunner desc en18\n'
        '[ProtoCritter]\n$Name = Sapper\n$Parent = Gunner\n$Text russ Desc = Sapper desc ru\n$Text engl Desc = Sapper desc en\n'
        '[ProtoCritter]\n$Name = GunnerClone\n$Parent = Gunner\n'
        '[ProtoCritter]\n$Name = SapperRecruit\n$Parent = Sapper\n'
        '[ProtoCritter]\n$Name = Veteran\n$Parent = Gunner\n$Text russ Desc = Veteran desc ru\n$Text ru18 Desc = Veteran desc ru18\n'
        '[ProtoCritter]\n$Name = VeteranRecruit\n$Parent = Veteran\n'
        '[ProtoCritter]\n$Name = Scout\n$Parent = Gunner\n$Text russ Desc = Scout desc ru\n',
        {}, languages=FALLBACK_CHAIN_LANGUAGES)
    assert texts.issues == []

    # Before normalization the dependent languages lose the inherited key instead of keeping the farther value
    sapper, _ = ff.prototype_text_entries(resolved[('Critter', 'Sapper')], texts, languages)
    assert [(entry.key2, entry.text) for entry in sapper['ru18']] == [('', 'Gunner ru18')]
    assert 'en18' not in sapper

    packs, issues = ff.bake_prototype_text_packs(resolved, texts, languages)
    assert issues == []

    def text(language: str, name: str, key2: str = '') -> str:
        return next(entry.text for entry in packs[language]['Critters'] if entry.key1 == name and entry.key2 == key2)

    assert (text('ru18', 'Sapper', 'Desc'), text('en18', 'Sapper', 'Desc')) == ('Sapper desc ru', 'Sapper desc en')
    assert (text('ru18', 'Sapper'), text('en18', 'Sapper')) == ('Gunner ru18', 'Gunner en')
    assert (text('ru18', 'GunnerClone', 'Desc'), text('en18', 'GunnerClone', 'Desc')) == ('Gunner desc ru18', 'Gunner desc en18')
    assert [text(language, 'SapperRecruit', 'Desc') for language in ('ru18', 'en18', 'russ')] == ['Sapper desc ru', 'Sapper desc en', 'Sapper desc ru']
    assert (text('ru18', 'Veteran', 'Desc'), text('ru18', 'VeteranRecruit', 'Desc')) == ('Veteran desc ru18', 'Veteran desc ru18')
    assert (text('engl', 'Veteran', 'Desc'), text('en18', 'Veteran', 'Desc')) == ('Veteran desc ru', 'Veteran desc ru')
    assert [text(language, 'Scout', 'Desc') for language in ('engl', 'ru18', 'en18')] == ['Scout desc ru'] * 3


def test_nearest_level_along_fallback_chain_covers_bound_raw_entries():
    # NearestLevelAlongFallbackChainCoversRawTextEntries
    resolved, languages, texts = collect_texts(
        '[ProtoItem]\n$Name = FallbackBase\n'
        '[ProtoItem]\n$Name = FallbackClone\n$Parent = FallbackBase\n'
        '[ProtoItem]\n$Name = FallbackRawChild\n$Parent = FallbackBase\n'
        '[ProtoItem]\n$Name = FallbackProtoChild\n$Parent = FallbackBase\n$Text russ Desc = Proto child desc ru\n'
        '[ProtoItem]\n$Name = FallbackOverlayParent\n$Text russ Desc = Overlay parent desc ru\n$Text ru18 Desc = Overlay parent desc ru18\n'
        '[ProtoItem]\n$Name = FallbackOverlayChild\n$Parent = FallbackOverlayParent\n',
        {'Items.russ.fotxt': 'Item FallbackBase Desc = "Base desc ru"\nItem FallbackRawChild Desc = "Raw child desc ru"\n'
                             'Item FallbackOverlayChild Desc = "Overlay child desc ru"\n',
         'Items.ru18.fotxt': 'Item FallbackBase Desc = "Base desc ru18"\n'},
        languages=FALLBACK_CHAIN_LANGUAGES)
    assert texts.issues == []

    packs, issues = ff.bake_prototype_text_packs(resolved, texts, languages)
    assert issues == []

    def text(language: str, name: str) -> str:
        return next(entry.text for entry in packs[language]['Items'] if entry.key1 == name and entry.key2 == 'Desc')

    # The parent's own overlay entry stays, and a child without own text inherits it
    assert (text('ru18', 'FallbackBase'), text('ru18', 'FallbackClone')) == ('Base desc ru18', 'Base desc ru18')
    # A child's base-language entry or $Text hides the parent's overlay entry of the same key
    assert (text('ru18', 'FallbackRawChild'), text('en18', 'FallbackRawChild')) == ('Raw child desc ru', 'Raw child desc ru')
    assert (text('ru18', 'FallbackProtoChild'), text('engl', 'FallbackProtoChild')) == ('Proto child desc ru', 'Proto child desc ru')
    # A child's base-language entry hides the parent's overlay $Text as well
    assert (text('ru18', 'FallbackOverlayParent'), text('ru18', 'FallbackOverlayChild')) == ('Overlay parent desc ru18', 'Overlay child desc ru')


def test_fallback_chain():
    languages = ff.parse_bake_languages(['russ', 'engl', 'ru18:russ', 'en18:engl'])
    assert [languages.fallback_chain(language) for language in languages.languages] == [[], ['russ'], ['russ'], ['engl', 'russ']]
    with pytest.raises(ff.FormatError, match='absent from BakeLanguages'):
        languages.fallback_chain('span')


@pytest.mark.parametrize(('value', 'expected'), [
    ('Line\\nBreak', 'Line\nBreak'),
    ('a\\rb', 'ab'),
    ('say \\"hi\\"', 'say "hi"'),
    ('back\\\\slash', 'back\\slash'),
    ('tab\\tkept', 'tab\\tkept'),
    ('"protected text"', 'protected text'),
    ('', ''),
])
def test_decode_string(value, expected):
    # AnyData.cpp StringEscaping::DecodeString; Test_ProtoTextBaker decodes "Line\nBreak"
    assert ff.decode_string(value) == expected


@pytest.mark.parametrize(('value', 'message'), [
    ('"open', 'Unterminated'),
    ('"a"b"', 'Unexpected closing quote'),
    ('trailing\\', 'Invalid escape'),
])
def test_decode_string_rejections(value, message):
    with pytest.raises(ff.FormatError, match=message):
        ff.decode_string(value)


def test_prototype_text_key_shape():
    languages = ff.parse_bake_languages(['engl'])
    prototypes = ff.collect_prototypes([('Critters/Npc.fopro', '[ProtoCritter]\n$Name = Npc\n$Text = Default\n$Text engl Desc Short = Brief\n$Text engl A B C = x\n')])
    with pytest.raises(ff.FormatError, match='too many tokens'):
        ff.collect_prototype_texts(prototypes, [], languages)

    prototypes = ff.collect_prototypes([('Protos/G.fopro', '[ProtoGizmo]\n$Name = G\n$Text = Default\n$Text engl Desc Short = Brief\n')])
    resolved, _ = ff.resolve_prototypes(prototypes)
    entries, _ = ff.prototype_text_entries(resolved[('Gizmo', 'G')], ff.collect_prototype_texts(prototypes, [], languages, text_packs={'Gizmo': 'Protos'}), languages)
    assert [(entry.collection, entry.key1, entry.key2, entry.key3, entry.text) for entry in entries['engl']] == [
        ('Protos', 'G', '', '', 'Default'), ('Protos', 'G', 'Desc', 'Short', 'Brief')]


# ---------- text packs: Source/Common/TextPack.cpp, Source/Tests/Test_TextPack.cpp ----------

def entries_of(pack: ff.TextPack | ff.TextFile) -> list[tuple[str, str, str]]:
    return [(entry.key1, entry.key2, entry.text) for entry in pack.entries]


def parse_section(body: str, section: str = 'Dialogs engl') -> ff.TextFile:
    # One section whose header takes line 1, so the body starts at line 2
    return ff.parse_fotxt(f'[{section}]\n{body}', path='Case.fotxt')


def test_text_pack_keys_escaped_line_breaks_and_continuations():
    # ParseFotxtParsesKeysEscapedLineBreaksAndContinuations, ParseFotxtReportsEntriesInFileOrder
    pack = parse_section('# Comment line\n100 = "Hello"\n\n  200 3 = "World"  # trailing comment\r\n300 = "Line1\\n  Line2 "\n400 = "Wrapped   \\\n   text"\n')
    assert entries_of(pack) == [('100', '', 'Hello'), ('200', '3', 'World'), ('300', '', 'Line1\n  Line2 '), ('400', '', 'Wrapped text')]
    assert [entry.line for entry in pack.entries] == [3, 5, 6, 7]
    assert {(entry.collection, entry.language, entry.path) for entry in pack.entries} == {('Dialogs', 'engl', 'Case.fotxt')}
    assert pack.issues == []

    ordered = parse_section('# Header\nFirst = "One"\n\nSecond Part = "Two\\nlines \\\n  wrapped"\nThird A B = Bare\nFirst = "Again"\n', 'Order engl')
    assert [(entry.key1, entry.key2, entry.key3, entry.text, entry.line) for entry in ordered.entries] == [
        ('First', '', '', 'One', 3), ('Second', 'Part', '', 'Two\nlines wrapped', 5), ('Third', 'A', 'B', 'Bare', 7), ('First', '', '', 'Again', 8)]


def test_sections_prefix_entry_keys():
    # ParseFotxtPrefixesEntryKeysWithTheirSection: the section parts precede the entry key, the file name means nothing
    text_file = ff.parse_fotxt('Game engl Hello = "Full key outside a section"\n'
                               '[Items engl]\nKnife Desc = "Sharp"\n'
                               '[ Items  russ  Knife ]\nDesc = "Острый"\nName Short = "Нож"\n'
                               '[Items engl]\nKnife Name = "Knife"\n'
                               '[Lore engl Camp Gate]\nNote = "Fourth part for a binder"\n', path='Anything.txt')
    assert [(entry.collection, entry.language, entry.key1, entry.key2, entry.key3, entry.key4, entry.text) for entry in text_file.entries] == [
        ('Game', 'engl', 'Hello', '', '', '', 'Full key outside a section'),
        ('Items', 'engl', 'Knife', 'Desc', '', '', 'Sharp'),
        ('Items', 'russ', 'Knife', 'Desc', '', '', 'Острый'),
        ('Items', 'russ', 'Knife', 'Name', 'Short', '', 'Нож'),
        ('Items', 'engl', 'Knife', 'Name', '', '', 'Knife'),
        ('Lore', 'engl', 'Camp', 'Gate', 'Note', '', 'Fourth part for a binder')]
    assert text_file.issues == []
    assert [(pack.collection, pack.language, len(pack.entries)) for pack in text_file.packs()] == [
        ('Game', 'engl', 1), ('Items', 'engl', 2), ('Items', 'russ', 2), ('Lore', 'engl', 1)]
    assert text_file.values('Items', 'russ', 'Knife', 'Desc') == ['Острый']

    fourth = ff.parse_fotxt('[Lore engl Camp Gate Note]\nExtra More = "Seven parts"\n')
    assert [(issue.line, issue.message) for issue in fourth.issues] == [(2, 'Text entry key has more than four parts after its collection and language: 5')]


def test_text_pack_continuation_follows_config_file():
    # A continuation joins any logical line, so it can also extend a comment or an unquoted value; a final one still ends its entry
    pack = parse_section('# Note \\\nHidden = "inside the comment"\nBare = one \\\n two # comment\nLast = "end \\', 'Wrap engl')
    assert entries_of(pack) == [('Bare', '', 'one two')]
    assert [(issue.line, issue.message) for issue in pack.issues] == [
        (6, 'Quoted text value is not closed, a line break inside a text is written as \\n')]


def test_text_pack_three_key_parts_and_variants():
    # ParseFotxtSupportsThreeKeyPartsAndVariants
    pack = ff.load_fotxt_entries(parse_section('QuestEntry = "Base"\nQuestEntry Suffix = "Combined"\nLaserRifle Desc Short = "Compact"\nQuestEntry = "Second"',
                                               'Quest engl').packs()[0])
    assert pack.values('QuestEntry') == ['Base', 'Second']
    assert pack.values('QuestEntry', 'Suffix') == ['Combined']
    assert pack.values('LaserRifle', 'Desc', 'Short') == ['Compact']


def test_text_pack_values_decode_like_prototype_text():
    # ParseFotxtDecodesValuesLikePrototypeText: BOM, escapes, '#' inside quotes, unquoted values, empty values
    text_file = ff.parse_fotxt('\ufeff[Game engl]\nQuoted = "Say \\"hi\\" # not a comment\\nnext\\\\"\nUnquoted = a = b \\n c # comment\nEmpty = ""\nBare =')
    assert text_file.issues == []
    assert text_file.values('Game', 'engl', 'Quoted') == ['Say "hi" # not a comment\nnext\\']
    assert text_file.values('Game', 'engl', 'Unquoted') == ['a = b \n c']
    assert text_file.values('Game', 'engl', 'Empty') == [''] and text_file.values('Game', 'engl', 'Bare') == ['']
    assert parse_section('Tab = "a\\tb\\r"\n', 'Game engl').values('Game', 'engl', 'Tab') == ['a\\tb']


@pytest.mark.parametrize(('text', 'line', 'message'), [
    # FO_TEMPORARY_COMPAT(FotxtBraceSyntax, "2027-03-31"): the two brace cases go with the native marker
    ('Valid = "Text"\n{20}{}{Removed brace syntax}', 3, 'removed brace syntax'),
    ('Valid = "Text"\n{20}{}{Removed = brace syntax}', 3, 'removed brace syntax'),
    ('Valid = "Text"\nNoSeparator "Text"', 3, 'is not a \'Key1 Key2 Key3 = "Text"\' line'),
    ('= "Empty key"', 2, 'is not a \'Key1 Key2 Key3 = "Text"\' line'),
    ('Valid = "Text"\n[Unclosed header', 3, 'is not a \'Key1 Key2 Key3 = "Text"\' line'),
    ('Valid = "Text"\n[ ]', 3, 'is not a \'Key1 Key2 Key3 = "Text"\' line'),
    ('Valid = "Text"\n[Dialogs]\nShort = "Only a collection"', 4, 'must name a collection, a language and a key: Dialogs Short'),
    ('Valid = "Text"\n[Dialogs engl] # comment\nValid = "Again"\n[Dialogs engl Too Many Key Parts]\nLast = "Seven"', 6,
     'more than four parts after its collection and language: 5'),
    ('Valid = "Text"\nValid += "More"', 3, "appends with '+='"),
    ('Bad"Key = "Text"', 2, 'contains a quote'),
    ('Tab\tKey = "Text"', 2, 'contains a quote'),
    ('Valid = "Text"\nOpen = "Never closed\nstill open', 3, 'not closed, a line break inside a text is written as \\n'),
    ('Valid = "Text"\nBroken = "Literal\nline break"', 3, 'not closed, a line break inside a text is written as \\n'),
    ('Tail = "Closed" garbage', 2, 'closing quote of a text value:  garbage'),
    ('Escape = trailing\\', 2, 'unfinished escape'),
])
def test_malformed_text_entries(text, line, message):
    # MalformedFotxtThrowsWithoutReturningEntries: the Engine rejects the file at the first such entry
    text_file = parse_section(text)
    assert {issue.code for issue in text_file.issues} == {'MALFORMED_ENTRY'}
    assert text_file.issues[0].line == line
    assert message in text_file.issues[0].message
    assert text_file.values('Dialogs', 'engl', 'Valid')[:1] == (['Text'] if text.startswith('Valid') else [])


def test_section_part_with_quote_and_missing_section_fail():
    assert 'contains a quote or tab: Ga"me' in ff.parse_fotxt('[Ga"me engl]\nKey = "Text"\n').issues[0].message
    assert 'must name a collection, a language and a key: Key' in ff.parse_fotxt('Key = "Text"\n').issues[0].message


def test_text_pack_recovery():
    # The port keeps reading after a malformed line; an unclosed value ends with its line
    pack = parse_section('A = "a"\nbroken\nB = "b" # ok\nC = "open\nD = d\n', 'D engl')
    assert entries_of(pack) == [('A', '', 'a'), ('B', '', 'b'), ('D', '', 'd')]
    assert [issue.line for issue in pack.issues] == [3, 5]


def test_parse_fotxt_keeps_fourth_key_part_of_prototype_text():
    # ParseFotxtKeepsFourthKeyPartOfPrototypeText: ParseFotxt takes four parts after the collection and language, LoadFromFotxtEntries three
    raw = parse_section('Location Camp Entrance Name = "Gate"\nPlain = "Text"\n', 'Game engl')
    assert [(entry.key1, entry.key2, entry.key3, entry.key4, entry.text) for entry in raw.entries] == [
        ('Location', 'Camp', 'Entrance', 'Name', 'Gate'), ('Plain', '', '', '', 'Text')]
    assert raw.issues == []

    loaded = ff.load_fotxt_entries(raw.packs()[0])
    assert entries_of(loaded) == [('Plain', '', 'Text')]
    assert [(issue.code, issue.line, issue.message) for issue in loaded.issues] == [
        ('MALFORMED_ENTRY', 2, 'Text entry key has more than three parts: Location')]

    mixed = ff.load_fotxt_entries(ff.TextPack('Game', 'engl', [ff.TextEntry('Game', 'A', language='engl'), ff.TextEntry('Game', 'B', language='russ')]))
    assert [entry.key1 for entry in mixed.entries] == ['A'] and [issue.code for issue in mixed.issues] == ['MIXED_LANGUAGES']


def test_text_baker_entries_leave_bound_texts_to_proto_text():
    # LeavesBoundPrototypeTextsToProtoTextBaker: left out with ProtoText in the same resource pack, an error without it
    raw = parse_section('1 = "Hello wasteland"\nItem LaserRifle Desc = "Typed"\n', 'Game engl')
    rules = typed_rules(ff.parse_proto_text_packs(['Item:Items']))

    delegated = ff.text_baker_entries(raw, True, rules)
    assert entries_of(delegated) == [('1', '', 'Hello wasteland')] and delegated.issues == []

    alone = ff.text_baker_entries(raw, False, rules)
    assert entries_of(alone) == [('1', '', 'Hello wasteland')]
    assert [(issue.code, issue.line) for issue in alone.issues] == [('PROTO_TEXT_WITHOUT_BAKER', 3)]

    # KeepsEveryRawEntryInItsPackWithoutBinder
    assert entries_of(ff.text_baker_entries(raw, False)) == [('1', '', 'Hello wasteland'), ('Item', 'LaserRifle', 'Typed')]

    # The Baking.ProtoTextPacks collections are ProtoTextBaker's, undeclared languages are warned about and skipped
    mixed = ff.parse_fotxt('[Items engl]\nKnife = "Knife"\n[Game deu]\nHallo = "Hallo"\nWieder = "Wieder"\n[Game engl]\nHello = "Hello"\n', path='Mixed.fotxt')
    selected = ff.text_baker_entries(mixed, True, delegated_packs={'Items'}, languages=ff.parse_bake_languages(['engl']))
    assert entries_of(selected) == [('Hello', '', 'Hello')]
    assert [(issue.code, issue.line, issue.message) for issue in selected.issues] == [
        ('UNSUPPORTED_LANGUAGE', 4, 'Unsupported language deu in text file Mixed.fotxt')]


def test_bake_text_packs_merge_files_by_key():
    # MergesSourcesOfOneCollectionAndLanguage, RejectsKeyRepeatedByAnotherFile, RejectsCollectionWithoutDefaultLanguage
    languages = ff.parse_bake_languages(['engl', 'russ'])
    first = ff.parse_fotxt('[Game engl]\nA = "a"\nA = "a2"\n[Game russ]\nA = "а"\n', path='First.fotxt')
    second = ff.parse_fotxt('[Game engl]\nB = "b"\n[Game russ]\nB = "б"\n', path='Second.fotxt')
    packs, issues = ff.bake_text_packs([first, second], languages)
    assert issues == []
    assert [(entry.key1, entry.text, entry.path) for entry in packs['engl']['Game']] == [
        ('A', 'a', 'First.fotxt'), ('A', 'a2', 'First.fotxt'), ('B', 'b', 'Second.fotxt')]
    assert [entry.text for entry in packs['russ']['Game']] == ['а', 'б']

    repeated = ff.parse_fotxt('[Game engl]\nA = "again"\n', path='Third.fotxt')
    orphan = ff.parse_fotxt('[Lore russ]\nNote = "Только русский"\n', path='Lore.fotxt')
    packs, issues = ff.bake_text_packs([first, repeated, orphan], languages)
    assert [(issue.code, issue.path, issue.line, issue.message) for issue in issues] == [
        ('TEXT_KEY_REPEATED', 'Third.fotxt', 2, 'Text key Game A of language engl is also declared by First.fotxt'),
        ('MISSING_DEFAULT_LANGUAGE', '', 0, 'Text collection Lore has no entries in the default language engl')]
    assert [entry.text for entry in packs['engl']['Game']] == ['a', 'a2'] and 'Lore' not in packs['russ']


def test_golden_text_packs():
    config = ff.load_project_config(PROJECT / 'Golden.fomain')
    languages = ff.parse_bake_languages(config.setting_list('Baking.BakeLanguages'))
    text_files = ff.project_text_baker_packs(config)

    assert all(text_file.issues == [] for text_file in text_files)
    normalized, issues = ff.bake_text_packs(text_files, languages)
    assert issues == []
    for language in ('engl', 'russ'):
        actual: dict[str, list[str]] = {}
        for entry in normalized[language]['Dialogs']:
            actual.setdefault(f'{entry.collection} {entry.key1} {entry.key2}', []).append(entry.text)
        assert actual == EXPECTED['text_packs'][language]


def test_bake_languages():
    # ParseBakeLanguagesNormalizesInlineFallbacks, ParseBakeLanguagesRejectsInvalidDeclarations
    languages = ff.parse_bake_languages(['russ', 'engl', 'ru18:russ', 'en18:engl'])
    assert languages.languages == ('russ', 'engl', 'ru18', 'en18')
    assert dict(languages.fallbacks) == {'ru18': 'russ', 'en18': 'engl'}

    for declarations in ([], ['russ', 'en18:'], ['russ', ':russ'], ['russ', 'en18:engl:extra'], ['russ', 'en18:engl'],
                         ['russ', 'engl:en18', 'en18'], ['russ', 'engl', 'en18:engl', 'en18:russ']):
        with pytest.raises(ff.FormatError):
            ff.parse_bake_languages(declarations)


def text(collection: str, key1: str, value: str) -> ff.TextEntry:
    return ff.TextEntry(collection, key1, text=value)


def texts_of(entries: list[ff.TextEntry]) -> dict[str, str]:
    return {entry.key1: entry.text for entry in entries}


def test_normalize_against_default_language():
    # FixPacksAddsMissingLanguagesAndNormalizesAgainstBase
    languages = ff.parse_bake_languages(['engl', 'russ', 'germ'])
    normalized = ff.normalize_language_packs(languages, {
        'engl': {'Dialogs': [text('Dialogs', '1', 'Hello'), text('Dialogs', '2', 'World')], 'Items': [text('Items', '10', 'Item')]},
        'russ': {'Dialogs': [text('Dialogs', '2', 'Mir'), text('Dialogs', '3', 'Extra')]},
        'span': {'Dialogs': [text('Dialogs', '1', 'Hola')]},
    })
    assert list(normalized) == ['engl', 'russ', 'germ']
    assert texts_of(normalized['russ']['Dialogs']) == {'1': 'Hello', '2': 'Mir'}
    assert texts_of(normalized['russ']['Items']) == {'10': 'Item'}
    assert texts_of(normalized['germ']['Dialogs']) == {'1': 'Hello', '2': 'World'}


def test_normalize_with_declared_fallbacks():
    # FixPacksInheritsMissingTextFromConfiguredLanguageParent, FixPacksBootstrapsDefaultLanguageWhenInputIsEmpty
    languages = ff.parse_bake_languages(['russ', 'engl', 'ru18:russ', 'en18:engl'])
    normalized = ff.normalize_language_packs(languages, {
        'russ': {'Dialogs': [text('Dialogs', '1', 'Базовая реплика'), text('Dialogs', '2', 'Базовый ответ')]},
        'engl': {'Dialogs': [text('Dialogs', '1', 'Base line'), text('Dialogs', '2', 'Base answer')]},
        'en18': {'Dialogs': [text('Dialogs', '2', 'Adult answer')]},
    })
    assert texts_of(normalized['en18']['Dialogs']) == {'1': 'Base line', '2': 'Adult answer'}
    assert texts_of(normalized['ru18']['Dialogs']) == {'1': 'Базовая реплика', '2': 'Базовый ответ'}

    empty = ff.normalize_language_packs(ff.parse_bake_languages(['engl', 'russ']), {})
    assert empty == {'engl': {}, 'russ': {}}


# ---------- metadata tags and migration rules: Source/Tools/MetadataBaker.cpp ----------

def test_metadata_tag_scanner():
    source = ('    ///@ Property Critter Server int32 QuestStep Mutable Persistent // trailing comment\n'
              'int x; ///@ Enum BodyType Men\n'
              '///@ MigrationRule Property Item Rename \\\n    OldName NewName\n'
              '///@ MigrationRule Proto Modifier Rename "Local knowledge" LocalKnowledge')
    tags = ff.iter_metadata_tags(source, 'Scripts/A.fos')
    assert [(tag.name, tag.tokens, tag.line) for tag in tags] == [
        ('Property', ('Critter', 'Server', 'int32', 'QuestStep', 'Mutable', 'Persistent'), 1),
        ('Enum', ('BodyType', 'Men'), 2),
        ('MigrationRule', ('Property', 'Item', 'Rename', 'OldName', 'NewName'), 3),
        ('MigrationRule', ('Proto', 'Modifier', 'Rename', 'Local knowledge', 'LocalKnowledge'), 5),
    ]

    with pytest.raises(ff.FormatError, match='empty tag'):
        ff.iter_metadata_tags('///@ // nothing\n')


@pytest.mark.parametrize(('line', 'expected'), [
    ('Property Item Rename Grid_ToMap Grid.ToMap', ('Property', 'Item', 'Rename', 'Grid_ToMap', 'Grid.ToMap')),
    ('Property Critter Remove ActionAnimAlive', ('Property', 'Critter', 'Remove', 'ActionAnimAlive', '')),
    ('Property Item Remove Component.Deleted', ('Property', 'Item', 'Remove', 'Component.Deleted', '')),
    ('Property Critter Transform QuestStage MigrationQuests::RewriteQuestStage',
     ('Property', 'Critter', 'Transform', 'QuestStage', 'MigrationQuests::RewriteQuestStage')),
    ('Property Critter Transform QuestStage GameMigrations.RewriteQuestStage',
     ('Property', 'Critter', 'Transform', 'QuestStage', 'GameMigrations.RewriteQuestStage')),
    ('Proto Item Transform OldVariant MyMigrations.Migrate', ('Proto', 'Item', 'Transform', 'OldVariant', 'MyMigrations.Migrate')),
    ('Enum QuestState Aborted Failed', ('Enum', 'QuestState', '', 'Aborted', 'Failed')),
    ('Version 0 0 87', ('Version', '0', '', '0', '87')),
])
def test_migration_rule_forms(line, expected):
    # Migration.fos and Migration.cs shapes; ParseMigrationRule merges dotted and qualified names
    rule = ff.parse_migration_rule(ff.iter_metadata_tags(f'///@ MigrationRule {line}\n')[0])
    assert (rule.kind, rule.owner, rule.action, rule.source, rule.replacement) == expected


@pytest.mark.parametrize(('line', 'message'), [
    ('Proto Item Rename Old', 'insufficient parameters'),
    ('Proto Item Remove Old New', 'too many rule arguments'),
    ('Proto Modifier Rename Local knowledge LocalKnowledge', 'too many rule arguments'),
    ('Proto Modifier Rename "Local knowledge" "New Name"', 'whitespace'),
    ('Proto Item Rename "Unclosed Old', 'malformed quoted'),
    ('Property Item Rename Old Ns::Func', 'too many rule arguments'),
    ('Property Critter Transform Value ::Func', 'insufficient parameters'),
    ('Proto Item Move Old New', 'unknown action'),
])
def test_migration_rule_rejections(line, message):
    with pytest.raises(ff.FormatError, match=message):
        ff.parse_migration_rule(ff.iter_metadata_tags(f'///@ MigrationRule {line}\n')[0])


def test_migration_rule_lookup_and_registration():
    # EngineMetadata::CheckMigrationRule follows chains; RegisterMigrationRule rejects repeats and cycles
    rules = ff.MigrationRules.from_tags(ff.iter_metadata_tags(
        '///@ MigrationRule Proto Item Rename A B\n///@ MigrationRule Proto Item Rename B C\n'
        '///@ MigrationRule Proto Item Remove Gone\n///@ MigrationRule Proto Critter Rename A Z\n'))
    assert rules.resolve('Proto', 'Item', 'A') == 'C'
    assert rules.resolve('Proto', 'Item', 'Gone') == ''
    assert rules.resolve('Proto', 'Item', 'C') is None
    assert rules.renamed('Proto', 'Critter', 'A') == 'Z'

    for text, message in (('Proto Item Rename A B\n///@ MigrationRule Proto Item Remove A', 'already added'),
                          ('Proto Item Rename A B\n///@ MigrationRule Proto Item Rename B A', 'cycle')):
        with pytest.raises(ff.FormatError, match=message):
            ff.MigrationRules.from_tags(ff.iter_metadata_tags(f'///@ MigrationRule {text}\n'))


# ---------- agreement with the Engine's generated format models and settings ----------

def test_defaults_match_engine_settings():
    settings_inc = (ENGINE_ROOT / 'Source' / 'Common' / 'Settings.inc').read_text(encoding='utf-8')
    for name, default in ff.ENGINE_SETTING_DEFAULTS.items():
        group, setting = name.split('.')
        line = next(line for line in settings_inc.splitlines() if line.startswith('SETTING(') and f', {group}, {setting}' in line)
        declared = line.split(f'{setting}', 1)[1].split(')', 1)[0].strip(', ').replace('"', '').replace(',', ' ')
        assert ff.split_list(declared.lower()) == ff.split_list(default.lower()), name


def test_defaults_match_generated_models():
    prototype_model = json.loads((ENGINE_ROOT / 'Docs' / 'generated' / 'prototype-format.json').read_text(encoding='utf-8'))
    text_model = json.loads((ENGINE_ROOT / 'Docs' / 'generated' / 'text-format.json').read_text(encoding='utf-8'))

    assert ff.split_list(ff.ENGINE_SETTING_DEFAULTS['Baking.ProtoFileExtensions']) == prototype_model['file_selection']['engine_defaults']
    assert prototype_model['file_selection']['nested_sections_skipped'] is True
    assert ff.split_list(ff.ENGINE_SETTING_DEFAULTS['Baking.ProtoTextPacks']) == text_model['setting_defaults']['Baking.ProtoTextPacks']
    assert ff.split_list(ff.ENGINE_SETTING_DEFAULTS['Baking.BakeLanguages']) == text_model['setting_defaults']['Baking.BakeLanguages']
    assert {entry['name'] for entry in prototype_model['entity_types']} == set(ff.DEFAULT_PROTO_TEXT_PACKS)


# ---------- command line ----------

def test_cli(capsys):
    assert ff.main(['protos', str(PROJECT / 'Golden.fomain'), '--name', 'Dagger']) == 0
    output = json.loads(capsys.readouterr().out)
    assert output['prototypes']['Item Dagger']['properties'] == {'Damage': '5'}

    assert ff.main(['protos', str(PROJECT / 'Golden.fomain'), '--name', 'ChildItem', '--text-rules', str(TEXT_RULES)]) == 0
    output = json.loads(capsys.readouterr().out)
    assert [(item['key2'], item['text']) for item in output['prototypes']['Item ChildItem']['texts']['russ']] == [
        ('Desc', 'Child item ru'), ('Name', 'Имя потомка')]
    assert output['issues'] == [] and len(output['warnings']) == 1

    assert ff.main(['config', str(PROJECT / 'Golden.fomain'), '--sub-config', 'Smoke', '--files']) == 0
    output = json.loads(capsys.readouterr().out)
    assert output['settings']['Custom.List'] == 'one two three'
    assert 'Items/Inherit.fopro' in next(pack for pack in output['resource_packs'] if pack['name'] == 'Protos')['files']

    assert ff.main(['text', str(PROJECT / 'Texts' / 'Dialogs.russ.fotxt')]) == 0
    assert json.loads(capsys.readouterr().out)['entries'][0]['text'] == 'Привет'

    assert ff.main(['text', str(PROJECT / 'Protos' / 'Lore.engl.fotxt')]) == 0
    assert [(item['key1'], item['key2'], item['key3'], item['key4']) for item in json.loads(capsys.readouterr().out)['entries']] == [
        ('Item', 'ChildItem', 'Lore', ''), ('Untyped', '', '', '')]

    assert ff.main(['config', str(PROJECT / 'Missing.fomain')]) == 2
    assert 'fo_formats:' in capsys.readouterr().err
