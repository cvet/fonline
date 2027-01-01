// FOnline Engine
// SPDX-License-Identifier: MIT

#include "TextPack.h"

#include "AnyData.h"
#include "ConfigFile.h"
#include "FileSystem.h"

FO_BEGIN_NAMESPACE

static auto ExtractBraceToken(string_view line, size_t& offset, string& token) -> bool
{
    auto first {line.find('{', offset)};

    if (first == string_view::npos) {
        return false;
    }

    auto last {line.find('}', first)};

    if (last == string_view::npos) {
        return false;
    }

    token = line.substr(first + 1, last - first - 1);
    offset = last + 1;
    return true;
}

// Index of the first unescaped quote after the opening one at index 0
static auto FindClosingQuote(string_view quoted) -> size_t
{
    bool escaped {false};

    for (size_t i {1}; i < quoted.size(); i++) {
        if (escaped) {
            escaped = false;
        }
        else if (quoted[i] == '\\') {
            escaped = true;
        }
        else if (quoted[i] == '"') {
            return i;
        }
    }

    return string_view::npos;
}

auto TextPackKey::FromParts(hash_resolver& hashes, string_view collection, string_view key1, string_view key2, string_view key3) -> TextPackKey
{
    hstring hcollection {hashes.to_hashed_string(collection)};
    hstring hkey1 {hashes.to_hashed_string(key1)};
    hstring hkey2 {hashes.to_hashed_string(key2)};
    hstring hkey3 {hashes.to_hashed_string(key3)};
    return TextPackKey {TextPackName {hcollection}, hkey1, hkey2, hkey3};
}

auto TextPackKey::FromPack(hash_resolver& hashes, string_view collection, string_view key1, string_view key2, string_view key3) -> TextPackKey
{
    return FromParts(hashes, collection, key1, key2, key3);
}

auto TextPackKey::Parse(hash_resolver& hashes, string_view str, TextPackKey& result) -> bool
{
    size_t offset {0};
    string tokens[4] {};

    for (auto& token : tokens) {
        if (!ExtractBraceToken(str, offset, token)) {
            return false;
        }
    }

    result = FromParts(hashes, tokens[0], tokens[1], tokens[2], tokens[3]);
    return true;
}

TextPack::TextPack(ptr<hash_resolver> hashes) :
    _hashResolver {hashes}
{
}

auto TextPack::GetText(TextPackKey key) const -> string_view
{
    return GetStr(key);
}

auto TextPack::GetText(TextPackKey key, size_t text_index) const -> string_view
{
    return GetStr(key, text_index);
}

auto TextPack::GetTextCount(TextPackKey key) const -> size_t
{
    return GetStrCount(key);
}

auto TextPack::IsTextPresent(TextPackKey key) const -> bool
{
    return GetTextCount(key) != 0;
}

auto TextPack::GetStr(TextPackKey key) const -> string_view
{
    const_span<pair<TextPackKey, string>> entries {FindEntries(key)};

    if (entries.empty()) {
        return _emptyStr;
    }

    if (entries.size() == 1) {
        return entries.front().second;
    }

    // A pack is shared by all threads, so each of them draws from a generator of its own
    static thread_local random_generator variant_generator {};

    return entries[variant_generator.next_below(numeric_cast<uint32_t>(entries.size()))].second;
}

auto TextPack::GetStr(TextPackKey key, size_t text_index) const -> string_view
{
    const_span<pair<TextPackKey, string>> entries {FindEntries(key)};

    if (text_index >= entries.size()) {
        return _emptyStr;
    }

    return entries[text_index].second;
}

auto TextPack::GetStrCount(TextPackKey key) const -> size_t
{
    return FindEntries(key).size();
}

auto TextPack::GetSize() const noexcept -> size_t
{
    return _strData.size();
}

