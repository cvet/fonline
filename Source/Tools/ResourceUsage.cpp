// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ResourceUsage.h"

#include "Baker.h"
#include "ConfigFile.h"
#include "MapLoader.h"
#include "Properties.h"
#include "ResourceDefaults.h"
#include "ResourcePack.h"

FO_DISABLE_WARNINGS_PUSH()
#include <json.hpp>
FO_DISABLE_WARNINGS_POP()

FO_BEGIN_NAMESPACE

// One parsed entry of Baking.OnDemandReferences. A rule without a property speaks of maps, one with Except takes back
// what the others allow
struct OnDemandReferenceRule
{
    string Source {};
    bool Except {};
    string Type {};
    string Id {};
    string Property {};
    bool Used {};
};

static auto ParseOnDemandReferenceRules(const vector<string>& references) -> vector<OnDemandReferenceRule>;
static auto MatchOnDemandReference(vector<OnDemandReferenceRule>& rules, const ResourceReference& reference) -> bool;
static auto MatchOnDemandMapData(vector<OnDemandReferenceRule>& rules, const ResourceOutput& output) -> bool;
static auto GetBakedMapName(string_view path) -> string;
static auto GetResourceOwners(const ResourceOutput& output, const map<string, map<string, ResourceReference>>& references) -> set<pair<string, string>>;
static auto IsClientResourcePath(string_view path) -> bool;
static void SelectOnDemandResources(ResourceSelection& selection, const ResourceSelectionRules& rules, const map<string, map<string, ResourceReference>>& references, const map<string, set<string>>& dependencies);

static void ValidateUsagePath(string_view path)
{
    FO_VERIFY_AND_THROW(!path.empty() && path.find_first_of("\\:\0", 0, 3) == string_view::npos && !path.starts_with('/'), "Invalid resource usage path", path);

    for (string_view part : strvex(path).split('/')) {
        FO_VERIFY_AND_THROW(!part.empty() && part != "." && part != "..", "Noncanonical resource usage path", path);
    }
}

void ResourceUsage::RegisterPack(string_view pack)
{
    ValidateUsagePath(pack);
    scoped_lock lock {_locker};
    _packs.emplace(pack);
}

void ResourceUsage::RegisterOutput(string_view pack, string_view path, string_view baker, BakingOutputKind kind)
{
    ValidateUsagePath(pack);
    ValidateUsagePath(path);
    string key {static_cast<string&&>(strex(pack).combine_path(path))};
    scoped_lock lock {_locker};
    _packs.emplace(pack);
    auto [it, inserted] {_outputs.try_emplace(key, ResourceOutput {string {pack}, string {path}, string {baker}, kind})};

    if (!inserted) {
        FO_VERIFY_AND_THROW(it->second.Baker == baker, "Resource output has multiple baking owners", key, it->second.Baker, baker);

        if (kind == BakingOutputKind::Required) {
            it->second.Kind = kind;
        }
    }
}

void ResourceUsage::AddReference(string_view path, string_view reason, const ResourceReference& reference)
{
    if (path.empty()) {
        return;
    }

    ValidateUsagePath(path);
    scoped_lock lock {_locker};
    auto it {_references[string {path}].try_emplace(string {reason}, reference).first};

    // One entity in plain sight is enough to need the resource, however many others of its kind are concealed
    if (!reference.Concealed) {
        it->second.Concealed = false;
    }
}

void ResourceUsage::AddProperties(const Properties& properties, const ResourceReference& holder)
{
    string owner {holder.Map.empty() ? strex("Proto {} {}", holder.Type, holder.Id) : strex("Map {} {} {}", holder.Map, holder.Type, holder.Id)};
    auto registrar {properties.GetRegistrar()};

    for (size_t i {1}; i < registrar->GetPropertiesCount(); i++) {
        auto property {registrar->GetPropertyByIndexUnsafe(i)};

        if (property->IsDisabled() || !property->IsBaseTypeResource()) {
            continue;
        }

        string reason {static_cast<string&&>(strex("{} property {}", owner, property->GetName()))};
        ResourceReference reference {holder};
        reference.Property = property->GetName();

        if (property->IsPlainData()) {
            AddReference(properties.GetValue<hstring>(property).as_str(), reason, reference);
        }
        else if (property->IsArray()) {
            for (hstring path : properties.GetValue<vector<hstring>>(property)) {
                AddReference(path.as_str(), reason, reference);
            }
        }
        else {
            throw ResourceBakingException("Resource property must be scalar or an array", owner, property->GetName());
        }
    }
}

