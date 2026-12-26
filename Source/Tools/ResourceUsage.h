// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "OnDemandResources.h"

FO_BEGIN_NAMESPACE

class FileSystem;
class Properties;

enum class BakingOutputKind : uint8_t
{
    Required,
    Resource,
};

struct ResourceOutput
{
    string Pack {};
    string Path {};
    string Baker {};
    BakingOutputKind Kind {};
};

// The property that names a resource. An entity placed on a map also carries the map, which then owns the reference
struct ResourceReference
{
    string Map {};
    string Type {};
    string Id {};
    string Property {};
    bool Concealed {}; // Players do not see it on entering the map, so what the map needs does not tell them of it
};

struct ResourceSelectionRules
{
    bool FilterResources {};
    vector<string> OnDemandPacks {};
    vector<string> OnDemandReferences {};
    vector<string> OnDemandOwners {}; // Owner types somebody asks content for; what none of them needs stays installed
};

// Outputs are keyed by pack and path, "Pack/Path"
struct ResourceSelection
{
    set<string> Packs {};
    map<string, ResourceOutput> Outputs {};
    map<string, set<string>> Reasons {};
    set<string> OnDemand {};
    map<string, set<string>> OnDemandDependencies {};
    map<pair<string, string>, set<string>> OnDemandOwners {};
};

using ResourceContentReader = function<vector<uint8_t>(const ResourceOutput& output)>;

class ResourceUsage final
{
public:
    using OutputAvailable = function<bool(const ResourceOutput&)>;
    using Dependencies = function<vector<string>(const ResourceOutput&)>;

    [[nodiscard]] auto GetOutputs() const -> vector<ResourceOutput>;

    void RegisterPack(string_view pack);
    void RegisterOutput(string_view pack, string_view path, string_view baker, BakingOutputKind kind);
    void AddReference(string_view path, string_view reason, const ResourceReference& reference = {});
    // The holder names the entity, the property is filled in here
    void AddProperties(const Properties& properties, const ResourceReference& holder);
    void CollectReferences(const FileSystem& resources);
    auto Select(const ResourceSelectionRules& rules, const OutputAvailable& available, const Dependencies& dependencies) const -> ResourceSelection;

private:
    mutable mutex _locker {};
    set<string> _packs FO_TSA_GUARDED_BY(_locker) {};
    map<string, ResourceOutput> _outputs FO_TSA_GUARDED_BY(_locker) {};
    map<string, map<string, ResourceReference>> _references FO_TSA_GUARDED_BY(_locker) {};
};

// Throws on a malformed rule. The bake calls it before any work, since the rules themselves apply only at its end
void VerifyResourceSelectionRules(const ResourceSelectionRules& rules);
auto MakeResourceUsageManifest(const ResourceSelection& selection, string_view build_hash, string_view config_hash) -> string;
auto MakeOnDemandResourceIndex(const ResourceSelection& selection, const ResourceContentReader& read_content) -> OnDemandResourceIndex;

FO_END_NAMESPACE
