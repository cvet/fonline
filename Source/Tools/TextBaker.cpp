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

    const string& default_lang {bake_languages.Languages.front()};
    uint64_t excluded_write_time {_context->GetExcludedContentWriteTime()};
    map<string, map<string, vector<ptr<const FileHeader>>>> pack_sources {};
    set<string> unsupported_languages {};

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
        if (delegated_packs.contains(text_pack_name)) {
            continue;
        }
        if (std::ranges::find(bake_languages.Languages, lang_name) == bake_languages.Languages.end()) {
            if (unsupported_languages.emplace(lang_name).second) {
                logging::write(logging::type::warning, "Unsupported language: {}. Skip", lang_name);
            }

            continue;
        }

        pack_sources[text_pack_name][lang_name].emplace_back(make_ptr(&file_header));
    }

    if (pack_sources.empty() && !unsupported_languages.empty()) {
        throw TextBakerException("Default language not found");
    }

    hash_storage hashes {};
    vector<pair<string, map<string, TextPack>>> lang_packs {};

    for (auto& [text_pack_name, languages] : pack_sources) {
        if (languages.count(default_lang) == 0) {
            throw TextBakerException("Default language not found", text_pack_name, default_lang);
        }

        // FixPacks also emits languages without a source. Each output depends on its entire fallback chain,
        // which ParseBakeLanguages orders parent first
        map<string, uint64_t> write_times {};
        bool changed {false};

        for (const string& lang_name : bake_languages.Languages) {
            string_view fallback {TextPack::GetFallbackLanguage(bake_languages, lang_name)};
            uint64_t write_time {fallback.empty() ? excluded_write_time : write_times.at(string {fallback})};

            for (const auto& header : languages[lang_name]) {
                write_time = std::max(write_time, header->GetWriteTime());
            }

            write_times.emplace(lang_name, write_time);
            changed |= _context->CheckOutput(_context->GetTextOutputName(text_pack_name, lang_name), write_time);
        }

        if (!changed) {
            continue;
        }
        if (lang_packs.empty()) {
            for (const string& lang_name : bake_languages.Languages) {
                lang_packs.emplace_back(lang_name, map<string, TextPack> {});
            }
        }

        for (auto& [lang_name, lang_pack] : lang_packs) {
            for (const auto& header : languages.at(lang_name)) {
                File file {File::Load(*header)};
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
    }

    if (lang_packs.empty()) {
        return;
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
