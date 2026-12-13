// FOnline Engine
// SPDX-License-Identifier: MIT

#include "TextBakingRules.h"

FO_BEGIN_NAMESPACE

auto TextBakingRules::BindRawText(const FotxtEntry& entry, const RawTextSource& source) const -> RawTextBinding
{
    if (!_rawTextBinder) {
        return RawTextBinding {.Kind = RawTextKind::PackText};
    }

    RawTextBinding binding {_rawTextBinder(entry, source)};

    if (binding.Kind == RawTextKind::ProtoText && (binding.ProtoType.empty() || binding.ProtoName.empty())) {
        throw TextBakingRulesException("Raw text binder bound an entry to a prototype without type or name", source.Path, entry.Line, binding.ProtoType, binding.ProtoName);
    }

    return binding;
}

void TextBakingRules::SetRawTextBinder(RawTextBinder binder)
{
    if (!binder) {
        throw TextBakingRulesException("Raw text binder is empty");
    }
    if (_rawTextBinder) {
        throw TextBakingRulesException("Raw text binder is already set");
    }

    _rawTextBinder = std::move(binder);
}

void TextBakingRules::AddTextFilter(string_view name, TextFilter filter)
{
    if (!filter) {
        throw TextBakingRulesException("Text filter is empty", name);
    }
    if (std::ranges::any_of(_textFilters, [name](const auto& named_filter) { return named_filter.first == name; })) {
        throw TextBakingRulesException("Text filter is already added", name);
    }

    _textFilters.emplace_back(string(name), std::move(filter));
}

auto TextBakingRules::FilterTextPack(TextPack& pack, const TextPackOutput& output) const -> vector<pair<string, size_t>>
{
    FO_TRACE_ZONE(Baking);

    vector<pair<string, size_t>> dropped {};

    for (const auto& [name, filter] : _textFilters) {
        size_t count {pack.EraseIf([&](TextPackKey key, string_view text) { return !filter(output, key, text); })};
        dropped.emplace_back(name, count);
    }

    return dropped;
}

FO_END_NAMESPACE
