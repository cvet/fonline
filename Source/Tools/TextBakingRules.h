// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "ExcludedContent.h"
#include "TextPack.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(TextBakingRulesException);

class BakingContext;

// What a raw `.fotxt` entry is: an entry of the pack its file names, an own text of a prototype, or text to leave out
enum class RawTextKind : uint8_t
{
    PackText,
    ProtoText,
    Dropped,
};

// A prototype text names the prototype by type and name and the second and third key parts of its own text
struct RawTextBinding
{
    RawTextKind Kind {};
    string ProtoType {};
    string ProtoName {};
    string Key2 {};
    string Key3 {};
};

// The raw file an entry comes from: its pack, language and source path, and the context of the baker reading it,
// through which a binder reports a content finding with BakingContext::ReportDiagnostic
struct RawTextSource
{
    string_view Pack {};
    string_view Language {};
    string_view Path {};
    nptr<const BakingContext> Context {};
};

// One text pack about to be written; adult editions are already merged with their parent language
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

// Project rules of text baking shared by every baker of a resource pack: which raw entries are prototype texts and
// which written entries are left out; without them a raw entry stays in its pack and nothing is left out
class TextBakingRules final
{
public:
    TextBakingRules() = default;
    TextBakingRules(const TextBakingRules&) = delete;
    TextBakingRules(TextBakingRules&&) noexcept = delete;
    auto operator=(const TextBakingRules&) = delete;
    auto operator=(TextBakingRules&&) noexcept = delete;
    ~TextBakingRules() = default;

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