static void CollectUsageMap(ResourceUsage& usage, EngineMetadata& metadata, const File& file, bool client)
{
    data_reader reader {file.GetDataSpan()};
    MapLoader::ReadBakedFileHeader(reader, file.GetPath());
    uint32_t hash_count {reader.read<uint32_t>()};
    reader.verify_payload_count(hash_count, sizeof(uint32_t));

    for (uint32_t i {0}; i < hash_count; i++) {
        (void)metadata.Hashes.to_hashed_string(reader.read_string());
    }

    vector<hstring> types {};

    if (!client) {
        types.emplace_back(metadata.Hashes.to_hashed_string("Critter"));
    }

    types.emplace_back(metadata.Hashes.to_hashed_string("Item"));

    for (hstring type : types) {
        uint32_t count {reader.read<uint32_t>()};
        reader.verify_payload_count(count, sizeof(ident_t::underlying_type) + sizeof(hstring::hash_t) + sizeof(uint32_t));

        for (uint32_t i {0}; i < count; i++) {
            (void)reader.read<ident_t::underlying_type>();
            hstring pid {metadata.Hashes.resolve_hash(reader.read<hstring::hash_t>())};
            auto proto {metadata.GetProtoEntity(type, pid)};
            FO_VERIFY_AND_THROW(proto, "Resource usage map prototype is missing", file.GetPath(), type, pid);
            uint32_t size {reader.read<uint32_t>()};
            const_span<uint8_t> data {reader.read_bytes(size)};
            Properties properties {proto->GetProperties()->GetRegistrar()};
            properties.RestoreAllData(vector<uint8_t> {data.begin(), data.end()});
            ResourceReference holder {.Map = string {file.GetPath()}, .Type = string {type.as_str()}, .Id = string {pid.as_str()}};

            // The server blob places everything, also what a client learns of only when the server shows it
            if (!client && type.as_str() == ItemProperties::ENTITY_TYPE_NAME) {
                ItemProperties item_properties {properties};
                holder.Concealed = item_properties.GetHidden() || item_properties.GetOwnership() != ItemOwnership::MapHex;
            }

            usage.AddProperties(properties, holder);
        }
    }

    FO_VERIFY_AND_THROW(reader.get_unread_size() == 0, "Resource usage map has trailing data", file.GetPath());
}

static void CollectUsageMetadata(ResourceUsage& usage, EngineMetadata& metadata, const FileSystem& resources, const vector<ResourceOutput>& outputs, bool client)
{
    metadata.RegisterProtos(resources);
    metadata.FinalizeRegistration();

    for (const auto& [type, protos] : metadata.GetAllProtos()) {
        for (const auto& [pid, proto] : protos) {
            usage.AddProperties(*proto->GetProperties(), {.Type = string {type.as_str()}, .Id = string {pid.as_str()}});
        }
    }

    // Until the end of the bake the directory still lists deleted maps, and renamed ones under the former letter case
    for (const ResourceOutput& output : outputs) {
        if (strex(output.Path).get_file_extension().str() != (client ? ResourceExtensions::FomapBinClient : ResourceExtensions::FomapBinServer)) {
            continue;
        }

        if (File file {resources.ReadFile(output.Path)}) {
            CollectUsageMap(usage, metadata, file, client);
        }
    }
}

