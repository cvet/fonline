// FOnline Engine
// SPDX-License-Identifier: MIT

#include "TextBakingRules.h"

#include "ConfigFile.h"

FO_BEGIN_NAMESPACE

void CollectExcludedContent(ExcludedContent& content, string_view pack_name, const_span<FileHeader> files, const_span<string> proto_extensions)
{
    FO_TRACE_ZONE(Baking);

    for (const FileHeader& header : files) {
        string source_path {strex(pack_name).combine_path(header.GetPath()).str()};
        content.Files.emplace(string(header.GetNameNoExt()), source_path);
        content.MaxWriteTime = std::max(content.MaxWriteTime, header.GetWriteTime());

        string extension {strex(header.GetPath()).get_file_extension().str()};

        if (std::ranges::find(proto_extensions, extension) == proto_extensions.end()) {
            continue;
        }

        File file {File::Load(header)};
        ConfigFile protos {file.GetStr(), ConfigFileOption::SkipNestedSections};

        for (const auto& [section_name, section_kv] : *protos.GetSections()) {
            if (section_name.empty()) {
                continue;
            }

            string_view section {section_name};
            string type_name {section.starts_with("Proto") && section.length() > "Proto"_len ? string(section.substr("Proto"_len)) : string(section)};
            auto name_it {section_kv.find("$Name")};
            string proto_name {name_it != section_kv.end() ? string(name_it->second) : string(file.GetNameNoExt())};
            content.Protos.emplace(pair {std::move(type_name), std::move(proto_name)}, source_path);
        }
    }
}

auto IsProtoExcluded(const ExcludedContent& content, string_view type_name, string_view proto_name) -> bool
{
    return content.Protos.contains(pair {string(type_name), string(proto_name)});
}

auto TextBakingRules::BindRawText(const FotxtEntry& entry, const RawTextSource& source) const -> RawTextBinding
{
    if (!_rawTextBinder) {
        return RawTextBinding {.Kind = RawTextKind::PackText};
    }

    return _rawTextBinder(entry, source);
}

void TextBakingRules::SetRawTextBinder(RawTextBinder binder)
{
    if (_rawTextBinder) {
        throw TextBakingRulesException("Raw text binder is already set");
    }

    _rawTextBinder = std::move(binder);
}

void TextBakingRules::AddTextFilter(string_view name, TextFilter filter)
{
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