auto TextPack::CheckIntersections(TextPack& other) -> bool
{
    FO_TRACE_ZONE(Core);

    bool result {false};

    EnsureSorted();
    other.EnsureSorted();

    for (auto&& [key, value] : SortedEntries()) {
        const_span<pair<TextPackKey, string>> other_entries {other.FindEntries(key)};

        if (!other_entries.empty()) {
            logging::write("Intersection of key {} (count {}) value 1 '{}', value 2 '{}'", key, other_entries.size(), value, other_entries.front().second);
            result = true;
        }
    }

    return result;
}

auto TextPack::GetBinaryData() -> vector<uint8_t>
{
    FO_TRACE_ZONE(Core);

    vector<uint8_t> data {};
    data_writer writer {data_writer {data}};

    EnsureSorted();

    const_span<pair<TextPackKey, string>> entries {SortedEntries()};

    writer.write<uint32_t>(numeric_cast<uint32_t>(entries.size()));

    for (auto&& [key, str] : entries) {
        WriteKeyPart(writer, key.Collection.underlying_value());
        WriteKeyPart(writer, key.Key1);
        WriteKeyPart(writer, key.Key2);
        WriteKeyPart(writer, key.Key3);
        writer.write<uint32_t>(numeric_cast<uint32_t>(str.length()));
        writer.write_string_bytes(str);
    }

    return data;
}

auto TextPack::LoadFromBinaryData(const_span<uint8_t> data, string_view collection) -> bool
{
    FO_TRACE_ZONE(Core);

    AppendBinaryData(data, collection);
    EnsureSorted();
    return true;
}

void TextPack::AppendBinaryData(const_span<uint8_t> data, string_view collection)
{
    FO_TRACE_ZONE(Core);

    data_reader reader {data_reader {data}};
    auto collection_key {TextPackName {MakeKeyPart(collection)}};

    auto count {reader.read<uint32_t>()};

    // Each entry has four key-part lengths and one value length, even when all strings are empty
    reader.verify_payload_count(count, 5 * sizeof(uint32_t));
    size_t required_size {_strData.size() + count};

    if (_strData.capacity() < required_size) {
        _strData.reserve(std::max(required_size, std::min(_strData.capacity() * 2, _strData.max_size())));
    }

    for (uint32_t i {0}; i < count; i++) {
        TextPackKey key {};

        key.Collection = TextPackName {ReadKeyPart(reader)};
        key.Key1 = ReadKeyPart(reader);
        key.Key2 = ReadKeyPart(reader);
        key.Key3 = ReadKeyPart(reader);

        if (!key.Collection && collection_key) {
            key.Collection = collection_key;
        }

        string str {reader.read_string()};
        AddStr(key, std::move(str));
    }
}

void TextPack::LoadFromFotxtEntries(vector<FotxtEntry> entries, string_view source_name)
{
    FO_TRACE_ZONE(Core);

    // A pack holds one language; a fourth part is left for a project text binder, so a pack entry that kept one was not bound
    for (const auto& entry : entries) {
        if (entry.Language != entries.front().Language) {
            throw TextPackException("Text pack entries belong to several languages", source_name, entry.Line, entries.front().Language, entry.Language);
        }
        if (!entry.Key4.empty()) {
            throw TextPackException("Text entry key has more than three parts", source_name, entry.Line, entry.Key1);
        }
    }

    for (auto& entry : entries) {
        AddStr(TextPackKey::FromParts(*_hashResolver, entry.Collection, entry.Key1, entry.Key2, entry.Key3), std::move(entry.Value));
    }

    EnsureSorted();
}

void TextPack::LoadFromMap(const map<string, string>& kv, string_view collection)
{
    FO_TRACE_ZONE(Core);

    for (auto&& [key, value] : kv) {
        TextPackKey text_key {};

        if (strvex(key).starts_with('{')) {
            if (TextPackKey::Parse(*_hashResolver, key, text_key)) {
                AddStr(text_key, value);
            }
        }
        else {
            if (!collection.empty() && !key.empty()) {
                AddStr(TextPackKey::FromParts(*_hashResolver, collection, key), value);
            }
        }
    }

    EnsureSorted();
}

