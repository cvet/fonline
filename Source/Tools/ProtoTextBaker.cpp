// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ProtoTextBaker.h"

#include "AnyData.h"
#include "ConfigFile.h"
#include "EngineBase.h"
#include "EntityProtos.h"
#include "ResourceDefaults.h"
#include "TextPack.h"

FO_BEGIN_NAMESPACE

// Language, second and third key parts of a prototype text
using ProtoTextKey = tuple<string, string, string>;

// Raw entries may repeat a key as variants, while a `$Text` field may not be repeated by a raw entry
struct ProtoOwnText
{
    vector<string> Values {};
    bool FromRawFile {};
};

ProtoTextBaker::ProtoTextBaker(shared_ptr<BakingContext> ctx) :
    BaseBaker(std::move(ctx), NAME)
{
    if (_context->GetSettings()->Baking.BakeLanguages.empty()) {
        throw ProtoTextBakerException("No bake languages specified");
    }
}

ProtoTextBaker::~ProtoTextBaker()
{
}

void ProtoTextBaker::BakeFiles(const FileCollection& files, string_view target_path) const
{
    FO_TRACE_ZONE(Baking);

    if (!target_path.empty() && !strex(target_path).get_file_extension().starts_with(ResourcePrefixes::Fotxt)) {
        return;
    }

    const TextBakingRules& text_rules {_context->GetTextRules()};
    map<string, string> type_text_packs {ParseTextPacks(_context->GetSettings()->Baking.ProtoTextPacks)};
    set<string> output_packs {};

    for (const auto& type_pack : type_text_packs) {
        output_packs.emplace(type_pack.second);
    }

    // Collect files; a prototype text may live in any raw text file
    vector<File> filtered_files {};
    vector<File> raw_text_files {};
    uint64_t max_write_time {0};

    for (const auto& file_header : files) {
        string ext {static_cast<string&&>(strex(file_header.GetPath()).get_file_extension())};

        if (ext == ResourceExtensions::Fotxt) {
            max_write_time = std::max(max_write_time, file_header.GetWriteTime());
            raw_text_files.emplace_back(File::Load(file_header));
            continue;
        }

        auto it {std::ranges::find(_context->GetSettings()->Baking.ProtoFileExtensions, ext)};

        if (it == _context->GetSettings()->Baking.ProtoFileExtensions.end()) {
            continue;
        }

        max_write_time = std::max(max_write_time, file_header.GetWriteTime());
        filtered_files.emplace_back(File::Load(file_header));
    }

    if (filtered_files.empty() && raw_text_files.empty()) {
        return;
    }

    max_write_time = std::max(max_write_time, _context->GetExcludedContentWriteTime());

    if (_context->GetSettings()->Baking.BakeLanguages.empty()) {
        throw ProtoTextBakerException("Prototype text baker cannot choose a default language because BakeLanguages is empty", _context->GetPackName());
    }

    BakeLanguageConfig bake_languages {TextPack::ParseBakeLanguages(_context->GetSettings()->Baking.BakeLanguages)};

    // Process files
    if (_context->HasBakeChecker()) {
        bool check_result {false};

        for (const auto& lang_name : bake_languages.Languages) {
            for (const auto& pack_name : output_packs) {
                check_result |= _context->CheckOutput(_context->GetTextOutputName(pack_name, lang_name), max_write_time);
            }
        }

        if (!check_result) {
            return;
        }
    }

    auto engine {BakerServerEngine(*_context->GetBakedFiles())};
    // Texts of a type the server does not declare belong to the sides that do; read only when such a section appears
    optional<unordered_set<string>> all_side_sections {};
    hstring proto_rule_name {engine.Hashes.to_hashed_string("Proto")};

    for (const auto& type_pack : type_text_packs) {
        hstring type_name {engine.Hashes.to_hashed_string(type_pack.first)};

        if (!engine.IsValidEntityType(type_name) || !engine.GetEntityType(type_name).HasProtos) {
            throw ProtoTextBakerException("Baking.ProtoTextPacks names a type that is not an entity type with prototypes", type_pack.first);
        }
    }

    // Collect data
    unordered_map<hstring, unordered_map<hstring, map<string, string>>> all_file_protos {};

    for (const auto& file : filtered_files) {
        // Nested ($Name/...-addressed) sections carry map content, never proto declarations
        auto fopro {ConfigFile(file.GetStr(), ConfigFileOption::SkipNestedSections)};

        for (const auto& [section_name, section_kv_view] : *fopro.GetSections()) {
            // Skip default section
            if (section_name.empty()) {
                continue;
            }

            hstring type_name {};

            if (strvex(section_name).starts_with("Proto") && section_name.length() > "Proto"_len) {
                type_name = engine.Hashes.to_hashed_string(section_name.substr("Proto"_len));
            }
            else if (hstring section_type {engine.Hashes.to_hashed_string(section_name)}; engine.IsFixedType(section_type)) {
                type_name = section_type;
            }
            else {
                if (!all_side_sections.has_value()) {
                    all_side_sections = GetAllSidesProtoSectionNames();
                }

                if (all_side_sections->contains(section_name)) {
                    continue;
                }

                throw ProtoTextBakerException("Invalid proto section name", section_name, file.GetPath());
            }

            if (engine.IsValidEntityType(type_name)) {
                if (!engine.GetEntityType(type_name).HasProtos) {
                    throw ProtoTextBakerException("Invalid proto type", section_name, file.GetPath());
                }
            }
            else if (engine.IsFixedType(type_name)) {
                if (!engine.GetFixedType(type_name).HasProtos) {
                    throw ProtoTextBakerException("Invalid proto type", section_name, file.GetPath());
                }
            }
            else {
                throw ProtoTextBakerException("Invalid proto type", section_name, file.GetPath());
            }

            map<string, string> section_kv {};

            for (const auto& [key, value] : section_kv_view) {
                section_kv.emplace(string(key), string(value));
            }

            auto name {section_kv.count("$Name") != 0 ? section_kv.at("$Name") : file.GetNameNoExt()};
            hstring pid {engine.Hashes.to_hashed_string(name)};
            pid = engine.CheckMigrationRule(proto_rule_name, type_name, pid).value_or(pid);

            auto& file_protos {all_file_protos[type_name]};

            if (file_protos.count(pid) != 0) {
                throw ProtoTextBakerException("Proto already loaded", type_name, pid, file.GetPath());
            }

            file_protos.emplace(pid, section_kv);
        }
    }

    // Empty for a type without a pack; fixed types keep their texts out of every pack
    auto get_text_pack_name {[&](hstring type_name) -> string_view {
        auto it {type_text_packs.find(string(type_name.as_str()))};
        return it != type_text_packs.end() ? string_view {it->second} : string_view {};
    }};

    // Own texts of every prototype by language and the second and third key parts
    const string& default_lang {bake_languages.Languages.front()};
    unordered_map<hstring, unordered_map<hstring, map<ProtoTextKey, ProtoOwnText>>> all_own_texts {};

    for (const auto& [type_name, file_protos] : all_file_protos) {
        auto& type_own_texts {all_own_texts[type_name]};

        for (const auto& [pid, file_kv] : file_protos) {
            auto& own_texts {type_own_texts[pid]};

            for (const auto& [key, value] : file_kv) {
                if (!strvex(key).starts_with("$Text")) {
                    continue;
                }

                auto key_tok {strex(key).split(' ')};
                FO_VERIFY_AND_THROW(key_tok.size() <= 4, "Prototype text key has too many tokens", type_name, pid, key, key_tok.size(), 4);

                ProtoTextKey text_key {key_tok.size() >= 2 ? key_tok[1] : default_lang, key_tok.size() >= 3 ? key_tok[2] : string(), key_tok.size() >= 4 ? key_tok[3] : string()};
                own_texts[text_key].Values = {StringEscaping::DecodeString(value)};
            }
        }
    }

    // A raw entry the rules bind to a prototype is that prototype's own text and inherits along $Parent; the text of an
    // excluded prototype is dropped, other entries of an output pack collection go to that pack as they are
    size_t errors {0};
    vector<tuple<string, string, TextPack>> unbound_raw_packs {};

    for (const auto& file : raw_text_files) {
        vector<FotxtEntry> entries {ParseFotxt(file.GetStr(), file.GetPath())};
        vector<pair<string, string>> unbound_packs {};
        map<pair<string, string>, vector<FotxtEntry>> unbound_entries {};
        set<string> unsupported_languages {};

        for (auto& entry : entries) {
            if (std::ranges::find(bake_languages.Languages, entry.Language) == bake_languages.Languages.end()) {
                if (unsupported_languages.emplace(entry.Language).second) {
                    logging::write(logging::type::warning, "Unsupported language {} in text file {}", entry.Language, file.GetPath());
                }

                continue;
            }

            RawTextBinding binding {text_rules.BindRawText(entry, RawTextSource {.Path = file.GetPath(), .Context = _context.as_nptr()})};

            if (binding.Kind == RawTextKind::Dropped) {
                continue;
            }

            if (binding.Kind == RawTextKind::PackText) {
                if (output_packs.contains(entry.Collection)) {
                    pair<string, string> pack_language {entry.Collection, entry.Language};
                    auto& pack_entries {unbound_entries[pack_language]};

                    if (pack_entries.empty()) {
                        unbound_packs.emplace_back(pack_language);
                    }

                    pack_entries.emplace_back(std::move(entry));
                }

                continue;
            }

            if (IsProtoExcluded(_context->GetExcludedContent(), binding.ProtoType, binding.ProtoName)) {
                continue;
            }

            if (!type_text_packs.contains(binding.ProtoType)) {
                logging::write("Text file {} line {} binds to prototype type {} that Baking.ProtoTextPacks maps to no text pack", file.GetPath(), entry.Line, binding.ProtoType);
                errors++;
                continue;
            }

            hstring type_name {engine.Hashes.to_hashed_string(binding.ProtoType)};
            hstring pid {engine.Hashes.to_hashed_string(binding.ProtoName)};
            pid = engine.CheckMigrationRule(proto_rule_name, type_name, pid).value_or(pid);

            auto type_it {all_own_texts.find(type_name)};
            nptr<map<ProtoTextKey, ProtoOwnText>> bound_texts {};

            if (type_it != all_own_texts.end()) {
                auto proto_it {type_it->second.find(pid)};

                if (proto_it != type_it->second.end()) {
                    bound_texts = &proto_it->second;
                }
            }

            if (!bound_texts) {
                logging::write("Text file {} line {} binds to unknown prototype {} {}", file.GetPath(), entry.Line, binding.ProtoType, binding.ProtoName);
                errors++;
                continue;
            }

            auto& own_text {(*bound_texts)[ProtoTextKey {entry.Language, binding.Key2, binding.Key3}]};

            if (!own_text.Values.empty() && !own_text.FromRawFile) {
                logging::write("Text file {} line {} repeats text {} {} {} already declared by prototype {} as $Text", file.GetPath(), entry.Line, entry.Language, binding.Key2, binding.Key3, pid);
                errors++;
            }

            own_text.Values.emplace_back(std::move(entry.Value));
            own_text.FromRawFile = true;
        }

        // One pack per collection and language of the file, in the order the file first names them
        for (const auto& pack_language : unbound_packs) {
            TextPack unbound_pack {&engine.Hashes};
            unbound_pack.LoadFromFotxtEntries(std::move(unbound_entries.at(pack_language)), file.GetPath());
            unbound_raw_packs.emplace_back(pack_language.second, pack_language.first, std::move(unbound_pack));
        }
    }

    // Resolve inheritance
    unordered_map<hstring, unordered_map<hstring, map<string, TextPack>>> all_proto_texts {};
    bool allow_repeated_parents {_context->GetSettings()->Baking.AllowRepeatedProtoParents};

    // For each language, those whose configured fallback chain passes through it
    map<string, vector<string>> dependent_languages {};

    for (const string& language : bake_languages.Languages) {
        for (string_view fallback {TextPack::GetFallbackLanguage(bake_languages, language)}; !fallback.empty(); fallback = TextPack::GetFallbackLanguage(bake_languages, fallback)) {
            dependent_languages[string(fallback)].emplace_back(language);
        }
    }

    for (const auto& file_protos : all_file_protos) {
        const auto& type_name {file_protos.first};
        const auto& file_proto_pids {file_protos.second};
        const auto& type_own_texts {all_own_texts.at(type_name)};

        for (auto&& [pid, file_kv] : file_proto_pids) {
            string_view base_name {pid.as_str()};
            FO_VERIFY_AND_THROW(all_proto_texts[type_name].count(pid) == 0, "Prototype text is registered more than once for the same entity type", type_name, pid);

            map<ProtoTextKey, vector<string>> proto_texts {};
            unordered_set<hstring> reached_parents {};
            vector<hstring> parent_path {};

            auto insert_own_texts {[&](hstring from_pid) {
                const auto& own_texts {type_own_texts.at(from_pid)};

                // The nearest level that authors a key in a language or along its fallback chain supplies the value,
                // so own text hides what the languages falling back to it inherited from farther ancestors
                for (const auto& [language, key2, key3] : own_texts | std::views::keys) {
                    auto dependents {dependent_languages.find(language)};

                    if (dependents == dependent_languages.end()) {
                        continue;
                    }

                    for (const string& dependent : dependents->second) {
                        proto_texts.erase(ProtoTextKey {dependent, key2, key3});
                    }
                }

                for (auto&& [text_key, own_text] : own_texts) {
                    proto_texts[text_key] = own_text.Values;
                }
            }};

            function<void(string_view, const map<string, string>&)> fill_parent_recursive {[&](string_view name, const map<string, string>& cur_kv) {
                auto parent_name_line {cur_kv.count("$Parent") != 0 ? cur_kv.at("$Parent") : string()};

                for (auto& parent_name : strex(parent_name_line).split(' ')) {
                    hstring parent_pid {engine.Hashes.to_hashed_string(parent_name)};
                    parent_pid = engine.CheckMigrationRule(proto_rule_name, type_name, parent_pid).value_or(parent_pid);

                    auto it_parent {file_proto_pids.find(parent_pid)};

                    if (it_parent == file_proto_pids.end()) {
                        if (base_name == name) {
                            throw ProtoTextBakerException("Proto fail to load parent", base_name, parent_name);
                        }

                        throw ProtoTextBakerException("Proto fail to load parent for another proto", base_name, parent_name, name);
                    }

                    // The path guard is what keeps the walk finite: a cycle would otherwise recurse until the stack is gone
                    if (std::ranges::find(parent_path, parent_pid) != parent_path.end()) {
                        throw ProtoTextBakerException("Proto parent chain contains a cycle", base_name, parent_name, name);
                    }

                    // A repeated ancestor contributes only where it is first reached: applying it again would
                    // undo whatever the earlier parent overrode, which the source gives no hint of
                    if (!reached_parents.insert(parent_pid).second) {
                        if (!allow_repeated_parents) {
                            throw ProtoTextBakerException("Proto reaches the same parent through several inheritance paths", base_name, parent_name, name);
                        }

                        continue;
                    }

                    parent_path.emplace_back(parent_pid);
                    fill_parent_recursive(parent_name, it_parent->second);
                    parent_path.pop_back();

                    insert_own_texts(parent_pid);
                }
            }};

            fill_parent_recursive(base_name, file_kv);
            insert_own_texts(pid);

            auto& lang_packs_map {all_proto_texts[type_name][pid]};
            string_view text_pack_name {get_text_pack_name(type_name)};

            if (text_pack_name.empty()) {
                if (!proto_texts.empty() && engine.IsValidEntityType(type_name)) {
                    logging::write("Prototype {} {} has texts but Baking.ProtoTextPacks names no text pack for its type", type_name, pid);
                    errors++;
                }

                continue;
            }

            for (auto&& [text_key, values] : proto_texts) {
                const auto& [lang, key2, key3] {text_key};
                auto pack_key {TextPackKey::FromPack(engine.Hashes, text_pack_name, pid.as_str(), key2, key3)};

                lang_packs_map.try_emplace(lang, &engine.Hashes);

                for (const auto& value : values) {
                    lang_packs_map.at(lang).AddStr(pack_key, value);
                }
            }
        }
    }

    // Combine to single packs
    vector<pair<string, map<string, TextPack>>> lang_packs {};

    for (const auto& lang : bake_languages.Languages) {
        auto empty_lang_pack {map<string, TextPack>()};

        for (const auto& pack_name : output_packs) {
            empty_lang_pack.try_emplace(pack_name, &engine.Hashes);
        }

        lang_packs.emplace_back(lang, std::move(empty_lang_pack));
    }

    auto find_lang_pack {[&](string_view lang) -> nptr<map<string, TextPack>> {
        auto it {std::ranges::find_if(lang_packs, [&](auto&& l) { return l.first == lang; })};
        return it != lang_packs.end() ? &it->second : nullptr;
    }};

    for (auto&& [type_name, type_proto_texts] : all_proto_texts) {
        string_view pack_name {get_text_pack_name(type_name)};

        if (pack_name.empty()) {
            continue;
        }

        for (auto&& [pid, proto_texts] : type_proto_texts) {
            for (auto& proto_text : proto_texts) {
                auto lang_pack {find_lang_pack(proto_text.first)};

                if (!lang_pack) {
                    logging::write(logging::type::warning, "Unsupported language {} in proto {}", proto_text.first, pid);
                    continue;
                }

                auto& text_pack {lang_pack->at(string(pack_name))};

                if (text_pack.CheckIntersections(proto_text.second)) {
                    logging::write("Proto text intersection detected for proto {} and pack {}", pid, pack_name);
                    errors++;
                }

                text_pack.Merge(proto_text.second);
            }
        }
    }

    for (auto& [lang_name, pack_name, unbound_pack] : unbound_raw_packs) {
        auto& text_pack {find_lang_pack(lang_name)->at(pack_name)};

        if (text_pack.CheckIntersections(unbound_pack)) {
            logging::write("Raw text entries of pack {} language {} repeat keys of another text source", pack_name, lang_name);
            errors++;
        }

        text_pack.Merge(unbound_pack);
    }

    TextPack::FixPacks(bake_languages, lang_packs);

    if (errors != 0) {
        throw ProtoTextBakerException("Errors during proto texts parsing");
    }

    // Save packs
    for (auto&& [lang_name, lang_pack] : lang_packs) {
        for (auto&& [pack_name, text_pack] : lang_pack) {
            _context->WriteTextPack(pack_name, lang_name, text_pack);
        }
    }
}

auto ProtoTextBaker::ParseTextPacks(const vector<string>& declarations) -> map<string, string>
{
    map<string, string> type_text_packs {};

    for (const auto& declaration : declarations) {
        size_t separator {declaration.find(':')};
        string type_name {separator != string::npos ? strex(declaration.substr(0, separator)).trim().str() : string()};
        string pack_name {separator != string::npos ? strex(declaration.substr(separator + 1)).trim().str() : string()};

        if (type_name.empty() || pack_name.empty()) {
            throw ProtoTextBakerException("Baking.ProtoTextPacks entry is not Type:Pack", declaration);
        }
        if (!type_text_packs.emplace(std::move(type_name), std::move(pack_name)).second) {
            throw ProtoTextBakerException("Baking.ProtoTextPacks names a type twice", declaration);
        }
    }

    return type_text_packs;
}

FO_END_NAMESPACE
