// FOnline Engine
// SPDX-License-Identifier: MIT

#include "TextBaker.h"

#include "ConfigFile.h"
#include "ProtoTextBaker.h"
#include "ResourceDefaults.h"
#include "TextPack.h"

FO_BEGIN_NAMESPACE

TextBaker::TextBaker(shared_ptr<BakingContext> ctx) :
    BaseBaker(std::move(ctx), NAME)
{
    if (_context->GetSettings()->Baking.BakeLanguages.empty()) {
        throw TextBakerException("No bake languages specified");
    }
}

TextBaker::~TextBaker()
{
}

void TextBaker::BakeFiles(const FileCollection& files, string_view target_path) const
{
    FO_TRACE_ZONE(Baking);

    if (!target_path.empty() && !strex(target_path).get_file_extension().starts_with(ResourceExtensions::Fotxt)) {
        return;
    }

    BakeLanguageConfig bake_languages {TextPack::ParseBakeLanguages(_context->GetSettings()->Baking.BakeLanguages)};
    const TextBakingRules& text_rules {_context->GetTextRules()};
    bool proto_texts_delegated {_context->IsBakerRequested(ProtoTextBaker::NAME)};
    set<string> delegated_packs {};

    if (proto_texts_delegated) {
        for (const auto& type_pack : ProtoTextBaker::ParseTextPacks(_context->GetSettings()->Baking.ProtoTextPacks)) {
            delegated_packs.emplace(type_pack.second);
        }
    }

    auto is_delegated_pack {[&](const string& text_pack_name) { return delegated_packs.contains(text_pack_name); }};
    uint64_t excluded_write_time {_context->GetExcludedContentWriteTime()};

    // Collect files
    vector<File> filtered_files {};
    set<string> filtered_paths {};
    set<string> packs_to_complete {};

    for (const auto& file_header : files) {
        string ext {static_cast<string&&>(strex(file_header.GetPath()).get_file_extension())};

        if (ext != ResourceExtensions::Fotxt) {
            continue;
        }

        auto name_pair {strex(file_header.GetNameNoExt()).split('.')};
        FO_VERIFY_AND_THROW(name_pair.size() == 2, "Text filename must contain pack name and language suffix", file_header.GetPath(), file_header.GetNameNoExt(), name_pair.size());
        const auto& text_pack_name {name_pair[0]};
        const auto& lang_name {name_pair[1]};

        // ProtoTextBaker owns the output of these packs and merges their raw files with prototype text
        if (is_delegated_pack(text_pack_name)) {
            continue;
        }
        if (_context->HasBakeChecker() && !_context->CheckOutput(_context->GetTextOutputName(text_pack_name, lang_name), std::max(file_header.GetWriteTime(), excluded_write_time))) {
            continue;
        }

        filtered_files.emplace_back(File::Load(file_header));
        filtered_paths.emplace(string(file_header.GetPath()));
        packs_to_complete.emplace(text_pack_name);
    }

    // Ensure full language set for changed text packs
    for (const auto& file_header : files) {
        string ext {static_cast<string&&>(strex(file_header.GetPath()).get_file_extension())};

        if (ext != ResourceExtensions::Fotxt) {
            continue;
        }

        auto name_pair {strex(file_header.GetNameNoExt()).split('.')};
        FO_VERIFY_AND_THROW(name_pair.size() == 2, "Text filename must contain pack name and language suffix", file_header.GetPath(), file_header.GetNameNoExt(), name_pair.size());
        const auto& text_pack_name {name_pair[0]};
        const auto& lang_name {name_pair[1]};

        if (!packs_to_complete.contains(text_pack_name)) {
            continue;
        }
        if (std::ranges::find(bake_languages.Languages, lang_name) == bake_languages.Languages.end()) {
            continue;
        }
        if (filtered_paths.contains(string(file_header.GetPath()))) {
            continue;
        }

        filtered_files.emplace_back(File::Load(file_header));
        filtered_paths.emplace(string(file_header.GetPath()));
    }

    if (filtered_files.empty()) {
        return;
    }

    // Find languages
    const string& default_lang {bake_languages.Languages.front()};
    set<string> languages {};
    set<string> all_languages {};

    for (const auto& file : filtered_files) {
        auto name_pair {strex(file.GetNameNoExt()).split('.')};
        FO_VERIFY_AND_THROW(name_pair.size() == 2, "Text filename must contain pack name and language suffix", file.GetPath(), file.GetNameNoExt(), name_pair.size());
        const auto& lang_name {name_pair[1]};

        if (all_languages.emplace(lang_name).second) {
            if (std::ranges::find(bake_languages.Languages, lang_name) == bake_languages.Languages.end()) {
                logging::write(logging::type::warning, "Unsupported language: {}. Skip", lang_name);
            }
            else {
                languages.emplace(lang_name);
            }
        }
    }

    if (languages.count(default_lang) == 0) {
        throw TextBakerException("Default language not found");
    }

    // Parse texts
    vector<pair<string, map<string, TextPack>>> lang_packs {};
    hash_storage hashes {};

    for (const auto& target_lang : languages) {
        map<string, TextPack> lang_pack {};

        for (const auto& file : filtered_files) {
            auto name_pair {strex(file.GetNameNoExt()).split('.')};
            FO_VERIFY_AND_THROW(name_pair.size() == 2, "Text filename must contain pack name and language suffix", file.GetPath(), file.GetNameNoExt(), name_pair.size());
            const auto& text_pack_name {name_pair[0]};
            const auto& lang_name {name_pair[1]};

            if (lang_name == target_lang) {
                vector<FotxtEntry> entries {ParseFotxt(file.GetStr(), file.GetPath())};
                vector<FotxtEntry> pack_entries {};

                // An entry the rules bind to a prototype is a prototype text, which ProtoTextBaker bakes; the text of an
                // excluded prototype belongs to no pack
                for (auto& entry : entries) {
                    RawTextBinding binding {text_rules.BindRawText(entry, RawTextSource {.Pack = text_pack_name, .Language = lang_name, .Path = file.GetPath(), .Context = _context.as_nptr()})};

                    if (binding.Kind == RawTextKind::PackText) {
                        pack_entries.emplace_back(std::move(entry));
                    }
                    else if (binding.Kind == RawTextKind::ProtoText && !proto_texts_delegated && !IsProtoExcluded(_context->GetExcludedContent(), binding.ProtoType, binding.ProtoName)) {
                        throw TextBakerException("Prototype text needs the ProtoText baker in the same resource pack", file.GetPath(), entry.Line, binding.ProtoType, binding.ProtoName);
                    }
                }

                TextPack text_pack {&hashes};
                text_pack.LoadFromFotxtEntries(std::move(pack_entries), text_pack_name, file.GetPath());
                lang_pack.emplace(text_pack_name, std::move(text_pack));
            }
        }

        if (target_lang == default_lang) {
            // Default language should be first
            lang_packs.insert(lang_packs.begin(), std::make_pair(target_lang, std::move(lang_pack)));
        }
        else {
            lang_packs.emplace_back(std::make_pair(target_lang, std::move(lang_pack)));
        }
    }

    TextPack::FixPacks(bake_languages, lang_packs);

    // Save parsed packs
    for (auto&& [lang_name, lang_pack] : lang_packs) {
        for (auto&& [pack_name, text_pack] : lang_pack) {
            _context->WriteTextPack(pack_name, lang_name, text_pack);
        }
    }
}

FO_END_NAMESPACE