void TextPack::LoadFromResources(FileSystem& resources, string_view language, string_view extension)
{
    FO_TRACE_ZONE(Core);

    auto text_files {resources.FilterFiles(extension)};

    for (const auto& text_file_header : text_files) {
        auto text_file {File::Load(text_file_header)};
        string_view file_name {text_file.GetNameNoExt()};

        auto name_triplet {strvex(file_name).split('.')};
        FO_VERIFY_AND_THROW(name_triplet.size() == 3, "Baked text filename must contain pack prefix, text pack name and language suffix", text_file_header.GetPath(), file_name, name_triplet.size());
        const auto& pack_name_str {name_triplet[1]};
        const auto& lang_name {name_triplet[2]};
        FO_VERIFY_AND_THROW(!pack_name_str.empty(), "Baked text filename has an empty text pack name segment", text_file_header.GetPath(), file_name);
        FO_VERIFY_AND_THROW(!lang_name.empty(), "Baked text filename has an empty language segment", text_file_header.GetPath(), file_name);

        if (!language.empty() && lang_name != language) {
            continue;
        }

        AppendBinaryData(text_file.GetData(), pack_name_str);
    }

    EnsureSorted();
}

void TextPack::AddStr(TextPackKey key, string_view str)
{
    _strDataSorted = _strDataSorted && (_strData.empty() || !(key < _strData.back().first));
    _strData.emplace_back(key, string(str));
}

void TextPack::AddStr(TextPackKey key, string&& str)
{
    _strDataSorted = _strDataSorted && (_strData.empty() || !(key < _strData.back().first));
    _strData.emplace_back(key, std::move(str));
}

void TextPack::EraseStr(TextPackKey key)
{
    pair<size_t, size_t> range {EqualRange(key)};

    _strData.erase(_strData.begin() + static_cast<ptrdiff_t>(range.first), _strData.begin() + static_cast<ptrdiff_t>(range.second));
}

auto TextPack::EraseIf(const function<bool(TextPackKey, string_view)>& predicate) -> size_t
{
    FO_TRACE_ZONE(Core);

    // Every predicate call and the allocation come before the first move, so a throw leaves the pack unchanged
    vector<bool> erased {};
    erased.reserve(_strData.size());

    for (const auto& [key, text] : _strData) {
        erased.emplace_back(predicate(key, text));
    }

    size_t erased_count {numeric_cast<size_t>(std::ranges::count(erased, true))};

    if (erased_count == 0) {
        return 0;
    }

    vector<pair<TextPackKey, string>> kept {};
    kept.reserve(_strData.size() - erased_count);

    for (size_t i {}; i < _strData.size(); i++) {
        if (!erased[i]) {
            kept.emplace_back(std::move(_strData[i]));
        }
    }

    _strData = std::move(kept);
    return erased_count;
}

void TextPack::Merge(const TextPack& other)
{
    FO_TRACE_ZONE(Core);

    for (auto&& [key, value] : other._strData) {
        AddStr(key, value);
    }

    EnsureSorted();
}

void TextPack::FixStr(TextPack& base_pack)
{
    FO_TRACE_ZONE(Core);

    EnsureSorted();
    base_pack.EnsureSorted();

    // The base pack is in key order, so its several strings under one key arrive adjacently and only the
    // first of them is taken, which is what the node tree did when its own insert was visible to the next check
    vector<pair<TextPackKey, string>> missing {};
    TextPackKey last_key {};

    for (auto&& [key, value] : base_pack.SortedEntries()) {
        if (key == last_key) {
            continue;
        }

        last_key = key;

        if (FindEntries(key).empty()) {
            missing.emplace_back(key, value);
        }
    }

    for (auto&& [key, value] : missing) {
        AddStr(key, std::move(value));
    }

    EnsureSorted();

    // Remove keys that are not in the base pack
    (void)std::erase_if(_strData, [&base_pack](const pair<TextPackKey, string>& entry) { return base_pack.FindEntries(entry.first).empty(); });
}

