// FOnline Engine
// SPDX-License-Identifier: MIT

#include "OnDemandResources.h"

#include "ResourcePack.h"

FO_BEGIN_NAMESPACE

static void ReadResourceFileHeader(data_reader& reader, uint32_t expected_magic, uint32_t expected_version);
static void VerifyResourceFileEnd(const data_reader& reader);
static void WriteResourceIndices(data_writer& writer, const vector<uint32_t>& indices, size_t resource_count);
static auto ReadResourceIndices(data_reader& reader, size_t resource_count) -> vector<uint32_t>;

auto MakeOnDemandResourceDigest(string_view path, uint64_t size, uint64_t content_hash) -> uint64_t
{
    ResourcePackEntryRef entry {.Path = string {path}, .DecodedSize = size, .FileContentHash = content_hash};
    return ComputeResourcePackContentHash({&entry, 1});
}

auto MakeOnDemandResourceDigests(const OnDemandResourceIndex& index) -> vector<uint64_t>
{
    FO_TRACE_ZONE(FileSystem);

    vector<uint64_t> digests {};
    digests.reserve(index.Resources.size());

    for (const OnDemandResource& resource : index.Resources) {
        digests.emplace_back(MakeOnDemandResourceDigest(resource.Path, resource.Size, resource.ContentHash));
    }

    // Sorted for a lookup by bisection, which also hides the order of the paths behind them
    std::ranges::sort(digests);

    // Each digest stands for one resource on both sides, so two that fell together would swap their payloads
    if (std::ranges::adjacent_find(digests) != digests.end()) {
        throw OnDemandResourcesException("Two on-demand resources have the same digest", digests.size());
    }

    return digests;
}

auto MakeOnDemandResourcesFingerprint(const vector<uint64_t>& digests) noexcept -> uint64_t
{
    uint64_t hash {RESOURCE_PACK_HASH_SEED};

    for (uint64_t digest : digests) {
        for (int32_t shift {0}; shift < 64; shift += 8) {
            hash = (hash ^ ((digest >> shift) & 0xFF)) * RESOURCE_PACK_HASH_PRIME;
        }
    }

    return hash;
}

auto EncodeOnDemandResourceDigests(const vector<uint64_t>& digests) -> vector<uint8_t>
{
    FO_TRACE_ZONE(FileSystem);

    vector<uint8_t> data {};
    data_writer writer {data};
    writer.write<uint32_t>(ON_DEMAND_DIGESTS_MAGIC);
    writer.write<uint32_t>(ON_DEMAND_DIGESTS_VERSION);
    writer.write<uint32_t>(numeric_cast<uint32_t>(digests.size()));

    for (uint64_t digest : digests) {
        writer.write<uint64_t>(digest);
    }

    return data;
}

auto DecodeOnDemandResourceDigests(const_span<uint8_t> data) -> vector<uint64_t>
{
    FO_TRACE_ZONE(FileSystem);

    data_reader reader {data};
    ReadResourceFileHeader(reader, ON_DEMAND_DIGESTS_MAGIC, ON_DEMAND_DIGESTS_VERSION);

    uint32_t count {reader.read<uint32_t>()};
    reader.verify_payload_count(count, sizeof(uint64_t));
    vector<uint64_t> digests {};
    digests.reserve(count);

    for (uint32_t i {0}; i < count; i++) {
        digests.emplace_back(reader.read<uint64_t>());
    }

    if (std::ranges::adjacent_find(digests, std::ranges::greater_equal {}) != digests.end()) {
        throw OnDemandResourcesException("On-demand resource digests are not sorted or repeat", digests.size());
    }

    VerifyResourceFileEnd(reader);
    return digests;
}

