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

    uint64_t excluded_write_time {_context->GetExcludedContentWriteTime()};
    const string& default_lang {bake_languages.Languages.front()};

    // Every raw file may add entries to any collection and language, so all files are read before any output is checked
    map<string, map<string, vector<FotxtEntry>>> collection_entries {};
    map<string, map<string, uint64_t>> source_write_times {};
    map<tuple<string, string, string, string, string>, string> key_files {};

    for (const auto& file_header : files) {
        string ext {static_cast<string&&>(strex(file_header.GetPath()).get_file_extension())};

        if (ext != ResourceExtensions::Fotxt) {
            continue;
        }

        File file {File::Load(file_header)};
        vector<FotxtEntry> entries {ParseFotxt(file.GetStr(), file.GetPath())};
        set<string> unsupported_languages {};

        for (auto& entry : entries) {
            // ProtoTextBaker owns the output of these collections and merges their entries with prototype text
            if (delegated_packs.contains(entry.Collection)) {
                continue;
            }

            // Any entry declares its collection and language, even one the rules give to a prototype, so the pack exists
            auto& lang_entries {collection_entries[entry.Collection]};

            if (std::ranges::find(bake_languages.Languages, entry.Language) == bake_languages.Languages.end()) {
                if (unsupported_languages.emplace(entry.Language).second) {
                    logging::write(logging::type::warning, "Unsupported language {} in text file {}", entry.Language, file.GetPath());
                }

                continue;
            }

            auto& language_entries {lang_entries[entry.Language]};
            uint64_t& source_write_time {source_write_times[entry.Collection][entry.Language]};
            source_write_time = std::max(source_write_time, file_header.GetWriteTime());

            // An entry the rules bind to a prototype is a prototype text, which ProtoTextBaker bakes; the text of an
            // excluded prototype belongs to no pack
            RawTextBinding binding {text_rules.BindRawText(entry, RawTextSource {.Path = file.GetPath(), .Context = _context.as_nptr()})};

            if (binding.Kind == RawTextKind::ProtoText && !proto_texts_delegated && !IsProtoExcluded(_context->GetExcludedContent(), binding.ProtoType, binding.ProtoName)) {
                throw TextBakerException("Prototype text needs the ProtoText baker in the same resource pack", file.GetPath(), entry.Line, binding.ProtoType, binding.ProtoName);
            }
            if (binding.Kind != RawTextKind::PackText) {
                continue;
            }

            // A fourth part is left for a project text binder; a pack entry that kept one was not bound
            if (!entry.Key4.empty()) {
                throw TextPackException("Text entry key has more than three parts", file.GetPath(), entry.Line, entry.Key1);
            }

            // Repeating a key inside one file adds a variant, another file declaring it would merge two sources
            auto key_file {key_files.emplace(std::make_tuple(entry.Collection, entry.Language, entry.Key1, entry.Key2, entry.Key3), string(file.GetPath())).first};

            if (key_file->second != file.GetPath()) {
                throw TextBakerException("Text key is declared by several text files", file.GetPath(), entry.Line, entry.Collection, entry.Language, entry.Key1, entry.Key2, entry.Key3, key_file->second);
            }

            language_entries.emplace_back(std::move(entry));
        }
    }

    for (const auto& [collection, lang_entries] : collection_entries) {
        if (!lang_entries.contains(default_lang)) {
            throw TextBakerException("Text collection has no entries in the default language", collection, default_lang);
        }
    }

    vector<pair<string, map<string, TextPack>>> lang_packs {};
    hash_storage hashes {};

    for (auto& [collection, lang_entries] : collection_entries) {
        // FixPacks also emits languages without entries. Each output depends on its entire fallback chain,
        // which ParseBakeLanguages orders parent first
        const auto& lang_write_times {source_write_times.at(collection)};
        map<string, uint64_t> write_times {};
        bool changed {false};

        for (const string& lang_name : bake_languages.Languages) {
            string_view fallback {TextPack::GetFallbackLanguage(bake_languages, lang_name)};
            uint64_t write_time {fallback.empty() ? excluded_write_time : write_times.at(string {fallback})};
            auto source_time_it {lang_write_times.find(lang_name)};

            if (source_time_it != lang_write_times.end()) {
                write_time = std::max(write_time, source_time_it->second);
            }

            write_times.emplace(lang_name, write_time);
            changed |= _context->CheckOutput(_context->GetTextOutputName(collection, lang_name), write_time);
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
            auto entries_it {lang_entries.find(lang_name)};

            if (entries_it == lang_entries.end()) {
                continue;
            }

            TextPack text_pack {&hashes};
            text_pack.LoadFromFotxtEntries(std::move(entries_it->second), strex("{} {}", collection, lang_name).str());
            lang_pack.emplace(collection, std::move(text_pack));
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