void TextPack::Clear()
{
    _strData.clear();
    _strDataSorted = true;
}

// Every path that adds entries ends here, so restoring the key order is a mutation and never happens on a
// read — several threads resolve text from one pack at once. Stable, so strings under one key keep their order
void TextPack::EnsureSorted()
{
    if (!_strDataSorted) {
        std::stable_sort(_strData.begin(), _strData.end(), [](const pair<TextPackKey, string>& left, const pair<TextPackKey, string>& right) { return left.first < right.first; });
        _strDataSorted = true;
    }
}

// The single read entry point, so a pack reaching a reader out of order is caught here rather than answering
// a lookup from a binary search over unsorted data
auto TextPack::SortedEntries() const -> const_span<pair<TextPackKey, string>>
{
    FO_VERIFY_AND_THROW(_strDataSorted, "Text pack must be sorted before it is read", _strData.size());

    return {_strData.data(), _strData.size()};
}

auto TextPack::FindEntries(TextPackKey key) const -> const_span<pair<TextPackKey, string>>
{
    pair<size_t, size_t> range {EqualRange(key)};

    return {_strData.data() + range.first, range.second - range.first};
}

// One binary search, then a walk over the duplicates, of which a key has one or two
auto TextPack::EqualRange(TextPackKey key) const -> pair<size_t, size_t>
{
    const_span<pair<TextPackKey, string>> entries {SortedEntries()};

    auto first {std::lower_bound(entries.begin(), entries.end(), key, [](const pair<TextPackKey, string>& entry, const TextPackKey& probe) { return entry.first < probe; })};
    auto last {first};

    while (last != entries.end() && last->first == key) {
        ++last;
    }

    return {static_cast<size_t>(first - entries.begin()), static_cast<size_t>(last - entries.begin())};
}

auto TextPack::ParseBakeLanguages(const_span<string> declarations) -> BakeLanguageConfig
{
    FO_TRACE_ZONE(Core);

    FO_VERIFY_AND_THROW(!declarations.empty(), "Common.Languages must contain at least one language declaration");

    BakeLanguageConfig result {};

    for (const string& declaration : declarations) {
        size_t separator {declaration.find(':')};
        bool has_fallback {separator != string::npos};
        FO_VERIFY_AND_THROW(!declaration.empty() && (!has_fallback || (separator != 0 && separator + 1 < declaration.size() && declaration.find(':', separator + 1) == string::npos)), "Bake language declaration must use language or language:parent format", declaration);

        string language {has_fallback ? declaration.substr(0, separator) : declaration};
        FO_VERIFY_AND_THROW(std::ranges::find(result.Languages, language) == result.Languages.end(), "Bake language is declared more than once", language);

        if (has_fallback) {
            string parent_language {declaration.substr(separator + 1)};
            FO_VERIFY_AND_THROW(std::ranges::find(result.Languages, parent_language) != result.Languages.end(), "Bake language fallback parent must be declared before its child", language, parent_language);
            result.Fallbacks.emplace(language, parent_language);
        }

        result.Languages.emplace_back(language);
    }

    return result;
}

auto TextPack::GetFallbackLanguage(const BakeLanguageConfig& bake_languages, string_view language) -> string_view
{
    bool is_declared {std::ranges::find(bake_languages.Languages, language) != bake_languages.Languages.end()};
    FO_VERIFY_AND_THROW(is_declared, "Fallback is requested for a language absent from Common.Languages", language);

    // The base language ends every fallback chain
    if (language == bake_languages.Languages.front()) {
        return {};
    }

    auto fallback_it {bake_languages.Fallbacks.find(string(language))};
    return fallback_it != bake_languages.Fallbacks.end() ? string_view {fallback_it->second} : string_view {bake_languages.Languages.front()};
}

