// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "ResourceDefaults.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(TextPackException);

class FileSystem;

struct BakeLanguageConfig
{
    vector<string> Languages {};
    map<string, string> Fallbacks {};
};

// One entry of a raw `.fotxt` file: unused key parts are empty, the value is already unescaped; a pack entry has at
// most three parts, and a fourth is for a project text binder that reads the entry as a prototype text
struct FotxtEntry
{
    string Key1 {};
    string Key2 {};
    string Key3 {};
    string Key4 {};
    string Value {};
    int32_t Line {};
};

// Reads the source as a section-less ConfigFile; entries come in file order and repeated keys stay as separate
// variants; malformed input throws TextPackException
auto ParseFotxt(string_view source, string_view source_name) -> vector<FotxtEntry>;

// Hashed name that identifies a text-pack collection
// Name: Hashed text-pack collection name
///@ ExportValueType Layout = hstring-Name
using TextPackName = strong_type<hstring, struct TextPackName_, strong_type_bool_test_tag, strong_type_sortings_tag>;

// Hashed name that identifies a language in localized text resources
// Name: Hashed language identifier used to select localized text resources
///@ ExportValueType Layout = hstring-Name
using LanguageName = strong_type<hstring, struct LanguageName_, strong_type_bool_test_tag, strong_type_sortings_tag>;

// Text lookup key composed of a collection name and up to three hashed key components
// Collection: Text-pack collection in which the key is resolved
// Key1: Primary hashed lookup-key component
// Key2: Optional second hashed lookup-key component
// Key3: Optional third hashed lookup-key component
///@ ExportValueType Layout = TextPackName-Collection+hstring-Key1+hstring-Key2+hstring-Key3
struct TextPackKey
{
    constexpr TextPackKey() noexcept = default;
    constexpr explicit TextPackKey(hstring key1, hstring key2 = {}, hstring key3 = {}) noexcept :
        Key1 {key1},
        Key2 {key2},
        Key3 {key3}
    {
    }
    constexpr explicit TextPackKey(TextPackName collection, hstring key1, hstring key2 = {}, hstring key3 = {}) noexcept :
        Collection {collection},
        Key1 {key1},
        Key2 {key2},
        Key3 {key3}
    {
    }

    [[nodiscard]] constexpr explicit operator bool() const noexcept { return Collection && (Key1 || Key2 || Key3); }
    [[nodiscard]] constexpr auto operator==(const TextPackKey& other) const noexcept -> bool = default;
    [[nodiscard]] constexpr auto operator<(const TextPackKey& other) const noexcept -> bool { return std::tie(Collection, Key1, Key2, Key3) < std::tie(other.Collection, other.Key1, other.Key2, other.Key3); }

    static auto FromParts(hash_resolver& hashes, string_view collection, string_view key1, string_view key2 = {}, string_view key3 = {}) -> TextPackKey;
    static auto FromPack(hash_resolver& hashes, string_view collection, string_view key1, string_view key2 = {}, string_view key3 = {}) -> TextPackKey;
    static auto Parse(hash_resolver& hashes, string_view str, TextPackKey& result) -> bool;

    TextPackName Collection {};
    hstring Key1 {};
    hstring Key2 {};
    hstring Key3 {};
};
static_assert(std::is_standard_layout_v<TextPackKey>);

FO_END_NAMESPACE
template<>
class FO_NAMESPACE hashing::hash<FO_NAMESPACE TextPackKey>
{
public:
    using is_avalanching = void;

    auto operator()(const FO_NAMESPACE TextPackKey& v) const noexcept
    {
        const FO_NAMESPACE hstring::hash_t hashes[] {v.Collection.underlying_value().as_hash(), v.Key1.as_hash(), v.Key2.as_hash(), v.Key3.as_hash()};
        return FO_NAMESPACE hash_storage::default_hash(FO_NAMESPACE make_span(hashes));
    }
};
template<>
class std::formatter<FO_NAMESPACE TextPackKey> : public formatter<FO_NAMESPACE string_view>
{
public:
    template<typename FormatContext>
    auto format(const FO_NAMESPACE TextPackKey& value, FormatContext& ctx) const
    {
        string result {};
        std::format_to(std::back_inserter(result), "{{{}}}{{{}}}{{{}}}{{{}}}", value.Collection, value.Key1, value.Key2, value.Key3);
        return formatter<FO_NAMESPACE string_view>::format(result, ctx);
    }
};
FO_BEGIN_NAMESPACE