void ResourceUsage::CollectReferences(const FileSystem& resources)
{
    if (resources.IsFileExists(FontDefaults::Default)) {
        AddReference(FontDefaults::Default, "Engine default font");
    }

    for (const FileHeader& header : resources.FilterFiles(ResourceExtensions::FomainClient)) {
        File file {File::Load(header)};
        ConfigFile config {file.GetStr()};

        for (string_view setting : {"Render.ImGuiDefaultEffect", "Render.CritterStubSpriteName", "Render.ItemStubSpriteName"}) {
            string value {config.GetAsStr("", setting)};

            if (!value.empty()) {
                AddReference(value, strex("Config {} setting {}", header.GetPath(), setting));
            }
        }
    }

    vector<ResourceOutput> outputs {GetOutputs()};

    if (resources.FilterFiles(ResourceExtensions::FometaServer).GetFilesCount() != 0) {
        BakerServerEngine metadata {resources};
        CollectUsageMetadata(*this, metadata, resources, outputs, false);
    }

    if (resources.FilterFiles(ResourceExtensions::FometaClient).GetFilesCount() != 0) {
        BakerClientEngine metadata {resources};
        CollectUsageMetadata(*this, metadata, resources, outputs, true);
    }
}

auto ResourceUsage::GetOutputs() const -> vector<ResourceOutput>
{
    scoped_lock lock {_locker};
    vector<ResourceOutput> result {};
    result.reserve(_outputs.size());

    for (const auto& output : _outputs | std::views::values) {
        result.emplace_back(output);
    }

    return result;
}

auto ResourceUsage::Select(const ResourceSelectionRules& rules, const OutputAvailable& available, const Dependencies& dependencies) const -> ResourceSelection
{
    FO_TRACE_ZONE(Baking);

    VerifyResourceSelectionRules(rules);

    ResourceSelection selection {};
    map<string, ResourceOutput> outputs {};
    map<string, map<string, ResourceReference>> references {};

    {
        scoped_lock lock {_locker};
        outputs = _outputs;
        references = _references;
        selection.Packs = _packs;
    }

    map<string, vector<string>> providers {};

    for (const auto& [key, output] : outputs) {
        if (available(output)) {
            providers[output.Path].emplace_back(key);
        }
    }

    deque<string> pending {};
    map<string, set<string>> selected_dependencies {};

    auto select {[&](const string& key, string_view reason) {
        selection.Reasons[key].emplace(reason);

        if (selection.Outputs.try_emplace(key, outputs.at(key)).second) {
            pending.emplace_back(key);
        }
    }};
    auto find_providers {[&](const string& path, string_view reason) -> const vector<string>& {
        auto it {providers.find(path)};
        FO_VERIFY_AND_THROW(it != providers.end(), "Referenced resource has no baked output", path, reason);
        return it->second;
    }};

    for (const auto& [key, output] : outputs) {
        if (output.Kind == BakingOutputKind::Required) {
            FO_VERIFY_AND_THROW(available(output), "Required baked output is missing", key, output.Baker);
            select(key, strex("Required output of {}", output.Baker));
        }
    }

    if (!rules.FilterResources) {
        for (const auto& [key, output] : outputs) {
            if (available(output)) {
                select(key, "All available outputs");
            }
        }

        return selection;
    }

    for (const auto& [path, owners] : references) {
        for (const string& reason : owners | std::views::keys) {
            for (const string& key : find_providers(path, reason)) {
                select(key, reason);
            }
        }
    }

    while (!pending.empty()) {
        string key {std::move(pending.front())};
        pending.pop_front();

        for (const string& path : dependencies(outputs.at(key))) {
            ValidateUsagePath(path);
            string reason {static_cast<string&&>(strex("Dependency of {}", key))};

            for (const string& dependency : find_providers(path, reason)) {
                select(dependency, reason);
                selected_dependencies[key].emplace(dependency);
            }
        }
    }

    if (!rules.OnDemandPacks.empty()) {
        SelectOnDemandResources(selection, rules, references, selected_dependencies);
    }

    return selection;
}