void TextPack::FixPacks(const BakeLanguageConfig& bake_languages, vector<pair<string, map<string, TextPack>>>& lang_packs)
{
    FO_TRACE_ZONE(Core);

    FO_VERIFY_AND_THROW(!bake_languages.Languages.empty(), "Text pack normalization cannot choose a base language because Common.Languages is empty", lang_packs.size());

    // Add default language
    if (lang_packs.empty() || lang_packs.front().first != bake_languages.Languages.front()) {
        lang_packs.emplace(lang_packs.begin(), bake_languages.Languages.front(), map<string, TextPack>());
    }

    // Add missed languages
    for (const auto& lang : bake_languages.Languages) {
        if (std::ranges::find_if(lang_packs, [&](auto&& l) { return l.first == lang; }) == lang_packs.end()) {
            lang_packs.emplace_back(lang, map<string, TextPack>());
        }
    }

    // Remove unsupported languages
    for (auto it {lang_packs.begin()}; it != lang_packs.end();) {
        if (std::ranges::find_if(bake_languages.Languages, [&](auto&& l) { return l == it->first; }) == bake_languages.Languages.end()) {
            it = lang_packs.erase(it);
        }
        else {
            ++it;
        }
    }

    // Normalize language packs
    auto find_language_pack {[&](string_view language) -> ptr<map<string, TextPack>> {
        auto lang_it {std::ranges::find_if(lang_packs, [&](const auto& lang_pack) { return lang_pack.first == language; })};
        FO_VERIFY_AND_THROW(lang_it != lang_packs.end(), "Bake language pack is missing during normalization", language);
        return make_ptr(&lang_it->second);
    }};

    for (size_t i {1}; i < bake_languages.Languages.size(); i++) {
        const string& language {bake_languages.Languages[i]};
        string_view fallback_language {GetFallbackLanguage(bake_languages, language)};
        auto fallback_lang_pack {find_language_pack(fallback_language)};
        auto lang_pack {find_language_pack(language)};

        // Remove packs that are not in the base language pack
        for (auto it {lang_pack->begin()}; it != lang_pack->end();) {
            if (fallback_lang_pack->count(it->first) == 0) {
                it = lang_pack->erase(it);
            }
            else {
                ++it;
            }
        }

        // Add packs that are in the base language pack but not in this pack
        for (auto&& [pack_name, text_pack] : *fallback_lang_pack) {
            if (lang_pack->count(pack_name) == 0) {
                lang_pack->emplace(pack_name, text_pack);
            }
        }

        FO_VERIFY_AND_THROW(lang_pack->size() == fallback_lang_pack->size(), "Normalized language pack set does not match the fallback language pack set", language, fallback_language, lang_pack->size(), fallback_lang_pack->size());

        // Normalize texts to the base language
        for (auto&& [pack_name, text_pack] : *lang_pack) {
            auto it {fallback_lang_pack->find(pack_name)};
            FO_VERIFY_AND_THROW(it != fallback_lang_pack->end(), "Lookup failed in fallback lang pack");
            text_pack.FixStr(it->second);
        }
    }
}

auto TextPack::MakeKeyPart(string_view value) -> hstring
{
    return !value.empty() ? _hashResolver->to_hashed_string(value) : hstring {};
}

void TextPack::WriteKeyPart(data_writer& writer, hstring part) const
{
    string_view str {part.as_str()};
    writer.write<uint32_t>(numeric_cast<uint32_t>(str.length()));

    if (!str.empty()) {
        writer.write_string_bytes(str);
    }
}

auto TextPack::ReadKeyPart(data_reader& reader) -> hstring
{
    uint32_t str_len {reader.read<uint32_t>()};
    return MakeKeyPart(reader.read_string_view(str_len));
}

