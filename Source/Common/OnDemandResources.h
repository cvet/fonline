// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(OnDemandResourcesException);

constexpr uint32_t ON_DEMAND_INDEX_MAGIC {0x444F4F46}; // "FOOD"
constexpr uint32_t ON_DEMAND_INDEX_VERSION {1};

// Written beside the baked packs and kept on the server: it names every resource a client has not received yet
constexpr string_view ON_DEMAND_INDEX_FILE_NAME {"Resources.ondemand"};
// Directory of a server package with the index and the packs clients do not install
constexpr string_view ON_DEMAND_PACKS_SUBDIR {"OnDemand"};

// Travels to clients inside the metadata pack: an unordered proof of what the build holds, without a single name
constexpr uint32_t ON_DEMAND_DIGESTS_MAGIC {0x47444F46}; // "FODG"
constexpr uint32_t ON_DEMAND_DIGESTS_VERSION {1};
constexpr string_view ON_DEMAND_DIGESTS_FILE_NAME {"Resources.ondemand-digests"};

// What a client tells about one resource
enum class OnDemandResourceState : uint8_t
{
    Held,
    Unusable, // Refused or damaged, so it is needed again
    Dropped, // Gone for lack of memory after it has served, so it is needed again only with its next use
};

// Owner type of everything a map needs: its own prototype and the entities placed on it in plain sight
constexpr string_view ON_DEMAND_MAP_OWNER {"Map"};

struct OnDemandResource
{
    string Pack {};
    string Path {};
    uint64_t Size {}; // Decoded, as the pack catalogs count it
    uint64_t ContentHash {};
    vector<uint32_t> Dependencies {}; // Indices of the on-demand resources it cannot be used without
};

struct OnDemandResourceOwner
{
    string Type {};
    string Id {};
    vector<uint32_t> Resources {}; // Indices of the resources it names itself, without their dependencies
};

struct OnDemandResourceIndex
{
    vector<OnDemandResource> Resources {};
    vector<OnDemandResourceOwner> Owners {};
};

// The identity of one build's resource: a payload from anywhere else is used only when it carries the same one
auto MakeOnDemandResourceDigest(string_view path, uint64_t size, uint64_t content_hash) -> uint64_t;
auto MakeOnDemandResourceDigests(const OnDemandResourceIndex& index) -> vector<uint64_t>;
// Two sides that count the resources of a build by the positions of these digests compare it first
auto MakeOnDemandResourcesFingerprint(const vector<uint64_t>& digests) noexcept -> uint64_t;
auto EncodeOnDemandResourceDigests(const vector<uint64_t>& digests) -> vector<uint8_t>;
auto DecodeOnDemandResourceDigests(const_span<uint8_t> data) -> vector<uint64_t>;
auto EncodeOnDemandResourceIndex(const OnDemandResourceIndex& index) -> vector<uint8_t>;
auto DecodeOnDemandResourceIndex(const_span<uint8_t> data) -> OnDemandResourceIndex;

FO_END_NAMESPACE