void VerifyResourceSelectionRules(const ResourceSelectionRules& rules)
{
    FO_VERIFY_AND_THROW(rules.OnDemandPacks.empty() == rules.OnDemandReferences.empty(), "On-demand resources need both their packs and their references", rules.OnDemandPacks.size(), rules.OnDemandReferences.size());
    FO_VERIFY_AND_THROW(rules.OnDemandPacks.empty() || rules.FilterResources, "On-demand resources are chosen by their references, so they need resource filtering");
    FO_VERIFY_AND_THROW(rules.OnDemandPacks.empty() || !rules.OnDemandOwners.empty(), "On-demand resources need owner types, or nobody could ever ask for them");

    (void)ParseOnDemandReferenceRules(rules.OnDemandReferences);
}

auto MakeResourceUsageManifest(const ResourceSelection& selection, string_view build_hash, string_view config_hash) -> string
{
    nlohmann::ordered_json manifest {};
    manifest["Version"] = 2;
    manifest["BuildHash"] = build_hash;
    manifest["BakingConfigHash"] = config_hash;
    manifest["Packs"] = nlohmann::ordered_json::object();
    manifest["OnDemand"] = nlohmann::ordered_json::object();
    manifest["Reasons"] = nlohmann::ordered_json::object();

    for (const string& pack : selection.Packs) {
        manifest["Packs"][string_view {pack}] = nlohmann::ordered_json::array();
    }

    for (const auto& [key, output] : selection.Outputs) {
        manifest["Packs"][string_view {output.Pack}].push_back(string_view {output.Path});

        if (selection.OnDemand.contains(key)) {
            manifest["OnDemand"][string_view {output.Pack}].push_back(string_view {output.Path});
        }

        auto& entry {manifest["Reasons"][string_view {key}]};
        entry = nlohmann::ordered_json::array();

        for (const string& reason : selection.Reasons.at(key)) {
            entry.push_back(string_view {reason});
        }
    }

    return string {manifest.dump(2)} + "\n";
}

auto MakeOnDemandResourceIndex(const ResourceSelection& selection, const ResourceContentReader& read_content) -> OnDemandResourceIndex
{
    FO_TRACE_ZONE(Baking);

    OnDemandResourceIndex index {};
    map<string, uint32_t> indices {};

    for (const string& key : selection.OnDemand) {
        indices.emplace(key, numeric_cast<uint32_t>(indices.size()));
    }

    auto collect {[&indices](const set<string>& keys) {
        vector<uint32_t> result {};
        result.reserve(keys.size());

        for (const string& key : keys) {
            result.emplace_back(indices.at(key));
        }

        return result;
    }};

    index.Resources.reserve(selection.OnDemand.size());

    for (const string& key : selection.OnDemand) {
        const ResourceOutput& output {selection.Outputs.at(key)};
        vector<uint8_t> content {read_content(output)};
        OnDemandResource resource {.Pack = output.Pack, .Path = output.Path, .Size = content.size(), .ContentHash = HashResourceBytes(RESOURCE_PACK_HASH_SEED, content)};

        if (auto it {selection.OnDemandDependencies.find(key)}; it != selection.OnDemandDependencies.end()) {
            resource.Dependencies = collect(it->second);
        }

        index.Resources.emplace_back(std::move(resource));
    }

    index.Owners.reserve(selection.OnDemandOwners.size());

    for (const auto& [owner, keys] : selection.OnDemandOwners) {
        index.Owners.emplace_back(OnDemandResourceOwner {.Type = owner.first, .Id = owner.second, .Resources = collect(keys)});
    }

    return index;
}

