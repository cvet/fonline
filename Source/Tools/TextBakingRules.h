// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "FileSystem.h"
#include "TextPack.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(TextBakingRulesException);

// Content the profile leaves out of the bake (Baking.ExcludeContent) across every resource pack: the prototypes its
// files declare by type and name, and the files themselves, each with its pack-qualified source path
struct ExcludedContent
{
    map<pair<string, string>, string> Protos {};
    map<string, string> Files {};
    uint64_t MaxWriteTime {};
};

// Adds the excluded files of one pack; a prototype file names its prototypes by `[Proto<Type>]` or fixed-type sections
void CollectExcludedContent(ExcludedContent& content, string_view pack_name, const_span<FileHeader> files, const_span<string> proto_extensions);
[[nodiscard]] auto IsProtoExcluded(const ExcludedContent& content, string_view type_name, string_view proto_name) -> bool;

// What a raw `.fotxt` entry is: an entry of the pack its file names, a text of a prototype, or text to leave out
enum class RawTextKind : uint8_t
{
    PackText,
    ProtoText,
    Dropped,
};

// A prototype text names the prototype by type and name and keeps the second and third key parts of its own text
struct RawTextBinding
{
    RawTextKind Kind {};
    string ProtoType {};
    string ProtoName {};
    string Key2 {};
    string Key3 {};
};

// The raw file an entry comes from and the excluded content of the bake
struct RawTextSource
{
    string_view Pack {};
    string_view Language {};
    string_view Path {};
    nptr<const ExcludedContent> Excluded {};
};

// One text pack about to be written; the language pack is complete, adult editions already merged with their parent
struct TextPackOutput
{
    string_view Collection {};
    string_view Language {};
    bool ServerOnly {};
    nptr<const ExcludedContent> Excluded {};
};

using RawTextBinder = function<RawTextBinding(const FotxtEntry& entry, const RawTextSource& source)>;

// False leaves the entry out of the written pack
using TextFilter = function<bool(const TextPackOutput& output, TextPackKey key, string_view text)>;

// Project rules of text baking shared by every baker of a resource pack: the engine knows no key convention of its own,
// so a raw entry is an entry of its pack until a binder says otherwise, and filters only leave entries out
class TextBakingRules final
{
public:
    TextBakingRules() = default;
    TextBakingRules(const TextBakingRules&) = delete;
    TextBakingRules(TextBakingRules&&) noexcept = delete;
    auto operator=(const TextBakingRules&) = delete;
    auto operator=(TextBakingRules&&) noexcept = delete;
    ~TextBakingRules() = default;

    [[nodiscard]] auto HasRules() const noexcept -> bool { return !!_rawTextBinder || !_textFilters.empty(); }
    [[nodiscard]] auto BindRawText(const FotxtEntry& entry, const RawTextSource& source) const -> RawTextBinding;

    void SetRawTextBinder(RawTextBinder binder);
    void AddTextFilter(string_view name, TextFilter filter);

    // Leaves out every entry a filter rejects and returns how many each filter took, by filter name
    auto FilterTextPack(TextPack& pack, const TextPackOutput& output) const -> vector<pair<string, size_t>>;

private:
    RawTextBinder _rawTextBinder {};
    vector<pair<string, TextFilter>> _textFilters {};
};

FO_END_NAMESPACE