class TextPack final
{
public:
    explicit TextPack(ptr<hash_resolver> hashes);
    TextPack(const TextPack&) = default;
    TextPack(TextPack&&) noexcept = default;
    auto operator=(const TextPack&) -> TextPack& = default;
    auto operator=(TextPack&&) noexcept -> TextPack& = default;
    ~TextPack() = default;

    [[nodiscard]] auto GetText(TextPackKey key) const -> string_view;
    [[nodiscard]] auto GetText(TextPackKey key, size_t text_index) const -> string_view;
    [[nodiscard]] auto GetTextCount(TextPackKey key) const -> size_t;
    [[nodiscard]] auto IsTextPresent(TextPackKey key) const -> bool;
    [[nodiscard]] auto GetStr(TextPackKey key) const -> string_view;
    [[nodiscard]] auto GetStr(TextPackKey key, size_t text_index) const -> string_view;
    [[nodiscard]] auto GetStrCount(TextPackKey key) const -> size_t;
    [[nodiscard]] auto GetSize() const noexcept -> size_t;
    [[nodiscard]] auto CheckIntersections(TextPack& other) -> bool;
    [[nodiscard]] auto GetBinaryData() -> vector<uint8_t>;

    auto LoadFromBinaryData(const_span<uint8_t> data, string_view collection = {}) -> bool;
    void LoadFromFotxt(string_view source, string_view collection, string_view source_name);
    void LoadFromFotxtEntries(vector<FotxtEntry> entries, string_view collection, string_view source_name);
    void LoadFromMap(const map<string, string>& kv, string_view collection = {});
    void LoadFromResources(FileSystem& resources, string_view language = {}, string_view extension = ResourceExtensions::FotxtBin);
    void AddStr(TextPackKey key, string_view str);
    void AddStr(TextPackKey key, string&& str);
    void EraseStr(TextPackKey key);
    // Removes every variant the predicate accepts and returns how many it removed
    auto EraseIf(const function<bool(TextPackKey, string_view)>& predicate) -> size_t;
    void Merge(const TextPack& other);
    void FixStr(TextPack& base_pack);
    void Clear();

    static auto ParseBakeLanguages(const_span<string> declarations) -> BakeLanguageConfig;
    static auto GetFallbackLanguage(const BakeLanguageConfig& bake_languages, string_view language) -> string_view;
    static void FixPacks(const BakeLanguageConfig& bake_languages, vector<pair<string, map<string, TextPack>>>& lang_packs);

    friend struct TextPackKey;

private:
    auto MakeKeyPart(string_view value) -> hstring;
    void WriteKeyPart(data_writer& writer, hstring part) const;
    auto ReadKeyPart(data_reader& reader) -> hstring;
    void AppendBinaryData(const_span<uint8_t> data, string_view collection);
    void EnsureSorted();
    auto SortedEntries() const -> const_span<pair<TextPackKey, string>>;
    auto FindEntries(TextPackKey key) const -> const_span<pair<TextPackKey, string>>;
    auto EqualRange(TextPackKey key) const -> pair<size_t, size_t>;

    ptr<hash_resolver> _hashResolver;
    // Kept in key order so serialization and iteration match what the node tree produced, but as one block:
    // a lookup is a binary search over contiguous memory rather than two walks down a tree of separate nodes
    vector<pair<TextPackKey, string>> _strData {};
    bool _strDataSorted {true};
    string _emptyStr {};
    mutable random_generator _randomGenerator {};
};

FO_END_NAMESPACE