static auto ParseOnDemandReferenceRules(const vector<string>& references) -> vector<OnDemandReferenceRule>
{
    vector<OnDemandReferenceRule> rules {};
    rules.reserve(references.size());

    for (const string& reference : references) {
        OnDemandReferenceRule rule {.Source = reference, .Except = reference.starts_with('!')};
        string_view target {string_view {reference}.substr(rule.Except ? 1 : 0)};

        // A property name may hold dots of its own, a type and an identifier may not
        size_t dot {target.find('.')};
        string_view holder {target.substr(0, dot)};
        size_t colon {holder.find(':')};
        rule.Type = holder.substr(0, colon);

        if (colon != string_view::npos) {
            rule.Id = holder.substr(colon + 1);
        }
        if (dot != string_view::npos) {
            rule.Property = target.substr(dot + 1);
        }

        bool valid {!rule.Type.empty() && (colon == string_view::npos || !rule.Id.empty())};
        valid = valid && (dot != string_view::npos ? !rule.Property.empty() : rule.Type == ON_DEMAND_MAP_OWNER);
        FO_VERIFY_AND_THROW(valid, "On-demand reference must be Type.Property, Type:Id.Property, Map or Map:Id, optionally after !", reference);

        rules.emplace_back(std::move(rule));
    }

    return rules;
}

static auto MatchOnDemandReference(vector<OnDemandReferenceRule>& rules, const ResourceReference& reference) -> bool
{
    bool allowed {false};
    bool excepted {false};

    // Every matching rule counts as used, so an overlapped one is not reported as a typo
    for (OnDemandReferenceRule& rule : rules) {
        bool matched {false};

        if (rule.Property.empty()) {
            // An excepted map keeps what its prototype names and what is placed on it, while the allowing form speaks of
            // the map data alone
            bool of_map {!reference.Map.empty() || reference.Type == ON_DEMAND_MAP_OWNER};
            string map_name {reference.Map.empty() ? reference.Id : GetBakedMapName(reference.Map)};
            matched = rule.Except && of_map && (rule.Id.empty() || rule.Id == map_name);
        }
        else {
            matched = rule.Type == reference.Type && rule.Property == reference.Property && (rule.Id.empty() || rule.Id == reference.Id);
        }

        if (matched) {
            rule.Used = true;
            (rule.Except ? excepted : allowed) = true;
        }
    }

    return allowed && !excepted;
}

static auto MatchOnDemandMapData(vector<OnDemandReferenceRule>& rules, const ResourceOutput& output) -> bool
{
    if (strex(output.Path).get_file_extension() != ResourceExtensions::FomapBinClient) {
        return false;
    }

    bool allowed {false};
    bool excepted {false};

    for (OnDemandReferenceRule& rule : rules) {
        if (rule.Property.empty() && (rule.Id.empty() || rule.Id == GetBakedMapName(output.Path))) {
            rule.Used = true;
            (rule.Except ? excepted : allowed) = true;
        }
    }

    return allowed && !excepted;
}

static auto GetBakedMapName(string_view path) -> string
{
    return strex(path).extract_file_name().erase_file_extension().str();
}

// Everything placed on a map in plain sight belongs to the map, whatever prototype it comes from
static auto GetResourceOwners(const ResourceOutput& output, const map<string, map<string, ResourceReference>>& references) -> set<pair<string, string>>
{
    set<pair<string, string>> owners {};

    if (output.Kind == BakingOutputKind::Required && strex(output.Path).get_file_extension() == ResourceExtensions::FomapBinClient) {
        owners.emplace(string {ON_DEMAND_MAP_OWNER}, GetBakedMapName(output.Path));
    }
    if (auto it {references.find(output.Path)}; it != references.end()) {
        for (const ResourceReference& reference : it->second | std::views::values) {
            if (!reference.Map.empty()) {
                if (!reference.Concealed) {
                    owners.emplace(string {ON_DEMAND_MAP_OWNER}, GetBakedMapName(reference.Map));
                }
            }
            else if (!reference.Type.empty()) {
                owners.emplace(reference.Type, reference.Id);
            }
        }
    }

    return owners;
}

// Mirrors the side suffixes by which packaging leaves an output out of a client
static auto IsClientResourcePath(string_view path) -> bool
{
    for (string_view part : strvex(path).split('/')) {
        for (string_view suffix : {"-server", "-mapper", "-baker"}) {
            if (part.ends_with(suffix)) {
                return false;
            }
        }
    }

    return true;
}

