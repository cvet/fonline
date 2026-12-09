// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ExcludedContent.h"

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

auto EraseExcludedOwnerTexts(TextPack& pack, const ExcludedContent& content) -> size_t
{
    FO_TRACE_ZONE(Baking);

    set<string_view> excluded_names {};

    for (const auto& excluded_proto : content.Protos) {
        excluded_names.emplace(excluded_proto.first.second);
    }

    if (excluded_names.empty()) {
        return 0;
    }

    return pack.EraseIf([&excluded_names](TextPackKey key, string_view text) {
        ignore_unused(text);
        return excluded_names.contains(key.Key1.as_str());
    });
}

FO_END_NAMESPACE
