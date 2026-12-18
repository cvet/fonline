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

static auto SplitProtoTextKey(string_view key, string_view default_lang) -> pair<string_view, vector<string_view>>;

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

    // Collect files
    vector<File> filtered_files {};
    uint64_t max_write_time {0};

    for (const auto& file_header : files) {
        string ext {static_cast<string&&>(strex(file_header.GetPath()).get_file_extension())};
        auto it {std::ranges::find(_context->GetSettings()->Baking.ProtoFileExtensions, ext)};

        if (it == _context->GetSettings()->Baking.ProtoFileExtensions.end()) {
            continue;
        }

        max_write_time = std::max(max_write_time, file_header.GetWriteTime());
        filtered_files.emplace_back(File::Load(file_header));
    }

    if (filtered_files.empty()) {
        return;
    }

    if (_context->GetSettings()->Baking.BakeLanguages.empty()) {
        throw ProtoTextBakerException("Prototype text baker cannot choose a default language because BakeLanguages is empty", _context->GetPackName());
    }

    BakeLanguageConfig bake_languages {TextPack::ParseBakeLanguages(_context->GetSettings()->Baking.BakeLanguages)};

    // Process files
    if (_context->HasBakeChecker()) {
        bool check_result {false};

        for (const auto& lang_name : bake_languages.Languages) {
            check_result |= _context->CheckOutput(_context->GetTextOutputName("Protos", lang_name), max_write_time);
            check_result |= _context->CheckOutput(_context->GetTextOutputName("Items", lang_name), max_write_time);
            check_result |= _context->CheckOutput(_context->GetTextOutputName("Critters", lang_name), max_write_time);
            check_result |= _context->CheckOutput(_context->GetTextOutputName("Maps", lang_name), max_write_time);
            check_result |= _context->CheckOutput(_context->GetTextOutputName("Locations", lang_name), max_write_time);
        }

        if (!check_result) {
            return;
        }
    }

    auto engine {BakerServerEngine(*_context->GetBakedFiles())};
    // Texts of a type the server does not declare belong to the sides that do; read only when such a section appears
    optional<unordered_set<string>> all_side_sections {};
    hstring proto_rule_name {engine.Hashes.to_hashed_string("Proto")};
    hstring item_type_name {engine.Hashes.to_hashed_string("Item")};
    hstring critter_type_name {engine.Hashes.to_hashed_string("Critter")};
    hstring map_type_name {engine.Hashes.to_hashed_string("Map")};
    hstring location_type_name {engine.Hashes.to_hashed_string("Location")};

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

    // Process data
    unordered_map<hstring, unordered_map<hstring, map<string, TextPack>>> all_proto_texts {};
    const string& default_lang {bake_languages.Languages.front()};

    // Every language paired with each language along its configured fallback chain
    vector<pair<string, string>> fallback_chain_links {};

    for (const string& language : bake_languages.Languages) {
        for (string_view fallback {TextPack::GetFallbackLanguage(bake_languages, language)}; !fallback.empty(); fallback = TextPack::GetFallbackLanguage(bake_languages, fallback)) {
            fallback_chain_links.emplace_back(language, fallback);
        }
    }

    auto insert_map_values {[&](const map<string, string>& from_kv, map<string, string>& to_kv) {
        vector<pair<string_view, vector<string_view>>> own_keys {};

        for (auto&& [key, value] : from_kv) {
            FO_VERIFY_AND_THROW(!key.empty(), "Prototype text key/value map contains an empty key while merging inherited text", value);

            if (strvex(key).starts_with("$Text")) {
                own_keys.emplace_back(SplitProtoTextKey(key, default_lang));
            }
        }

        // The nearest level that authors a key in a language or along its fallback chain supplies the value,
        // so own text hides what the languages falling back to it inherited from farther ancestors
        if (!own_keys.empty()) {
            std::erase_if(to_kv, [&](const auto& inherited) {
                pair<string_view, vector<string_view>> inherited_key {SplitProtoTextKey(inherited.first, default_lang)};

                return std::ranges::any_of(own_keys, [&](const auto& own_key) {
                    return own_key.second == inherited_key.second && std::ranges::any_of(fallback_chain_links, [&](const auto& link) { return link.first == inherited_key.first && link.second == own_key.first; });
                });
            });
        }

        for (auto&& [key, value] : from_kv) {
            if (strvex(key).starts_with("$Text")) {
                to_kv[key] = value;
            }
        }
    }};

    bool allow_repeated_parents {_context->GetSettings()->Baking.AllowRepeatedProtoParents};

    for (const auto& file_protos : all_file_protos) {
        const auto& type_name {file_protos.first};
        const auto& file_proto_pids {file_protos.second};

        for (auto&& [pid, file_kv] : file_proto_pids) {
            string_view base_name {pid.as_str()};
            FO_VERIFY_AND_THROW(all_proto_texts[type_name].count(pid) == 0, "Prototype text is registered more than once for the same entity type", type_name, pid);

            map<string, string> proto_kv {};
            unordered_set<hstring> reached_parents {};
            vector<hstring> parent_path {};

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

                    insert_map_values(it_parent->second, proto_kv);
                }
            }};

            fill_parent_recursive(base_name, file_kv);
            insert_map_values(file_kv, proto_kv);

            all_proto_texts[type_name][pid] = {};

            auto text_pack_name {[&]() -> string_view {
                if (type_name == item_type_name) {
                    return "Items";
                }
                if (type_name == critter_type_name) {
                    return "Critters";
                }
                if (type_name == map_type_name) {
                    return "Maps";
                }
                if (type_name == location_type_name) {
                    return "Locations";
                }

                return "Protos";
            }()};

            for (auto&& [key, value] : proto_kv) {
                FO_VERIFY_AND_THROW(strvex(key).starts_with("$Text"), "Proto text key must start with $Text", key);

                auto key_tok {strex(key).split(' ')};
                string lang {key_tok.size() >= 2 ? key_tok[1] : default_lang};

                FO_VERIFY_AND_THROW(key_tok.size() <= 4, "Prototype text key has too many tokens", type_name, pid, key, key_tok.size(), 4);

                string_view key2 {key_tok.size() >= 3 ? string_view {key_tok[2]} : string_view {}};
                string_view key3 {key_tok.size() >= 4 ? string_view {key_tok[3]} : string_view {}};
                auto text_key {TextPackKey::FromPack(engine.Hashes, text_pack_name, pid.as_str(), key2, key3)};

                auto& lang_packs_map {all_proto_texts[type_name][pid]};
                lang_packs_map.try_emplace(lang, &engine.Hashes);
                lang_packs_map.at(lang).AddStr(text_key, StringEscaping::DecodeString(value));
            }
        }
    }

    // Combine to single packs
    size_t errors {0};
    vector<pair<string, map<string, TextPack>>> lang_packs {};

    for (const auto& lang : bake_languages.Languages) {
        auto empty_lang_pack {map<string, TextPack>()};
        empty_lang_pack.try_emplace("Items", &engine.Hashes);
        empty_lang_pack.try_emplace("Critters", &engine.Hashes);
        empty_lang_pack.try_emplace("Maps", &engine.Hashes);
        empty_lang_pack.try_emplace("Locations", &engine.Hashes);
        empty_lang_pack.try_emplace("Protos", &engine.Hashes);
        lang_packs.emplace_back(lang, std::move(empty_lang_pack));
    }

    auto fill_proto_texts {[&](hstring entity_name, string_view pack_name) {
        for (auto&& [pid, proto_texts] : all_proto_texts[entity_name]) {
            for (auto& proto_text : proto_texts) {
                auto it {std::ranges::find_if(lang_packs, [&](auto&& l) { return l.first == proto_text.first; })};

                if (it != lang_packs.end()) {
                    auto& text_pack {it->second.at(string(pack_name))};

                    if (text_pack.CheckIntersections(proto_text.second)) {
                        logging::write("Proto text intersection detected for proto {} and pack {}", pid, pack_name);
                        errors++;
                    }

                    text_pack.Merge(proto_text.second);
                }
                else {
                    logging::write(logging::type::warning, "Unsupported language {} in proto {}", proto_text.first, pid);
                }
            }
        }
    }};

    fill_proto_texts(item_type_name, "Items");
    fill_proto_texts(critter_type_name, "Critters");
    fill_proto_texts(map_type_name, "Maps");
    fill_proto_texts(location_type_name, "Locations");

    for (auto&& [type_name, type_desc] : engine.GetEntityTypes()) {
        if (!type_desc.Exported && type_desc.HasProtos) {
            fill_proto_texts(type_name, "Protos");
        }
    }

    TextPack::FixPacks(bake_languages, lang_packs);

    if (errors != 0) {
        throw ProtoTextBakerException("Errors during proto texts parsing");
    }

    // Save packs
    for (auto&& [lang_name, lang_pack] : lang_packs) {
        for (auto&& [pack_name, text_pack] : lang_pack) {
            _context->WriteData(_context->GetTextOutputName(pack_name, lang_name), text_pack.GetBinaryData());
        }
    }
}

// Language of a $Text key and its key tokens after the language; an omitted language selects the default one
static auto SplitProtoTextKey(string_view key, string_view default_lang) -> pair<string_view, vector<string_view>>
{
    vector<string_view> key_tok {strvex(key).split(' ')};
    string_view lang {key_tok.size() >= 2 ? key_tok[1] : default_lang};
    vector<string_view> sub_keys {};

    if (key_tok.size() > 2) {
        sub_keys.assign(key_tok.begin() + 2, key_tok.end());
    }

    return {lang, std::move(sub_keys)};
}

FO_END_NAMESPACE
