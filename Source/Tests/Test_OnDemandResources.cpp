// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "OnDemandResources.h"
#include "ResourcePack.h"

FO_BEGIN_NAMESPACE

static auto MakeOnDemandTestIndex() -> OnDemandResourceIndex
{
    OnDemandResourceIndex index {};
    index.Resources.emplace_back(OnDemandResource {.Pack = "Art", .Path = "Wall.fofrm", .Size = 100, .ContentHash = 11, .Dependencies = {1}});
    index.Resources.emplace_back(OnDemandResource {.Pack = "Art", .Path = "Wall.png", .Size = 5000000000, .ContentHash = 22});
    index.Resources.emplace_back(OnDemandResource {.Pack = "Maps", .Path = "Town.fomap-bin-client", .Size = 300, .ContentHash = 33});
    index.Owners.emplace_back(OnDemandResourceOwner {.Type = "Item", .Id = "Wall", .Resources = {0}});
    index.Owners.emplace_back(OnDemandResourceOwner {.Type = string {ON_DEMAND_MAP_OWNER}, .Id = "Town", .Resources = {0, 2}});
    return index;
}

TEST_CASE("OnDemandResourceIndexRoundTrip")
{
    OnDemandResourceIndex source {MakeOnDemandTestIndex()};
    OnDemandResourceIndex index {DecodeOnDemandResourceIndex(EncodeOnDemandResourceIndex(source))};

    REQUIRE(index.Resources.size() == source.Resources.size());

    for (size_t i {0}; i < index.Resources.size(); i++) {
        CHECK(index.Resources[i].Pack == source.Resources[i].Pack);
        CHECK(index.Resources[i].Path == source.Resources[i].Path);
        CHECK(index.Resources[i].Size == source.Resources[i].Size);
        CHECK(index.Resources[i].ContentHash == source.Resources[i].ContentHash);
        CHECK(index.Resources[i].Dependencies == source.Resources[i].Dependencies);
    }

    REQUIRE(index.Owners.size() == source.Owners.size());

    for (size_t i {0}; i < index.Owners.size(); i++) {
        CHECK(index.Owners[i].Type == source.Owners[i].Type);
        CHECK(index.Owners[i].Id == source.Owners[i].Id);
        CHECK(index.Owners[i].Resources == source.Owners[i].Resources);
    }

    OnDemandResourceIndex empty {DecodeOnDemandResourceIndex(EncodeOnDemandResourceIndex({}))};
    CHECK(empty.Resources.empty());
    CHECK(empty.Owners.empty());
}

TEST_CASE("OnDemandResourceIndexRejectsDamage")
{
    vector<uint8_t> data {EncodeOnDemandResourceIndex(MakeOnDemandTestIndex())};

    SECTION("EveryTruncation")
    {
        for (size_t size {0}; size < data.size(); size++) {
            CHECK_THROWS(DecodeOnDemandResourceIndex(const_span<uint8_t> {data.data(), size}));
        }
    }
    SECTION("TrailingData")
    {
        data.emplace_back(uint8_t {0});
        CHECK_THROWS_AS(DecodeOnDemandResourceIndex(data), OnDemandResourcesException);
    }
    SECTION("ForeignFileAndUnknownVersion")
    {
        vector<uint8_t> foreign {data};
        foreign[0] ^= uint8_t {0xFF};
        CHECK_THROWS_AS(DecodeOnDemandResourceIndex(foreign), OnDemandResourcesException);
        data[4]++;
        CHECK_THROWS_AS(DecodeOnDemandResourceIndex(data), OnDemandResourcesException);
    }
    SECTION("UnknownResourceIndex")
    {
        // The last word is the map owner's second resource
        data[data.size() - 4] = uint8_t {3};
        CHECK_THROWS_AS(DecodeOnDemandResourceIndex(data), OnDemandResourcesException);
    }
}

TEST_CASE("OnDemandResourceIndexRefusesToWriteUnknownResources")
{
    OnDemandResourceIndex index {MakeOnDemandTestIndex()};
    index.Owners.front().Resources.emplace_back(3);
    CHECK_THROWS(EncodeOnDemandResourceIndex(index));
}

TEST_CASE("OnDemandResourceDigestsProveIdentityWithoutNames")
{
    OnDemandResourceIndex index {MakeOnDemandTestIndex()};
    vector<uint64_t> digests {MakeOnDemandResourceDigests(index)};
    REQUIRE(digests.size() == 3);
    CHECK(std::ranges::is_sorted(digests));
    CHECK(DecodeOnDemandResourceDigests(EncodeOnDemandResourceDigests(digests)) == digests);
    CHECK(DecodeOnDemandResourceDigests(EncodeOnDemandResourceDigests({})).empty());

    // Every part of the identity counts: another name, size or content is another resource
    CHECK(std::ranges::binary_search(digests, MakeOnDemandResourceDigest("Wall.fofrm", 100, 11)));
    CHECK_FALSE(std::ranges::binary_search(digests, MakeOnDemandResourceDigest("Wall.png", 100, 11)));
    CHECK_FALSE(std::ranges::binary_search(digests, MakeOnDemandResourceDigest("Wall.fofrm", 101, 11)));
    CHECK_FALSE(std::ranges::binary_search(digests, MakeOnDemandResourceDigest("Wall.fofrm", 100, 12)));

    // One pack entry hashed as the pack catalogs do it, so a downloaded pack proves its entries the same way
    ResourcePackEntryRef entry {.Path = "Wall.fofrm", .DecodedSize = 100, .FileContentHash = 11};
    CHECK(MakeOnDemandResourceDigest("Wall.fofrm", 100, 11) == ComputeResourcePackContentHash({&entry, 1}));

    vector<uint8_t> data {EncodeOnDemandResourceDigests(digests)};

    for (size_t size {0}; size < data.size(); size++) {
        CHECK_THROWS(DecodeOnDemandResourceDigests(const_span<uint8_t> {data.data(), size}));
    }

    data.emplace_back(uint8_t {0});
    CHECK_THROWS_AS(DecodeOnDemandResourceDigests(data), OnDemandResourcesException);
    CHECK_THROWS_AS(DecodeOnDemandResourceDigests(EncodeOnDemandResourceDigests({2, 1})), OnDemandResourcesException);
    CHECK_THROWS_AS(DecodeOnDemandResourceDigests(EncodeOnDemandResourceIndex(index)), OnDemandResourcesException);
}

FO_END_NAMESPACE