auto EncodeOnDemandResourceIndex(const OnDemandResourceIndex& index) -> vector<uint8_t>
{
    FO_TRACE_ZONE(FileSystem);

    vector<uint8_t> data {};
    data_writer writer {data};
    writer.write<uint32_t>(ON_DEMAND_INDEX_MAGIC);
    writer.write<uint32_t>(ON_DEMAND_INDEX_VERSION);

    writer.write<uint32_t>(numeric_cast<uint32_t>(index.Resources.size()));

    for (const OnDemandResource& resource : index.Resources) {
        writer.write_string(resource.Pack);
        writer.write_string(resource.Path);
        writer.write<uint64_t>(resource.Size);
        writer.write<uint64_t>(resource.ContentHash);
        WriteResourceIndices(writer, resource.Dependencies, index.Resources.size());
    }

    writer.write<uint32_t>(numeric_cast<uint32_t>(index.Owners.size()));

    for (const OnDemandResourceOwner& owner : index.Owners) {
        writer.write_string(owner.Type);
        writer.write_string(owner.Id);
        WriteResourceIndices(writer, owner.Resources, index.Resources.size());
    }

    return data;
}

auto DecodeOnDemandResourceIndex(const_span<uint8_t> data) -> OnDemandResourceIndex
{
    FO_TRACE_ZONE(FileSystem);

    data_reader reader {data};
    ReadResourceFileHeader(reader, ON_DEMAND_INDEX_MAGIC, ON_DEMAND_INDEX_VERSION);

    // Two empty strings and an empty list, the shortest form of either record
    constexpr size_t min_owner_size {sizeof(uint32_t) * 3};
    constexpr size_t min_resource_size {min_owner_size + sizeof(uint64_t) * 2};

    OnDemandResourceIndex index {};
    uint32_t resource_count {reader.read<uint32_t>()};
    reader.verify_payload_count(resource_count, min_resource_size);
    index.Resources.reserve(resource_count);

    for (uint32_t i {0}; i < resource_count; i++) {
        OnDemandResource resource {};
        resource.Pack = reader.read_string();
        resource.Path = reader.read_string();
        resource.Size = reader.read<uint64_t>();
        resource.ContentHash = reader.read<uint64_t>();
        resource.Dependencies = ReadResourceIndices(reader, resource_count);
        index.Resources.emplace_back(std::move(resource));
    }

    uint32_t owner_count {reader.read<uint32_t>()};
    reader.verify_payload_count(owner_count, min_owner_size);
    index.Owners.reserve(owner_count);

    for (uint32_t i {0}; i < owner_count; i++) {
        OnDemandResourceOwner owner {};
        owner.Type = reader.read_string();
        owner.Id = reader.read_string();
        owner.Resources = ReadResourceIndices(reader, resource_count);
        index.Owners.emplace_back(std::move(owner));
    }

    VerifyResourceFileEnd(reader);
    return index;
}

static void ReadResourceFileHeader(data_reader& reader, uint32_t expected_magic, uint32_t expected_version)
{
    uint32_t magic {reader.read<uint32_t>()};
    uint32_t version {reader.read<uint32_t>()};

    if (magic != expected_magic) {
        throw OnDemandResourcesException("Not an on-demand resource file", magic, expected_magic);
    }
    if (version != expected_version) {
        throw OnDemandResourcesException("Unsupported on-demand resource file version", version, expected_version);
    }
}

static void VerifyResourceFileEnd(const data_reader& reader)
{
    if (reader.get_unread_size() != 0) {
        throw OnDemandResourcesException("On-demand resource file has trailing data", reader.get_unread_size());
    }
}

static void WriteResourceIndices(data_writer& writer, const vector<uint32_t>& indices, size_t resource_count)
{
    writer.write<uint32_t>(numeric_cast<uint32_t>(indices.size()));

    for (uint32_t index : indices) {
        FO_VERIFY_AND_THROW(index < resource_count, "On-demand resource index names an unknown resource", index, resource_count);
        writer.write<uint32_t>(index);
    }
}

static auto ReadResourceIndices(data_reader& reader, size_t resource_count) -> vector<uint32_t>
{
    uint32_t count {reader.read<uint32_t>()};
    reader.verify_payload_count(count, sizeof(uint32_t));
    vector<uint32_t> indices {};
    indices.reserve(count);

    for (uint32_t i {0}; i < count; i++) {
        uint32_t index {reader.read<uint32_t>()};

        if (index >= resource_count) {
            throw OnDemandResourcesException("On-demand resource index names an unknown resource", index, resource_count);
        }

        indices.emplace_back(index);
    }

    return indices;
}

FO_END_NAMESPACE