static void SelectOnDemandResources(ResourceSelection& selection, const ResourceSelectionRules& rules, const map<string, map<string, ResourceReference>>& references, const map<string, set<string>>& dependencies)
{
    FO_TRACE_ZONE(Baking);

    vector<OnDemandReferenceRule> reference_rules {ParseOnDemandReferenceRules(rules.OnDemandReferences)};
    set<string> packs {rules.OnDemandPacks.begin(), rules.OnDemandPacks.end()};
    map<string_view, size_t> provider_counts {};

    for (const ResourceOutput& output : selection.Outputs | std::views::values) {
        provider_counts[output.Path]++;
    }

    // Everything a client cannot do without is installed, and so is everything such a resource depends on
    set<string> installed {};
    deque<string> pending {};

    auto install {[&](const string& key) {
        if (installed.emplace(key).second) {
            pending.emplace_back(key);
        }
    }};

    for (const auto& [key, output] : selection.Outputs) {
        bool on_demand {packs.contains(output.Pack) && IsClientResourcePath(output.Path)};

        // Mounting order picks the provider of a shared path, so none of its copies may be missing
        on_demand = on_demand && provider_counts.at(output.Path) == 1;

        if (on_demand && output.Kind == BakingOutputKind::Required) {
            on_demand = MatchOnDemandMapData(reference_rules, output);
        }
        if (on_demand) {
            if (auto it {references.find(output.Path)}; it != references.end()) {
                for (const ResourceReference& reference : it->second | std::views::values) {
                    on_demand = MatchOnDemandReference(reference_rules, reference) && on_demand;
                }
            }
        }
        if (!on_demand) {
            install(key);
        }
    }

    auto install_dependencies {[&]() {
        while (!pending.empty()) {
            string key {std::move(pending.front())};
            pending.pop_front();

            if (auto it {dependencies.find(key)}; it != dependencies.end()) {
                for (const string& dependency : it->second) {
                    install(dependency);
                }
            }
        }
    }};

    install_dependencies();

    for (const OnDemandReferenceRule& rule : reference_rules) {
        FO_VERIFY_AND_THROW(rule.Used, "On-demand reference matches no resource of the on-demand packs", rule.Source);
    }

    // What no listed owner needs would never be asked for, however harmless its references are
    set<string> owner_types {rules.OnDemandOwners.begin(), rules.OnDemandOwners.end()};
    set<string> owned {};
    deque<string> owned_pending {};

    auto own {[&](const string& key) {
        if (!installed.contains(key) && owned.emplace(key).second) {
            owned_pending.emplace_back(key);
        }
    }};

    for (const auto& [key, output] : selection.Outputs) {
        for (const string& type : GetResourceOwners(output, references) | std::views::keys) {
            if (owner_types.contains(type)) {
                own(key);
            }
        }
    }

    while (!owned_pending.empty()) {
        string key {std::move(owned_pending.front())};
        owned_pending.pop_front();

        if (auto it {dependencies.find(key)}; it != dependencies.end()) {
            for (const string& dependency : it->second) {
                own(dependency);
            }
        }
    }

    for (const string& key : selection.Outputs | std::views::keys) {
        if (!owned.contains(key)) {
            install(key);
        }
    }

    install_dependencies();

    for (const auto& [key, output] : selection.Outputs) {
        if (installed.contains(key)) {
            continue;
        }

        selection.OnDemand.emplace(key);

        for (const pair<string, string>& owner : GetResourceOwners(output, references)) {
            selection.OnDemandOwners[owner].emplace(key);
        }
        if (auto it {dependencies.find(key)}; it != dependencies.end()) {
            for (const string& dependency : it->second) {
                if (!installed.contains(dependency)) {
                    selection.OnDemandDependencies[key].emplace(dependency);
                }
            }
        }
    }
}

FO_END_NAMESPACE