auto ParseFotxt(string_view source, string_view source_name) -> vector<FotxtEntry>
{
    FO_TRACE_ZONE(Core);

    if (source.starts_with("\xEF\xBB\xBF")) {
        source.remove_prefix(3);
    }

    // The ordinary config syntax; repeated keys are text variants, so entries come in file order, not from the key maps
    ConfigFile config {string(source), ConfigFileOption::CollectEntries};
    const vector<ConfigFileEntry>& config_entries {config.GetEntries()};
    vector<FotxtEntry> entries {};
    entries.reserve(config_entries.size());

    for (const ConfigFileEntry& config_entry : config_entries) {
        // Names the cause for a file not yet converted from the brace syntax; a malformed entry keeps its whole line as the value
        FO_TEMPORARY_COMPAT(FotxtBraceSyntax, "2027-03-31");
        if (config_entry.Key.starts_with('{') || (config_entry.Kind == ConfigFileEntryKind::Malformed && config_entry.Value.starts_with('{'))) {
            throw TextPackException("Text entry uses the removed brace syntax, write it as 'Key1 Key2 Key3 = \"Text\"'", source_name, config_entry.Line);
        }

        if (config_entry.Kind == ConfigFileEntryKind::Malformed) {
            throw TextPackException("Text entry is not a 'Key1 Key2 Key3 = \"Text\"' line", source_name, config_entry.Line);
        }
        if (config_entry.Kind == ConfigFileEntryKind::AppendValue) {
            throw TextPackException("Text entry appends with '+=', write the whole text in one entry", source_name, config_entry.Line);
        }

        // The section parts prefix the entry key: the complete key is `Collection Language Key1 [Key2 [Key3 [Key4]]]`
        vector<string_view> key_parts {strvex(config_entry.Section).split(' ')};

        for (string_view part : strvex(config_entry.Key).split(' ')) {
            key_parts.emplace_back(part);
        }

        for (string_view part : key_parts) {
            if (part.find_first_of("\"\t") != string_view::npos) {
                throw TextPackException("Text entry key part contains a quote or tab", source_name, config_entry.Line, part);
            }
        }

        if (key_parts.size() < 3) {
            throw TextPackException("Text entry key must name a collection, a language and a key", source_name, config_entry.Line, config_entry.Section, config_entry.Key);
        }
        if (key_parts.size() > 6) {
            throw TextPackException("Text entry key has more than four parts after its collection and language", source_name, config_entry.Line, key_parts.size() - 2);
        }

        string_view raw_value {config_entry.Value};

        if (raw_value.starts_with('"')) {
            size_t closing_quote {FindClosingQuote(raw_value)};

            if (closing_quote == string_view::npos) {
                throw TextPackException("Quoted text value is not closed, a line break inside a text is written as \\n", source_name, config_entry.Line);
            }
            if (closing_quote != raw_value.size() - 1) {
                throw TextPackException("Unexpected characters after the closing quote of a text value", source_name, config_entry.Line, raw_value.substr(closing_quote + 1));
            }
        }
        else {
            size_t last_regular {raw_value.find_last_not_of('\\')};
            size_t trailing_backslashes {last_regular == string_view::npos ? raw_value.size() : raw_value.size() - last_regular - 1};

            if (trailing_backslashes % 2 != 0) {
                throw TextPackException("Unquoted text value ends with an unfinished escape sequence", source_name, config_entry.Line);
            }
        }

        FotxtEntry entry {};
        entry.Collection = key_parts[0];
        entry.Language = key_parts[1];
        entry.Key1 = key_parts[2];
        entry.Key2 = key_parts.size() > 3 ? key_parts[3] : string_view {};
        entry.Key3 = key_parts.size() > 4 ? key_parts[4] : string_view {};
        entry.Key4 = key_parts.size() > 5 ? key_parts[5] : string_view {};
        entry.Value = StringEscaping::DecodeString(raw_value);
        entry.Line = config_entry.Line;
        entries.emplace_back(std::move(entry));
    }

    return entries;
}

FO_END_NAMESPACE
