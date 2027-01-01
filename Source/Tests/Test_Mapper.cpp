// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "ItemFootprint.h"
#include "MapLoader.h"
#include "SpriteGeometryOverlay.h"
#include "Test_ClientEngineHelpers.h"
#include "Test_MapperHelpers.h"

FO_BEGIN_NAMESPACE

using namespace MapperTests;

static_assert(std::is_aggregate_v<MapperEngine::EntityBuf>);

TEST_CASE("MapperEngineClearsTheStartingUpFlagOnceItRuns")
{
    // The client constructor deliberately does not finish start-up, because the mapper keeps coming up
    // through its own body; construction itself proves it, since a second finish would throw
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};

    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    CHECK_FALSE(mapper->IsStartingUp());
}

TEST_CASE("ItemAnimationPhaseRejectsNonFiniteValuesBeforeSpriteInitialization")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};
    auto map {mapper->LoadMapFromText("PhaseValidation", "PhaseValidation.fomap", MakeMapText({}))};
    REQUIRE(map);
    auto proto {mapper->GetProtoItem(mapper->Hashes.to_hashed_string(SCENERY_A))};
    REQUIRE(proto);
    auto item {safe_alloc::make_refcounted<ItemHexView>(map.as_ptr(), ident_t {123}, proto)};

    REQUIRE_NOTHROW(item->SetAnimPhase(0.5f));
    CHECK_THROWS(item->SetAnimPhase(std::numeric_limits<float32_t>::quiet_NaN()));
    CHECK_THROWS(item->SetAnimPhase(std::numeric_limits<float32_t>::infinity()));
    CHECK_THROWS(item->SetAnimPhase(-std::numeric_limits<float32_t>::infinity()));
    CHECK_NOTHROW(item->SetAnimPhase(0.25f));
}

TEST_CASE("ItemAnimationRejectedPhaseDoesNotBreakSpriteRefresh")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources({}, true), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};
    auto map_proto {safe_alloc::make_refcounted<ProtoMap>(mapper->Hashes.to_hashed_string("PhaseMap"), mapper->GetPropertyRegistrar("Map"))};
    map_proto->SetSize(msize {32, 32});
    map_proto->SetWorkHex(mpos {5, 5});
    auto map {safe_alloc::make_refcounted<MapView>(mapper.as_ptr(), ident_t {9001}, map_proto.as_ptr(), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    ProtoItem item_proto {mapper->Hashes.to_hashed_string("PhaseItem"), mapper->GetPropertyRegistrar("Item")};
    item_proto.SetPicMap(mapper->Hashes.to_hashed_string(TILE_PICTURE));
    auto item {safe_alloc::make_refcounted<ItemHexView>(map.as_ptr(), ident_t {123}, make_ptr(&item_proto))};
    item->Init();
    REQUIRE(dynamic_cast<const SpriteSheet*>(item->GetAnim().get()) != nullptr);
    item->SetAnimPhase(0.25f);
    REQUIRE(item->GetAnim()->GetPhase() == Catch::Approx(0.25f));

    CHECK_THROWS(item->SetAnimPhase(std::numeric_limits<float32_t>::quiet_NaN()));
    REQUIRE_NOTHROW(item->RefreshAnim());
    CHECK(item->GetAnim()->GetPhase() == Catch::Approx(0.25f));
}

TEST_CASE("MapperMultihexMeshMerge")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};

    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    hstring tile_a {mapper->Hashes.to_hashed_string(TILE_A)};
    hstring tile_b {mapper->Hashes.to_hashed_string(TILE_B)};

    REQUIRE(mapper->GetProtoItem(tile_a));
    REQUIRE(mapper->GetProtoItem(tile_b));
    REQUIRE(mapper->GetProtoItem(tile_a)->GetMultihexGeneration() == MultihexGenerationType::SameSibling);

    SECTION("Coalesces an adjacent block into one multihex-mesh item")
    {
        // A horizontal run of four clean TileA tiles
        string body {};

        for (int32_t i {0}; i < 4; i++) {
            body += MakeItemBlock(10 + i, TILE_A, 5 + i, 5);
        }

        auto map {mapper->LoadMapFromText("CoalesceMap", "CoalesceMap.fomap", MakeMapText(body))};
        REQUIRE(map);

        REQUIRE(CountItemsOfProto(map, tile_a) == 1);

        nptr<const ItemHexView> survivor {};

        for (const auto& item : map->GetItems()) {
            if (item->GetProtoId() == tile_a) {
                survivor = item;
            }
        }

        REQUIRE(survivor);
        CHECK(survivor->IsNonEmptyMultihexMesh());

        auto covered {CollectMeshHexes(survivor)};
        REQUIRE(covered.size() == 4);
        CHECK(covered[0] == mpos {5, 5});
        CHECK(covered[1] == mpos {6, 5});
        CHECK(covered[2] == mpos {7, 5});
        CHECK(covered[3] == mpos {8, 5});
    }

    SECTION("Origin is normalized to the hex_less-smallest covered hex and mesh is sorted")
    {
        // Authoring order intentionally does not start at the smallest hex
        string body {};
        body += MakeItemBlock(30, TILE_A, 8, 5);
        body += MakeItemBlock(31, TILE_A, 6, 5);
        body += MakeItemBlock(32, TILE_A, 7, 5);
        body += MakeItemBlock(33, TILE_A, 5, 5);

        auto map {mapper->LoadMapFromText("NormalizeMap", "NormalizeMap.fomap", MakeMapText(body))};
        REQUIRE(map);
        REQUIRE(CountItemsOfProto(map, tile_a) == 1);

        nptr<const ItemHexView> survivor {};

        for (const auto& item : map->GetItems()) {
            if (item->GetProtoId() == tile_a) {
                survivor = item;
            }
        }

        REQUIRE(survivor);

        auto covered {CollectMeshHexes(survivor)};
        REQUIRE(covered.size() == 4);

        // Origin is the smallest covered hex
        CHECK(survivor->GetHex() == covered.front());
        CHECK(survivor->GetHex() == mpos {5, 5});

        // The stored mesh (origin + remaining covered hexes) is sorted by hex_less
        const auto& mesh {survivor->GetMultihexMesh()};
        REQUIRE(!mesh.empty());
        CHECK(std::ranges::is_sorted(mesh, HexLess));
        CHECK(HexLess(survivor->GetHex(), mesh.front()));
    }

    SECTION("Physical-only mesh retains its single sprite origin during normalization and save")
    {
        string props {"MultihexGeneration = None\nDrawMultihexMesh = False\nOffset = 7 -9\nMultihexMesh = \"6 5\" \"7 6\""};
        auto map {mapper->LoadMapFromText("PhysicalMesh", "PhysicalMesh.fomap", MakeMapText(MakeItemBlock(50, TILE_A, 8, 5, props)))};
        REQUIRE(map);
        REQUIRE(map->GetItems().size() == 1);

        auto item {map->GetItems().front().as_ptr()};
        CHECK(item->GetHex() == mpos {8, 5});
        CHECK(item->GetOffset().x == 7);
        CHECK(item->GetOffset().y == -9);
        CHECK(CollectMeshHexes(item) == vector<mpos> {{6, 5}, {8, 5}, {7, 6}});

        size_t extra_merges {mapper->MergeItemsToMultihexMeshes(map)};
        CHECK(extra_merges == 0);
        CHECK(item->GetHex() == mpos {8, 5});

        string saved {map->SaveToText("PhysicalMeshSaved")};
        auto reloaded {mapper->LoadMapFromText("PhysicalMeshSaved", "PhysicalMeshSaved.fomap", saved)};
        REQUIRE(reloaded);
        REQUIRE(reloaded->GetItems().size() == 1);
        CHECK(reloaded->GetItems().front()->GetHex() == mpos {8, 5});
        CHECK(reloaded->GetItems().front()->GetOffset() == item->GetOffset());
        CHECK(CollectMeshHexes(reloaded->GetItems().front()) == CollectMeshHexes(item));
    }

    SECTION("Idempotent: re-running the merge changes nothing")
    {
        string body {};

        for (int32_t i {0}; i < 4; i++) {
            body += MakeItemBlock(40 + i, TILE_A, 5 + i, 5);
        }

        auto map {mapper->LoadMapFromText("IdempotentMap", "IdempotentMap.fomap", MakeMapText(body))};
        REQUIRE(map);
        REQUIRE(CountItemsOfProto(map, tile_a) == 1);

        nptr<const ItemHexView> survivor {};

        for (const auto& item : map->GetItems()) {
            if (item->GetProtoId() == tile_a) {
                survivor = item;
            }
        }

        REQUIRE(survivor);

        auto origin_before {survivor->GetHex()};
        auto covered_before {CollectMeshHexes(survivor)};

        // LoadMapFromText already runs the merge twice (the second call asserts idempotency); run it once
        // more directly to lock that the public entry point is a fixed point on an already-merged map
        size_t extra_merges {mapper->MergeItemsToMultihexMeshes(map)};
        CHECK(extra_merges == 0);

        REQUIRE(CountItemsOfProto(map, tile_a) == 1);
        CHECK(survivor->GetHex() == origin_before);
        CHECK(CollectMeshHexes(survivor) == covered_before);
    }

    SECTION("Different protos do not merge")
    {
        string body {};
        body += MakeItemBlock(50, TILE_A, 5, 5);
        body += MakeItemBlock(51, TILE_B, 6, 5);

        auto map {mapper->LoadMapFromText("CrossProtoMap", "CrossProtoMap.fomap", MakeMapText(body))};
        REQUIRE(map);

        CHECK(CountItemsOfProto(map, tile_a) == 1);
        CHECK(CountItemsOfProto(map, tile_b) == 1);

        for (const auto& item : map->GetItems()) {
            CHECK_FALSE(item->IsNonEmptyMultihexMesh());
        }
    }

    SECTION("Tiles with differing modified data are not merged together")
    {
        // Neither tile is clean and their data differs, so they stay apart: merging two non-clean items requires
        // identical data
        string body {};
        body += MakeItemBlock(60, TILE_A, 5, 5, "LightDistance = 7");
        body += MakeItemBlock(61, TILE_A, 6, 5, "LightDistance = 9");

        auto map {mapper->LoadMapFromText("ModifiedPairMap", "ModifiedPairMap.fomap", MakeMapText(body))};
        REQUIRE(map);

        REQUIRE(CountItemsOfProto(map, tile_a) == 2);

        for (const auto& item : map->GetItems()) {
            if (item->GetProtoId() == tile_a) {
                CHECK_FALSE(item->IsNonEmptyMultihexMesh());
            }
        }
    }

    SECTION("Current behavior: a clean tile next to a modified tile still coalesces")
    {
        // Locks the surprising rule that a clean source merges into any same-proto target, so one modified tile
        // among clean ones is not kept separate and its authored data is dropped
        string body {};
        body += MakeItemBlock(70, TILE_A, 5, 5);
        body += MakeItemBlock(71, TILE_A, 6, 5);
        body += MakeItemBlock(72, TILE_A, 7, 5);
        body += MakeItemBlock(73, TILE_A, 8, 5, "LightDistance = 7");

        auto map {mapper->LoadMapFromText("CleanPlusModifiedMap", "CleanPlusModifiedMap.fomap", MakeMapText(body))};
        REQUIRE(map);

        REQUIRE(CountItemsOfProto(map, tile_a) == 1);

        nptr<const ItemHexView> survivor {};

        for (const auto& item : map->GetItems()) {
            if (item->GetProtoId() == tile_a) {
                survivor = item;
            }
        }

        REQUIRE(survivor);
        CHECK(survivor->IsNonEmptyMultihexMesh());
        CHECK(CollectMeshHexes(survivor).size() == 4);
    }

    SECTION("Two disjoint clusters stay separate")
    {
        string body {};
        // Cluster 1 near the top-left
        body += MakeItemBlock(70, TILE_A, 3, 3);
        body += MakeItemBlock(71, TILE_A, 4, 3);
        // Cluster 2 far away so the two never touch as neighbors
        body += MakeItemBlock(72, TILE_A, 20, 20);
        body += MakeItemBlock(73, TILE_A, 21, 20);

        auto map {mapper->LoadMapFromText("DisjointMap", "DisjointMap.fomap", MakeMapText(body))};
        REQUIRE(map);

        REQUIRE(CountItemsOfProto(map, tile_a) == 2);

        int32_t mesh_items {0};

        for (const auto& item : map->GetItems()) {
            if (item->GetProtoId() == tile_a) {
                CHECK(item->IsNonEmptyMultihexMesh());
                CHECK(CollectMeshHexes(item).size() == 2);
                mesh_items++;
            }
        }

        CHECK(mesh_items == 2);
    }

    SECTION("Path-dependent: a clean bridge collapses a modified..modified chain into one clean mesh")
    {
        // A naive flood-fill would merge this line too but pick a different survivor: here clean middle tiles
        // bridge two modified ends and the clean proto data wins, which is exactly what must not change
        string body {};
        body += MakeItemBlock(200, TILE_A, 5, 5, "LightDistance = 3");
        body += MakeItemBlock(201, TILE_A, 6, 5);
        body += MakeItemBlock(202, TILE_A, 7, 5);
        body += MakeItemBlock(203, TILE_A, 8, 5, "LightDistance = 9");

        auto map {mapper->LoadMapFromText("ModChainAsc", "ModChainAsc.fomap", MakeMapText(body))};
        REQUIRE(map);

        auto survivors {CollectSurvivors(map, tile_a)};
        REQUIRE(survivors.size() == 1);
        CHECK(survivors[0].Origin == mpos {5, 5});
        CHECK(survivors[0].LightDistance == 0);
        CHECK(survivors[0].Covered == vector<mpos> {{5, 5}, {6, 5}, {7, 5}, {8, 5}});
    }

    SECTION("Path-dependent: a modified tile bridged by clean neighbors is absorbed (clean - modified - clean)")
    {
        string body {};
        body += MakeItemBlock(210, TILE_A, 5, 5);
        body += MakeItemBlock(211, TILE_A, 6, 5, "LightDistance = 4");
        body += MakeItemBlock(212, TILE_A, 7, 5);

        auto map {mapper->LoadMapFromText("CleanModClean", "CleanModClean.fomap", MakeMapText(body))};
        REQUIRE(map);

        auto survivors {CollectSurvivors(map, tile_a)};
        REQUIRE(survivors.size() == 1);
        CHECK(survivors[0].Origin == mpos {5, 5});
        CHECK(survivors[0].LightDistance == 0);
        CHECK(survivors[0].Covered == vector<mpos> {{5, 5}, {6, 5}, {7, 5}});
    }

    SECTION("Path-dependent: modified..clean..modified collapse is id-order independent")
    {
        // The same chain with the id order reversed, so the per-step merge direction differs: an identical result
        // is what proves the optimization stayed insensitive to authoring order
        string body {};
        body += MakeItemBlock(220, TILE_A, 5, 5, "LightDistance = 3");
        body += MakeItemBlock(223, TILE_A, 6, 5);
        body += MakeItemBlock(222, TILE_A, 7, 5);
        body += MakeItemBlock(221, TILE_A, 8, 5, "LightDistance = 9");

        auto map {mapper->LoadMapFromText("ModChainModLowIds", "ModChainModLowIds.fomap", MakeMapText(body))};
        REQUIRE(map);

        auto survivors {CollectSurvivors(map, tile_a)};
        REQUIRE(survivors.size() == 1);
        CHECK(survivors[0].Origin == mpos {5, 5});
        CHECK(survivors[0].LightDistance == 0);
        CHECK(survivors[0].Covered == vector<mpos> {{5, 5}, {6, 5}, {7, 5}, {8, 5}});
    }

    SECTION("Modified data partitions a run that no clean tile bridges (modified X - X - Y)")
    {
        // Two tiles share authored data and merge while the third differs with no clean tile to bridge it, which
        // a pure proto-adjacency flood-fill would over-merge into one mesh
        string body {};
        body += MakeItemBlock(230, TILE_A, 5, 5, "LightDistance = 5");
        body += MakeItemBlock(231, TILE_A, 6, 5, "LightDistance = 5");
        body += MakeItemBlock(232, TILE_A, 7, 5, "LightDistance = 8");

        auto map {mapper->LoadMapFromText("ModXModXModY", "ModXModXModY.fomap", MakeMapText(body))};
        REQUIRE(map);

        auto survivors {CollectSurvivors(map, tile_a)};
        REQUIRE(survivors.size() == 2);

        CHECK(survivors[0].Origin == mpos {5, 5});
        CHECK(survivors[0].LightDistance == 5);
        CHECK(survivors[0].Covered == vector<mpos> {{5, 5}, {6, 5}});

        CHECK(survivors[1].Origin == mpos {7, 5});
        CHECK(survivors[1].LightDistance == 8);
        CHECK(survivors[1].Covered == vector<mpos> {{7, 5}});
    }

    SECTION("Large solid block coalesces and loads")
    {
        // Solid 24x24 block of clean TileA tiles; pins the result shape for the perf optimization
        constexpr int32_t block {24};
        constexpr int32_t origin {3};

        string body {};
        int32_t id {100};

        for (int32_t y {0}; y < block; y++) {
            for (int32_t x {0}; x < block; x++) {
                body += MakeItemBlock(id++, TILE_A, origin + x, origin + y);
            }
        }

        auto map {mapper->LoadMapFromText("LargeBlockMap", "LargeBlockMap.fomap", MakeMapText(body, 64))};
        REQUIRE(map);

        // Current behavior: an adjacency-connected block collapses into a single multihex-mesh item
        REQUIRE(CountItemsOfProto(map, tile_a) == 1);

        nptr<const ItemHexView> survivor {};

        for (const auto& item : map->GetItems()) {
            if (item->GetProtoId() == tile_a) {
                survivor = item;
            }
        }

        REQUIRE(survivor);

        auto covered {CollectMeshHexes(survivor)};
        CHECK(covered.size() == numeric_cast<size_t>(block) * block);
        CHECK(survivor->GetHex() == mpos {origin, origin});
    }
}

TEST_CASE("MapperAnyUniqueMeshMerge")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};

    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    hstring tile_u {mapper->Hashes.to_hashed_string(TILE_U)};

    REQUIRE(mapper->GetProtoItem(tile_u));
    REQUIRE(mapper->GetProtoItem(tile_u)->GetMultihexGeneration() == MultihexGenerationType::AnyUnique);

    SECTION("Non-adjacent clean tiles merge into one mesh despite no adjacency")
    {
        string body {};
        body += MakeItemBlock(300, TILE_U, 3, 3);
        body += MakeItemBlock(301, TILE_U, 20, 20);
        body += MakeItemBlock(302, TILE_U, 5, 25);

        auto map {mapper->LoadMapFromText("U_NonAdjacentClean", "U_NonAdjacentClean.fomap", MakeMapText(body))};
        REQUIRE(map);

        auto survivors {CollectSurvivors(map, tile_u)};
        REQUIRE(survivors.size() == 1);
        CHECK(survivors[0].Id == 300); // lowest id wins
        CHECK(survivors[0].Origin == mpos {3, 3});
        CHECK(survivors[0].LightDistance == 0);
        // hex_less is y-major: (3,3) then (20,20) then (5,25)
        CHECK(survivors[0].Covered == vector<mpos> {{3, 3}, {20, 20}, {5, 25}});
    }

    SECTION("Scattered tiles partition by per-item data, each group collapsing into its lowest id")
    {
        string body {};
        body += MakeItemBlock(310, TILE_U, 2, 2);
        body += MakeItemBlock(311, TILE_U, 10, 2, "LightDistance = 7");
        body += MakeItemBlock(312, TILE_U, 2, 10);
        body += MakeItemBlock(313, TILE_U, 25, 25, "LightDistance = 7");
        body += MakeItemBlock(314, TILE_U, 18, 4, "LightDistance = 9");

        auto map {mapper->LoadMapFromText("U_MixedScatter", "U_MixedScatter.fomap", MakeMapText(body))};
        REQUIRE(map);

        auto survivors {CollectSurvivors(map, tile_u)};
        REQUIRE(survivors.size() == 3);

        // Clean group (310 + 312)
        CHECK(survivors[0].Id == 310);
        CHECK(survivors[0].Origin == mpos {2, 2});
        CHECK(survivors[0].LightDistance == 0);
        CHECK(survivors[0].Covered == vector<mpos> {{2, 2}, {2, 10}});

        // LightDistance == 7 group (311 + 313)
        CHECK(survivors[1].Id == 311);
        CHECK(survivors[1].Origin == mpos {10, 2});
        CHECK(survivors[1].LightDistance == 7);
        CHECK(survivors[1].Covered == vector<mpos> {{10, 2}, {25, 25}});

        // Lone LightDistance == 9 tile (314)
        CHECK(survivors[2].Id == 314);
        CHECK(survivors[2].Origin == mpos {18, 4});
        CHECK(survivors[2].LightDistance == 9);
        CHECK(survivors[2].Covered == vector<mpos> {{18, 4}});
    }

    SECTION("Survivor is the lowest-id group member regardless of authoring/position order")
    {
        string body {};
        body += MakeItemBlock(330, TILE_U, 5, 5);
        body += MakeItemBlock(320, TILE_U, 6, 5);
        body += MakeItemBlock(325, TILE_U, 7, 5);

        auto map {mapper->LoadMapFromText("U_ShuffledIds", "U_ShuffledIds.fomap", MakeMapText(body))};
        REQUIRE(map);

        auto survivors {CollectSurvivors(map, tile_u)};
        REQUIRE(survivors.size() == 1);
        CHECK(survivors[0].Id == 320); // lowest id, even though it was authored second and sits at (6,5)
        CHECK(survivors[0].Origin == mpos {5, 5}); // origin normalized to the hex_less-smallest covered hex
        CHECK(survivors[0].LightDistance == 0);
        CHECK(survivors[0].Covered == vector<mpos> {{5, 5}, {6, 5}, {7, 5}});
    }

    SECTION("Different protos and a SameSibling tile never merge into an AnyUnique mesh")
    {
        hstring tile_a {mapper->Hashes.to_hashed_string(TILE_A)};

        string body {};
        body += MakeItemBlock(340, TILE_U, 3, 3);
        body += MakeItemBlock(341, TILE_A, 4, 3); // SameSibling, adjacent - must not join the AnyUnique mesh
        body += MakeItemBlock(342, TILE_U, 6, 3);

        auto map {mapper->LoadMapFromText("U_CrossStrategy", "U_CrossStrategy.fomap", MakeMapText(body))};
        REQUIRE(map);

        auto u_survivors {CollectSurvivors(map, tile_u)};
        REQUIRE(u_survivors.size() == 1);
        CHECK(u_survivors[0].Id == 340);
        CHECK(u_survivors[0].Covered == vector<mpos> {{3, 3}, {6, 3}});

        CHECK(CountItemsOfProto(map, tile_a) == 1);
    }

    SECTION("Idempotent: re-running the merge changes nothing")
    {
        string body {};
        body += MakeItemBlock(350, TILE_U, 2, 2);
        body += MakeItemBlock(351, TILE_U, 9, 9);
        body += MakeItemBlock(352, TILE_U, 4, 12, "LightDistance = 4");
        body += MakeItemBlock(353, TILE_U, 20, 1, "LightDistance = 4");

        auto map {mapper->LoadMapFromText("U_Idempotent", "U_Idempotent.fomap", MakeMapText(body))};
        REQUIRE(map);

        auto before {CollectSurvivors(map, tile_u)};
        size_t extra_merges {mapper->MergeItemsToMultihexMeshes(map)};
        CHECK(extra_merges == 0);
        CHECK(CollectSurvivors(map, tile_u) == before);
    }
}

TEST_CASE("MapperLoadMapResolvesNameAndPath")
{
    auto settings {MakeMapperTestSettings()};

    // Mirror the project's proto-extension order (LastFrontier.fomain), where .foloc precedes .fomap.
    // That ordering is what let a same-stem location file shadow the map file during discovery
    BakerTests::OverrideSetting(settings.Baking.ProtoFileExtensions, vector<string> {"foinfo", "fopro", "foloc", "fomap", "focr", "foitem"});

    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};

    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    // A single-map .fomap and a same-stem .foloc live side by side under a subdirectory, mirroring the
    // real content layout. The .foloc must not shadow the .fomap for either lookup form
    auto maps_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("MapperLoadMapTestMaps")};
    maps_source->AddFile("Gambell/ShadowedMap.foloc", "[ProtoLocation]\n$Name = ShadowedMap\nMapProtos = ShadowedMap\n");
    maps_source->AddFile("Gambell/ShadowedMap.fomap", MakeMapText(MakeItemBlock(10, TILE_A, 5, 5)));
    mapper->MapsFileSys.AddCustomSource(std::move(maps_source));

    hstring expected_proto {mapper->Hashes.to_hashed_string("ShadowedMap")};

    SECTION("Loads by directory-qualified path despite a same-stem location sibling")
    {
        auto map {mapper->LoadMap("Gambell/ShadowedMap")};
        REQUIRE(map);
        CHECK(map->GetProtoId() == expected_proto);
    }

    SECTION("Loads by bare declared map name")
    {
        auto map {mapper->LoadMap("ShadowedMap")};
        REQUIRE(map);
        CHECK(map->GetProtoId() == expected_proto);
    }
}

TEST_CASE("MapperDrawsEditorPanelsHeadlessly")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};

    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    // The inspector needs an explicit property-list provider, independently of the scripting backend
    mapper->OnInspectorProperties.UnsubscribeAll();
    Entity::EventCallbackData inspector_properties {};
    inspector_properties.Callback = [](FuncCallData& call) {
        ptr<void> properties {call.ArgsData[1]};

        for (int32_t index {0}; index < 12; index++) {
            call.Accessor->AddArrayElement(properties, &index);
        }

        int32_t separator {-1};
        call.Accessor->AddArrayElement(properties, &separator);
        return Entity::EventResult::ContinueChain;
    };

    inspector_properties.SubscriptionPtr = reinterpret_cast<uintptr_t>(&mapper);
    mapper->OnInspectorProperties.Subscribe(std::move(inspector_properties));
    auto unsubscribe_inspector {scope_exit([&mapper]() noexcept { mapper->OnInspectorProperties.Unsubscribe(reinterpret_cast<uintptr_t>(&mapper)); })};

    REQUIRE(ImGui::GetCurrentContext() == nullptr);
    ImGuiExt::Init();

    auto destroy_context {scope_exit([]() noexcept {
        safe_call([] {
            if (ImGui::GetCurrentContext() != nullptr) {
                ImGui::DestroyContext();
            }
        });
    })};

    ImGuiIO& io {ImGui::GetIO()};
    io.DisplaySize = ImVec2 {1280.0f, 720.0f};
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;

    // Every editor panel is hidden by default, so opt them all in before drawing
    mapper->WorkspaceWindowVisible = true;
    mapper->ContentWindowVisible = true;
    mapper->CritterAnimationsWindowVisible = true;
    mapper->ScriptCallWindowVisible = true;
    mapper->MapListWindowVisible = true;
    mapper->MapWindowVisible = true;
    mapper->HistoryWindowVisible = true;
    mapper->SettingsWindowVisible = true;
    mapper->InspectorVisible = true;

    // A shown map with everything selected gives the map, content and inspector panels real rows to render:
    // the inspector only lists property lines for a selected entity, so without this it draws an empty frame
    string body {MakeItemBlock(10, TILE_A, 5, 5) + MakeItemBlock(11, TILE_B, 7, 7)};
    auto map {mapper->LoadMapFromText("PanelMap", "PanelMap.fomap", MakeMapText(body))};
    REQUIRE(map);

    mapper->ShowMap(map);
    mapper->SelectAll();
    REQUIRE_FALSE(mapper->SelectedEntities.empty());
    REQUIRE(mapper->GetInspectorEntity());

    // Walk the inspector's property lines and commit an edit so the parse/apply path runs too
    for (int32_t line {0}; line < 4; line++) {
        REQUIRE_NOTHROW(mapper->SelectInspectorPropertyLine(line));
    }

    // Committing an edit runs the text parser and the undo op behind it; the first property rows start at
    // line 3, and a malformed value has to be rejected and rolled back to the initial one
    for (int32_t line {3}; line < 8; line++) {
        mapper->SelectInspectorPropertyLine(line);
        mapper->InspectorSelectedLineValue = "1";
        REQUIRE_NOTHROW(mapper->ApplyInspectorPropertyEdit(mapper->GetInspectorEntity()));
    }

    mapper->SelectInspectorPropertyLine(3);
    mapper->InspectorSelectedLineInitialValue = "0";
    mapper->InspectorSelectedLineValue = "not a value";
    REQUIRE_NOTHROW(mapper->ApplyInspectorPropertyEdit(mapper->GetInspectorEntity()));

    // Structured values go through the token reader, which handles quoting, escapes and nesting
    for (string_view structured_value : {"{ 1 2 3 }", R"("quoted value")", R"({ "a" 1 "b" 2 })", R"("with \"escape\"")", "{ unterminated"}) {
        mapper->SelectInspectorPropertyLine(4);
        mapper->InspectorSelectedLineValue = string {structured_value};
        REQUIRE_NOTHROW(mapper->ApplyInspectorPropertyEdit(mapper->GetInspectorEntity()));
    }

    mapper->SelectInspectorPropertyLine(0);

    // Logging auto-expands tree nodes, so the panel bodies run instead of collapsing to headers
    constexpr int32_t PANEL_FRAMES {8};
    string drawn_text {};

    // Each panel mode shows a different content-window body, so the frames walk through them
    vector<int32_t> panel_modes {MapperEngine::INT_MODE_ITEM, MapperEngine::INT_MODE_TILE, MapperEngine::INT_MODE_CRIT, MapperEngine::INT_MODE_INCONT, MapperEngine::INT_MODE_FAST, MapperEngine::INT_MODE_IGNORE, MapperEngine::INT_MODE_MESS, MapperEngine::INT_MODE_LIST};

    // Collapsing headers opt out of the log auto-expansion, so their bodies only render once their stored
    // state is seeded open; these are the ones the map window carries
    constexpr std::array MAP_WINDOW_HEADER_IDS {"Visibility", "Selection"};

    for (int32_t frame {0}; frame < PANEL_FRAMES; frame++) {
        mapper->SetActivePanelMode(panel_modes[numeric_cast<size_t>(frame) % panel_modes.size()]);

        ImGui::NewFrame();

        // State storage is per window, so the Controls window has to be found by name once it exists
        if (auto controls_window {make_nptr(ImGui::FindWindowByName("Controls"))}) {
            for (string_view header_id : MAP_WINDOW_HEADER_IDS) {
                controls_window->StateStorage.SetInt(controls_window->GetID(header_id.data(), header_id.data() + header_id.size()), 1);
            }
        }

        ImGui::LogToBuffer(12);

        REQUIRE_NOTHROW(mapper->DrawMainPanelImGui());
        REQUIRE_NOTHROW(mapper->DrawWorkspaceWindowImGui());
        REQUIRE_NOTHROW(mapper->DrawContentWindowImGui());
        REQUIRE_NOTHROW(mapper->DrawCritterAnimationsWindowImGui());
        REQUIRE_NOTHROW(mapper->DrawScriptCallWindowImGui());
        REQUIRE_NOTHROW(mapper->DrawMapListWindowImGui());
        REQUIRE_NOTHROW(mapper->DrawMapWindowImGui());
        REQUIRE_NOTHROW(mapper->DrawHistoryWindowImGui());
        REQUIRE_NOTHROW(mapper->DrawSettingsWindowImGui());
        REQUIRE_NOTHROW(mapper->DrawInspectorImGui());
        REQUIRE_NOTHROW(mapper->DrawConsoleImGui());

        drawn_text.assign(ImGui::GetCurrentContext()->LogBuffer.c_str());
        ImGui::LogFinish();
        ImGui::Render();
    }

    CHECK(ImGui::GetFrameCount() == PANEL_FRAMES);
    INFO(drawn_text);
    CHECK_FALSE(drawn_text.empty());

    // The inspector draws an editor only for the line being edited, so walking every line in turn is what
    // reaches each property type's widget
    REQUIRE_FALSE(mapper->ShowProps.empty());

    for (size_t prop_index {0}; prop_index < mapper->ShowProps.size(); prop_index++) {
        int32_t line {3 + numeric_cast<int32_t>(prop_index)};
        INFO(line);

        mapper->SelectInspectorPropertyLine(line);
        mapper->InspectorEditLine = line;
        mapper->InspectorEditBuf = mapper->InspectorSelectedLineValue;

        // Two frames per line: the second one meets the pending focus/caret state the first one queued
        for (int32_t frame {0}; frame < 2; frame++) {
            ImGui::NewFrame();
            ImGui::LogToBuffer(12);
            REQUIRE_NOTHROW(mapper->DrawInspectorImGui());
            ImGui::LogFinish();
            ImGui::Render();
        }
    }

    // Applying an edit to every compatible selected entity is a separate arm of the same walk
    mapper->InspectorApplyToAll = true;
    mapper->SelectInspectorPropertyLine(3);
    mapper->InspectorEditLine = 3;
    mapper->InspectorEditBuf = mapper->InspectorSelectedLineValue;

    ImGui::NewFrame();
    REQUIRE_NOTHROW(mapper->DrawInspectorImGui());
    ImGui::Render();

    mapper->InspectorEditLine = -1;
    mapper->InspectorApplyToAll = false;
}

TEST_CASE("MapperSelectionFollowsLayerVisibility")
{
    // Select-all admits each placed entity by its own kind, so the map carries one of every kind and the layers
    // are switched off one at a time to reach each arm
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};

    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    string body {MakeItemBlock(10, TILE_A, 5, 5)};
    body += MakeItemBlock(11, SCENERY_A, 7, 5);
    body += MakeItemBlock(12, WALL_A, 9, 5);
    body += MakeCritterBlock(13, CRITTER_A, 11, 5);

    auto map {mapper->LoadMapFromText("SelectionMap", "SelectionMap.fomap", MakeMapText(body))};
    REQUIRE(map);
    mapper->ShowMap(map);

    // Tiles are not authored in map text - the mapper places them, which is also what marks them as roof
    ptr<MapView> map_ptr {map};
    REQUIRE_NOTHROW(ignore_unused(map_ptr->AddMapperTile(mapper->Hashes.to_hashed_string(TILE_A), mpos {6, 8}, 0, false).get()));
    REQUIRE_NOTHROW(ignore_unused(map_ptr->AddMapperTile(mapper->Hashes.to_hashed_string(TILE_B), mpos {8, 8}, 0, true).get()));

    SECTION("EveryLayerContributesItsOwnEntities")
    {
        mapper->SelectAll();
        size_t all_layers {mapper->SelectedEntities.size()};
        CHECK(all_layers >= 6);

        // Each layer switched off must cost exactly the entities that belong to it
        mapper->VisibleLayers = exclude_enum(mapper->VisibleLayers, MapLayers::Critters);
        mapper->SelectAll();
        CHECK(mapper->SelectedEntities.size() < all_layers);

        mapper->VisibleLayers = exclude_enum(mapper->VisibleLayers, MapLayers::Scenery, MapLayers::Walls, MapLayers::Tiles, MapLayers::Roof);
        mapper->SelectAll();
        size_t items_only {mapper->SelectedEntities.size()};
        CHECK(items_only < all_layers);

        mapper->VisibleLayers = exclude_enum(mapper->VisibleLayers, MapLayers::Items);
        mapper->SelectAll();
        CHECK(mapper->SelectedEntities.empty());

        mapper->VisibleLayers = MapLayers::All;
    }

    SECTION("PerKindSelectionSwitchesGateTheSameWalk")
    {
        mapper->SelectCrittersEnabled = false;
        mapper->SelectSceneryEnabled = false;
        mapper->SelectWallsEnabled = false;
        mapper->SelectTilesEnabled = false;
        mapper->SelectRoofTilesEnabled = false;
        mapper->SelectAll();
        size_t items_only {mapper->SelectedEntities.size()};

        mapper->SelectItemsEnabled = false;
        mapper->SelectAll();
        CHECK(mapper->SelectedEntities.empty());

        mapper->SelectItemsEnabled = true;
        mapper->SelectCrittersEnabled = true;
        mapper->SelectSceneryEnabled = true;
        mapper->SelectWallsEnabled = true;
        mapper->SelectTilesEnabled = true;
        mapper->SelectRoofTilesEnabled = true;
        mapper->SelectAll();
        CHECK(mapper->SelectedEntities.size() > items_only);
    }

    SECTION("DeselectingAnAnyUniqueItemRunsTheIncrementalMerge")
    {
        // Dropping an AnyUnique item out of the selection re-merges it through the per-step driver rather than the
        // whole-map coalescer, a path no other fixture reaches
        ptr<MapView> selection_map {mapper->GetCurMap()};
        hstring unique_pid {mapper->Hashes.to_hashed_string(TILE_U)};

        auto first_unique {selection_map->AddMapperItem(unique_pid, mpos {4, 12}, nullptr)};
        auto second_unique {selection_map->AddMapperItem(unique_pid, mpos {16, 18}, nullptr)};
        REQUIRE_NOTHROW(ignore_unused(first_unique.get()));
        REQUIRE_NOTHROW(ignore_unused(second_unique.get()));

        mapper->SelectClear();
        mapper->SelectAdd(first_unique);
        mapper->SelectAdd(second_unique);
        REQUIRE(mapper->SelectedEntities.size() == 2);

        // The second one leaving the selection is what offers it to the first one's mesh
        REQUIRE_NOTHROW(mapper->SelectRemove(second_unique, false));
        REQUIRE_NOTHROW(mapper->SelectRemove(first_unique, false));
        CHECK(mapper->SelectedEntities.empty());

        // Same-proto AnyUnique items with identical data collapse into one mesh regardless of distance
        size_t unique_left {0};

        for (ptr<const ItemHexView> item : selection_map->GetItems()) {
            if (!item->IsDestroyed() && item->GetProtoId() == unique_pid) {
                unique_left++;
            }
        }

        CHECK(unique_left == 1);
    }

    SECTION("RemovingAndReAddingASelectionKeepsBothStoresInStep")
    {
        mapper->SelectAll();
        REQUIRE_FALSE(mapper->SelectedEntities.empty());

        size_t before {mapper->SelectedEntities.size()};
        ptr<ClientEntity> first {mapper->SelectedEntities.front()};

        mapper->SelectRemove(first, false);
        CHECK(mapper->SelectedEntities.size() == before - 1);

        // Removing an entity that is not selected is ordinary editing, not an error
        REQUIRE_NOTHROW(mapper->SelectRemove(first, false));
        CHECK(mapper->SelectedEntities.size() == before - 1);

        mapper->SelectAdd(first);
        CHECK(mapper->SelectedEntities.size() == before);

        mapper->SelectClear();
        CHECK(mapper->SelectedEntities.empty());
    }
}

TEST_CASE("MapperPanelControlsRunTheirActions")
{
    // Panels draw in every headless frame but nothing is pressed, so the code behind each button needs an
    // explicit press; saving writes real files, hence the private Maps root
    auto maps_dir {std::filesystem::temp_directory_path() / std::format("fo_engine_mapper_controls_test_{}", std::chrono::steady_clock::now().time_since_epoch().count())};
    std::error_code remove_error {};
    std::filesystem::remove_all(maps_dir, remove_error);
    std::filesystem::create_directories(maps_dir);

    auto cleanup_maps_dir {scope_exit([maps_dir]() noexcept {
        safe_call([maps_dir] {
            std::error_code ignored {};
            std::filesystem::remove_all(maps_dir, ignored);
        });
    })};

    REQUIRE(fs::write_file((maps_dir / "ReferenceMap.fomap").generic_string(), MakeMapText(MakeItemBlock(10, TILE_A, 5, 5))));

    auto settings {MakeMapperTestSettings()};
    BakerTests::OverrideSetting(settings.Baking.ProtoFileExtensions, vector<string> {"fopro", "fomap"});

    // The direct-draw render path the headless fixture uses turns map zoom off, and with it the zoom
    // buttons become no-ops that cannot be told apart from a press that never landed
    BakerTests::OverrideSetting(settings.View.MapZoomEnabled, true);
    auto pack_config {ConfigFile(strex("[ResourcePack]\nName = MapperControlsTestPack\nInputDirs = {}\n", maps_dir.generic_string()).str())};
    settings.ApplyConfigFile(pack_config, "");

    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};

    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    REQUIRE(ImGui::GetCurrentContext() == nullptr);
    ImGuiExt::Init();

    auto destroy_context {scope_exit([]() noexcept {
        safe_call([] {
            if (ImGui::GetCurrentContext() != nullptr) {
                ImGui::DestroyContext();
            }
        });
    })};

    ImGuiIO& io {ImGui::GetIO()};
    io.DisplaySize = ImVec2 {1920.0f, 1080.0f};
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;

    // Pressing the fullscreen control writes through to the process-global app window
    bool saved_fullscreen {GetApp()->MainWindow.IsFullscreen()};
    auto restore_fullscreen {scope_exit([saved_fullscreen]() noexcept { safe_call([saved_fullscreen] { (void)GetApp()->MainWindow.ToggleFullscreen(saved_fullscreen); }); })};

    mapper->WorkspaceWindowVisible = true;
    mapper->ContentWindowVisible = true;
    mapper->CritterAnimationsWindowVisible = true;
    mapper->ScriptCallWindowVisible = true;
    mapper->MapListWindowVisible = true;
    mapper->MapWindowVisible = true;
    mapper->HistoryWindowVisible = true;
    mapper->SettingsWindowVisible = true;

    auto map {mapper->LoadMapFromText("ControlsMap", "ControlsMap.fomap", MakeMapText(MakeItemBlock(11, TILE_A, 5, 5) + MakeCritterBlock(12, CRITTER_A, 6, 6)))};
    REQUIRE(map);
    mapper->ShowMap(map);
    mapper->SelectAll();

    // The two folded sections of the Controls window hold most of its checkboxes
    constexpr std::array CONTROLS_HEADER_IDS {"Visibility", "Selection"};

    auto seed_controls_headers {[&] {
        if (auto controls_window {make_nptr(ImGui::FindWindowByName("Controls"))}) {
            for (string_view header_id : CONTROLS_HEADER_IDS) {
                controls_window->StateStorage.SetInt(controls_window->GetID(header_id.data(), header_id.data() + header_id.size()), 1);
            }
        }
    }};

    // A press is addressed to one panel, so only that panel is drawn around it: a neighbouring window that
    // asks for keyboard focus while it appears would otherwise take over the queued activation
    auto press {[&seed_controls_headers](string_view window_name, string_view control_label, auto&& draw_panel) {
        INFO(window_name);
        INFO(control_label);

        auto draw_frame {[&seed_controls_headers, &draw_panel] {
            ImGui::NewFrame();
            seed_controls_headers();
            REQUIRE_NOTHROW(draw_panel());
            ImGui::Render();
        }};

        // ImGui consumes a queued activation when it meets the widget again, so the first frame submits
        // the widget and the second one runs the branch behind it
        draw_frame();
        REQUIRE(ImGuiTestHarness::ActivateItem(window_name, control_label));
        draw_frame();
    }};

    // Controls laid out inside a child window belong to the child's id stack, not the panel's
    auto press_child {[&seed_controls_headers](string_view window_name, std::initializer_list<string_view> child_labels, string_view control_label, auto&& draw_panel) {
        INFO(window_name);
        INFO(control_label);

        auto draw_frame {[&seed_controls_headers, &draw_panel] {
            ImGui::NewFrame();
            seed_controls_headers();
            REQUIRE_NOTHROW(draw_panel());
            ImGui::Render();
        }};

        draw_frame();
        REQUIRE(ImGuiTestHarness::ActivateChildItem(window_name, child_labels, control_label));
        draw_frame();
    }};

    auto draw_controls {[&mapper] { mapper->DrawMapWindowImGui(); }};
    auto draw_content {[&mapper] { mapper->DrawContentWindowImGui(); }};

    SECTION("TheMapControlsChangeTheShownMap")
    {
        float32_t zoom_before {map->GetSpritesZoomTarget()};
        press("Controls", "Zoom in", draw_controls);
        CHECK(map->GetSpritesZoomTarget() > zoom_before);

        press("Controls", "Zoom out", draw_controls);
        press("Controls", "Zoom reset", draw_controls);
        CHECK(map->GetSpritesZoomTarget() == 1.0f);

        bool overlay_before {mapper->MapperHexOverlayVisible};
        press("Controls", "Toggle hex", draw_controls);
        CHECK(mapper->MapperHexOverlayVisible != overlay_before);

        mdir dir_before {mapper->CritterDir};
        press("Controls", strex("Rotate preview dir ({})", dir_before).str(), draw_controls);
        CHECK(mapper->CritterDir != dir_before);

        press("Controls", "Rotate selected critters", draw_controls);

        bool roof_preview_before {mapper->PreviewRoofTiles};
        press("Controls", "Roof preview", draw_controls);
        CHECK(mapper->PreviewRoofTiles != roof_preview_before);

        bool axial_before {mapper->SelectAxialGrid};
        press("Controls", "Axial grid selection", draw_controls);
        CHECK(mapper->SelectAxialGrid != axial_before);

        bool entire_before {mapper->SelectEntireEntity};
        press("Controls", "Select entire entity", draw_controls);
        CHECK(mapper->SelectEntireEntity != entire_before);

        press("Controls", "Scroll check", draw_controls);

        // The folded groups carry the layer toggles the renderer reads
        bool show_items_before {is_enum_set(mapper->VisibleLayers, MapLayers::Items)};
        press("Controls", "Items", draw_controls);
        CHECK(is_enum_set(mapper->VisibleLayers, MapLayers::Items) != show_items_before);

        for (string_view layer_label : {"Scenery", "Walls", "Critters", "Tiles", "Roof", "Fast"}) {
            press("Controls", layer_label, draw_controls);
        }
    }

    SECTION("TheToolWindowsRunTheirCommands")
    {
        // The workspace layer buttons rebuild the map, and its tab list is what switches the panel mode
        auto draw_workspace {[&mapper] { mapper->DrawWorkspaceWindowImGui(); }};

        bool workspace_items_before {is_enum_set(mapper->VisibleLayers, MapLayers::Items)};
        press("Workspace", "Items", draw_workspace);
        CHECK(is_enum_set(mapper->VisibleLayers, MapLayers::Items) != workspace_items_before);

        for (string_view layer_button : {"Scenery", "Walls", "Critters", "Tiles", "Roof", "Fast"}) {
            INFO(layer_button);
            press("Workspace", layer_button, draw_workspace);
        }

        press("Critter Animations", "Play pair", [&mapper] { mapper->DrawCritterAnimationsWindowImGui(); });
        press("Critter Animations", "Play sequence", [&mapper] { mapper->DrawCritterAnimationsWindowImGui(); });
        press("Script Call", "Run script", [&mapper] { mapper->DrawScriptCallWindowImGui(); });
        press("Workspace", "Open Content", [&mapper] { mapper->DrawWorkspaceWindowImGui(); });

        press("Settings", "Reset layout", [&mapper] { mapper->DrawSettingsWindowImGui(); });
        CHECK(mapper->ResetImGuiSettingsRequested);

        press("Settings", "Fullscreen", [&mapper] { mapper->DrawSettingsWindowImGui(); });
        press("Settings", "Fullscreen", [&mapper] { mapper->DrawSettingsWindowImGui(); });
    }

    SECTION("TheMapCommandsLoadSaveAndUnload")
    {
        mapper->SetActivePanelMode(MapperEngine::INT_MODE_LIST);

        // Picking another loaded map out of the browser list is what switches the shown map
        auto other_map {mapper->LoadMapFromText("OtherControlsMap", "OtherControlsMap.fomap", MakeMapText(MakeItemBlock(13, TILE_A, 4, 4)))};
        REQUIRE(other_map);
        // The list labels a map by its own name and marks the current one with a leading asterisk
        string other_map_label {string {other_map->GetName()}};
        press_child("Content", {"##LoadedMaps"}, other_map_label, draw_content);
        CHECK(mapper->GetCurMap() == other_map.as_ptr());

        // Picking the already-current map is the branch that must not reload it
        press_child("Content", {"##LoadedMaps"}, strex("* {}", other_map_label).str(), draw_content);
        CHECK(mapper->GetCurMap() == other_map.as_ptr());

        // An empty name input makes load and save-as no-ops, which is the branch a user hits first
        press("Content", "Load", draw_content);
        press("Content", "Save As", draw_content);

        // Saving resolves both the file name and the container from the loaded map files, so the result
        // may be a new .fomap or a splice into an existing one - either way the root grows
        auto maps_root_bytes {[&maps_dir] {
            uintmax_t total {0};

            for (const auto& entry : std::filesystem::directory_iterator {maps_dir}) {
                if (entry.is_regular_file()) {
                    total += entry.file_size();
                }
            }

            return total;
        }};

        uintmax_t bytes_before_save {maps_root_bytes()};
        press("Content", "Save current", draw_content);
        CHECK(maps_root_bytes() > bytes_before_save);

        press("Content", "Resave all", draw_content);
        press("Content", "New map", draw_content);
        press("Content", "Unload current", draw_content);
    }

    SECTION("TheMessageLogCanBeClearedAndCopied")
    {
        mapper->SetActivePanelMode(MapperEngine::INT_MODE_MESS);
        mapper->AddMess("Control sweep message");
        REQUIRE_FALSE(mapper->MessBox.empty());

        press("Content", "Copy all", draw_content);
        CHECK_FALSE(mapper->MessBox.empty());

        press("Content", "Clear", draw_content);
        CHECK(mapper->MessBox.empty());
    }

    SECTION("RemovingAWornItemRedrawsTheCritter")
    {
        auto cr {map->GetCritter(ident_t {12})};
        REQUIRE(cr);
        auto proto {mapper->GetProtoItem(mapper->Hashes.to_hashed_string(SCENERY_A))};
        REQUIRE(proto);
        auto worn {cr->AddMapperInvItem(map->GenTempEntityId(), proto, nullptr)};
        auto mark {worn->GetProperties()->GetRegistrar()->FindProperty("AuthoringPublic")};
        REQUIRE(mark);
        auto drawn {TrackDrawnInventory(mapper)};
        REQUIRE(mapper->ApplyEntityPropertyText(worn, mark, "257"));
        REQUIRE(drawn->at(ident_t {12}) == 257);

        mapper->SelectClear();
        mapper->SelectAdd(cr);
        mapper->SetActivePanelMode(MapperEngine::INT_MODE_INCONT);
        mapper->InContItem = worn.hold_ref();

        press("Content", "Remove item", draw_content);
        CHECK(cr->GetInvItems().empty());
        CHECK(drawn->at(ident_t {12}) == 0);
    }
}

TEST_CASE("MapperEntityBufferOwnsNestedPropertySnapshots")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    auto scene {mapper->LoadMapFromText("BufferSnapshot", "BufferSnapshot.fomap", MakeMapText(MakeItemBlock(10, SCENERY_A, 5, 5, "Static = False\nLightDistance = 7")))};
    REQUIRE(scene);
    mapper->ShowMap(scene);

    auto parent {scene->GetItem(ident_t {10})};
    REQUIRE(parent);
    auto proto {parent->GetProto().dyn_cast<const ProtoItem>()};
    REQUIRE(proto);
    auto child {parent->AddMapperInnerItem(scene->GenTempEntityId(), proto, nullptr)};
    auto grandchild {child->AddMapperInnerItem(scene->GenTempEntityId(), proto, nullptr)};
    child->GetPropertiesForEdit()->ApplyFromText(map<string, string> {{"LightDistance", "3"}});
    grandchild->GetPropertiesForEdit()->ApplyFromText(map<string, string> {{"LightDistance", "5"}});
    ident_t child_id {child->GetId()};
    ident_t grandchild_id {grandchild->GetId()};
    auto light_prop {parent->GetPropertyLightDistance()};

    MapperEngine::EntityBuf snapshot {};
    mapper->CaptureEntityBuf(snapshot, parent);
    REQUIRE(snapshot.Props);
    REQUIRE(snapshot.Children.size() == 1);
    REQUIRE(snapshot.Children.front()->Props);
    REQUIRE(snapshot.Children.front()->Children.size() == 1);
    REQUIRE(snapshot.Children.front()->Children.front()->Props);
    CHECK(snapshot.Id == ident_t {10});
    CHECK(snapshot.Children.front()->Id == child_id);
    CHECK(snapshot.Children.front()->Children.front()->Id == grandchild_id);

    child->GetPropertiesForEdit()->ApplyFromText(map<string, string> {{"LightDistance", "9"}});
    CHECK(child->GetLightDistance() == 9);
    CHECK(snapshot.Props->SavePropertyToText(light_prop) == "7");
    CHECK(snapshot.Children.front()->Props->SavePropertyToText(light_prop) == "3");
    CHECK(snapshot.Children.front()->Children.front()->Props->SavePropertyToText(light_prop) == "5");

    mapper->DeleteEntity(parent);
    auto restored {mapper->RestoreEntityBuf(snapshot).dyn_cast<ItemView>()};
    REQUIRE(restored);
    REQUIRE(restored->GetInnerItems().size() == 1);
    auto restored_child {restored->GetInnerItems().front().as_ptr()};
    CHECK(restored_child->GetId() == child_id);
    CHECK(restored_child->GetLightDistance() == 3);
    REQUIRE(restored_child->GetInnerItems().size() == 1);
    CHECK(restored_child->GetInnerItems().front()->GetId() == grandchild_id);
    CHECK(restored_child->GetInnerItems().front()->GetLightDistance() == 5);

    function<string()> read_snapshot {[snapshot = std::move(snapshot), light_prop] { return snapshot.Children.front()->Props->SavePropertyToText(light_prop); }};

    CHECK(read_snapshot() == "3");
    CHECK(read_snapshot() == "3");
}

TEST_CASE("MapperUndoRedoKeepsNestedSnapshotsAcrossCycles")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    auto scene {mapper->LoadMapFromText("UndoRedoSnapshot", "UndoRedoSnapshot.fomap", MakeMapText(MakeItemBlock(10, SCENERY_A, 5, 5, "Static = False\nLightDistance = 7") + MakeItemBlock(11, SCENERY_A, 14, 14, "Static = False\nLightDistance = 11")))};
    REQUIRE(scene);
    mapper->ShowMap(scene);

    auto root_a {scene->GetItem(ident_t {10})};
    auto root_b {scene->GetItem(ident_t {11})};
    REQUIRE(root_a);
    REQUIRE(root_b);

    auto proto {root_a->GetProto().dyn_cast<const ProtoItem>()};
    REQUIRE(proto);

    auto child_a1 {root_a->AddMapperInnerItem(scene->GenTempEntityId(), proto, nullptr)};
    auto child_a2 {root_a->AddMapperInnerItem(scene->GenTempEntityId(), proto, nullptr)};
    auto grandchild_a {child_a1->AddMapperInnerItem(scene->GenTempEntityId(), proto, nullptr)};
    auto child_b1 {root_b->AddMapperInnerItem(scene->GenTempEntityId(), proto, nullptr)};

    child_a1->GetPropertiesForEdit()->ApplyFromText(map<string, string> {{"LightDistance", "3"}});
    child_a2->GetPropertiesForEdit()->ApplyFromText(map<string, string> {{"LightDistance", "4"}});
    grandchild_a->GetPropertiesForEdit()->ApplyFromText(map<string, string> {{"LightDistance", "5"}});
    child_b1->GetPropertiesForEdit()->ApplyFromText(map<string, string> {{"LightDistance", "6"}});

    ident_t root_a_id {root_a->GetId()};
    ident_t root_b_id {root_b->GetId()};
    ident_t child_a1_id {child_a1->GetId()};
    ident_t child_a2_id {child_a2->GetId()};
    ident_t grandchild_a_id {grandchild_a->GetId()};

    auto check_root_a_state {[&](nptr<ItemHexView> restored) {
        REQUIRE(restored);
        REQUIRE(restored->GetInnerItems().size() == 2);
        CHECK(restored->GetLightDistance() == 7);

        auto restored_child_a1 {restored->GetInnerItems().front().as_ptr()};
        CHECK(restored_child_a1->GetId() == child_a1_id);
        CHECK(restored_child_a1->GetLightDistance() == 3);
        REQUIRE(restored_child_a1->GetInnerItems().size() == 1);
        CHECK(restored_child_a1->GetInnerItems().front()->GetId() == grandchild_a_id);
        CHECK(restored_child_a1->GetInnerItems().front()->GetLightDistance() == 5);

        CHECK(restored->GetInnerItems()[1]->GetId() == child_a2_id);
        CHECK(restored->GetInnerItems()[1]->GetLightDistance() == 4);
    }};

    auto mutate_live_child {[](ptr<ItemView> child) { child->GetPropertiesForEdit()->ApplyFromText(map<string, string> {{"LightDistance", "9"}}); }};

    SECTION("SingleDeleteUndoRedoCyclesKeepSnapshotState")
    {
        REQUIRE(scene->GetItems().size() == 2);

        mapper->DeleteEntity(root_a);
        CHECK_FALSE(scene->GetItem(root_a_id));
        REQUIRE(scene->GetItems().size() == 1);

        for (int32_t cycle {0}; cycle < 2; cycle++) {
            INFO(cycle);
            REQUIRE(mapper->ExecuteUndo());

            auto restored {scene->GetItem(root_a_id)};
            REQUIRE(restored);
            REQUIRE(scene->GetItems().size() == 2);
            check_root_a_state(restored);

            auto restored_child {restored->GetInnerItems().front().as_ptr()};
            mutate_live_child(restored_child);
            CHECK(restored_child->GetLightDistance() == 9);

            REQUIRE(mapper->ExecuteRedo());
            CHECK_FALSE(scene->GetItem(root_a_id));
            REQUIRE(scene->GetItems().size() == 1);
        }

        REQUIRE(mapper->ExecuteUndo());
        auto restored {scene->GetItem(root_a_id)};
        REQUIRE(restored);
        check_root_a_state(restored);
    }

    SECTION("MultiSelectionDeleteUndoRedoCyclesKeepRootsChildrenAndOrder")
    {
        REQUIRE(scene->GetItems().size() == 2);

        mapper->SelectClear();
        mapper->SelectAdd(root_a);
        mapper->SelectAdd(root_b);
        REQUIRE(mapper->SelectedEntities.size() == 2);

        mapper->SelectDelete();
        REQUIRE(scene->GetItems().empty());

        for (int32_t cycle {0}; cycle < 2; cycle++) {
            INFO(cycle);
            REQUIRE(mapper->ExecuteUndo());
            REQUIRE(scene->GetItems().size() == 2);

            auto restored_a {scene->GetItem(root_a_id)};
            auto restored_b {scene->GetItem(root_b_id)};
            check_root_a_state(restored_a);
            REQUIRE(restored_b);
            CHECK(restored_b->GetLightDistance() == 11);
            REQUIRE(restored_b->GetInnerItems().size() == 1);
            CHECK(restored_b->GetInnerItems().front()->GetLightDistance() == 6);

            auto restored_child {restored_a->GetInnerItems().front().as_ptr()};
            mutate_live_child(restored_child);
            CHECK(restored_child->GetLightDistance() == 9);

            REQUIRE(mapper->ExecuteRedo());
            REQUIRE(scene->GetItems().empty());
        }

        REQUIRE(mapper->ExecuteUndo());
        auto restored_a {scene->GetItem(root_a_id)};
        auto restored_b {scene->GetItem(root_b_id)};
        check_root_a_state(restored_a);
        REQUIRE(restored_b);
        CHECK(restored_b->GetInnerItems().front()->GetLightDistance() == 6);
    }

    SECTION("PasteUndoRedoCyclesRestoreTrackedIDsAndSnapshotChildren")
    {
        REQUIRE(scene->GetItems().size() == 2);

        mapper->SelectClear();
        mapper->SelectAdd(root_a);
        mapper->SelectAdd(root_b);
        REQUIRE(mapper->SelectedEntities.size() == 2);

        mapper->BufferCopy();
        mapper->BufferPaste();
        REQUIRE(scene->GetItems().size() == 4);
        REQUIRE(mapper->SelectedEntities.size() == 2);

        vector<ident_t> pasted_ids {};
        pasted_ids.reserve(mapper->SelectedEntities.size());

        for (const auto& pasted_entity : mapper->SelectedEntities) {
            ident_t pasted_id {pasted_entity->GetId()};
            pasted_ids.emplace_back(pasted_id);
            REQUIRE(scene->GetItem(pasted_id));
        }

        REQUIRE(pasted_ids.size() == 2);

        auto pasted_root_a {scene->GetItem(pasted_ids.front())};
        REQUIRE(pasted_root_a);
        REQUIRE(pasted_root_a->GetInnerItems().size() == 2);

        auto pasted_child_a1 {pasted_root_a->GetInnerItems().front().as_ptr()};
        ident_t pasted_child_a1_id {pasted_child_a1->GetId()};
        ident_t pasted_grandchild_a_id {pasted_child_a1->GetInnerItems().front()->GetId()};
        CHECK(pasted_child_a1->GetLightDistance() == 3);
        CHECK(pasted_child_a1->GetInnerItems().front()->GetLightDistance() == 5);

        for (int32_t cycle {0}; cycle < 2; cycle++) {
            INFO(cycle);
            REQUIRE(mapper->ExecuteUndo());
            REQUIRE(scene->GetItems().size() == 2);

            for (ident_t pasted_id : pasted_ids) {
                CHECK_FALSE(scene->GetItem(pasted_id));
            }

            REQUIRE(mapper->ExecuteRedo());
            REQUIRE(scene->GetItems().size() == 4);

            for (ident_t pasted_id : pasted_ids) {
                auto restored {scene->GetItem(pasted_id)};
                REQUIRE(restored);
            }

            auto restored_pasted_root {scene->GetItem(pasted_ids.front())};
            REQUIRE(restored_pasted_root);
            REQUIRE(restored_pasted_root->GetInnerItems().size() == 2);

            auto restored_pasted_child {restored_pasted_root->GetInnerItems().front().as_ptr()};
            CHECK(restored_pasted_child->GetId() == pasted_child_a1_id);
            CHECK(restored_pasted_child->GetInnerItems().front()->GetId() == pasted_grandchild_a_id);
            CHECK(restored_pasted_child->GetLightDistance() == 3);
            CHECK(restored_pasted_child->GetInnerItems().front()->GetLightDistance() == 5);

            if (cycle == 0) {
                mutate_live_child(restored_pasted_child);
                CHECK(restored_pasted_child->GetLightDistance() == 9);
            }
        }
    }
}

TEST_CASE("MapperEditorOperations")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};

    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    string body {MakeItemBlock(10, TILE_A, 5, 5) + MakeItemBlock(11, TILE_B, 7, 7) + MakeItemBlock(12, TILE_A, 9, 9)};
    auto map {mapper->LoadMapFromText("EditorMap", "EditorMap.fomap", MakeMapText(body))};
    REQUIRE(map);

    mapper->ShowMap(map);
    REQUIRE(mapper->GetCurMap());

    SECTION("PanelModesAndCursorModesSwitch")
    {
        for (int32_t mode {MapperEngine::INT_MODE_CUSTOM0}; mode < MapperEngine::INT_MODE_COUNT; mode++) {
            REQUIRE_NOTHROW(mapper->SetActivePanelMode(mode));
        }

        REQUIRE_NOTHROW(mapper->SetCurMode(MapperEngine::CUR_MODE_DEFAULT));
        REQUIRE_NOTHROW(mapper->SetCurMode(MapperEngine::CUR_MODE_MOVE_SELECTION));
        REQUIRE_NOTHROW(mapper->SetCurMode(MapperEngine::CUR_MODE_PLACE_OBJECT));
        REQUIRE_NOTHROW(mapper->SetCurMode(MapperEngine::CUR_MODE_DEFAULT));

        REQUIRE_NOTHROW(mapper->ChangeZoom(1.5f));
        REQUIRE_NOTHROW(mapper->ChangeZoom(0.5f));
        REQUIRE_NOTHROW(mapper->ChangeZoom(1.0f));
    }

    SECTION("SelectionBufferRoundTripAndUndo")
    {
        size_t initial_items {map->GetItems().size()};
        REQUIRE(initial_items >= 3);

        mapper->SelectAll();
        REQUIRE_NOTHROW(mapper->BufferCopy());
        REQUIRE_NOTHROW(mapper->BufferPaste());

        // Pasting the whole selection at least preserves what was there
        CHECK(map->GetItems().size() >= initial_items);

        mapper->SelectAll();
        REQUIRE_NOTHROW(mapper->BufferCut());

        if (mapper->CanUndo()) {
            CHECK_FALSE(mapper->GetUndoLabel().empty());
            CHECK(mapper->ExecuteUndo());
            CHECK(mapper->CanRedo());
            CHECK_FALSE(mapper->GetRedoLabel().empty());

            // Redo used to escape with "Lookup failed in vec" here, because undo clears the selection and
            // the replayed delete then failed to find its entity in the selection vector
            CHECK(mapper->ExecuteRedo());
            CHECK(mapper->CanUndo());
        }
    }

    SECTION("ConsoleAcceptsCommands")
    {
        // The console is the mapper's scripted command surface; an unknown command must not throw
        mapper->ConsoleStr = "~help";
        REQUIRE_NOTHROW(mapper->ConsoleSubmitCommand());

        mapper->ConsoleStr = "";
        REQUIRE_NOTHROW(mapper->ConsoleSubmitCommand());

        mapper->ConsoleStr = "totally unknown mapper command";
        REQUIRE_NOTHROW(mapper->ConsoleSubmitCommand());
    }

    SECTION("MapLifecycleUnloadsCleanly")
    {
        REQUIRE_NOTHROW(mapper->UnloadMap(map));
        CHECK_FALSE(mapper->CanUndo());
    }
}

TEST_CASE("MapperViewerAndParticleEditorPanelsDrawHeadlessly")
{
    auto settings {MakeMapperTestSettings()};

    // The particle preview sub-editor initialises only when a preview effect is configured and a map is
    // shown; without both it returns immediately and none of its windows ever draw
    BakerTests::OverrideSetting(settings.Mapper.ParticlePreviewEffect, string {"Particles/MapperEditorTest.spk"});

    // Every particle renderer draws a wireframe overlay on top of its geometry when this is on
    BakerTests::OverrideSetting(settings.Render.DrawWireframe, true);
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};

    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    REQUIRE(ImGui::GetCurrentContext() == nullptr);
    ImGuiExt::Init();

    auto destroy_context {scope_exit([]() noexcept {
        safe_call([] {
            if (ImGui::GetCurrentContext() != nullptr) {
                ImGui::DestroyContext();
            }
        });
    })};

    ImGuiIO& io {ImGui::GetIO()};
    io.DisplaySize = ImVec2 {1280.0f, 720.0f};
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;

    // The viewer selects a critter only through a list click or its persisted "last critter" setting, so the
    // setting is seeded here and restored afterwards to leave the user store untouched
    string saved_selected_proto {};

    string saved_selected_particle {};

    {
        SettingsStorage viewer_settings {"AnimationViewer"};
        saved_selected_proto = viewer_settings.GetString("SelectedProto");
        viewer_settings.SetString("SelectedProto", CRITTER_A);
    }

    {
        SettingsStorage particle_settings {"ParticleViewer"};
        saved_selected_particle = particle_settings.GetString("SelectedPath");
        particle_settings.SetString("SelectedPath", "Particles/MapperEditorTest.spk");
    }

    auto restore_viewer_settings {scope_exit([&saved_selected_proto, &saved_selected_particle]() noexcept {
        safe_call([&saved_selected_proto] {
            SettingsStorage viewer_settings {"AnimationViewer"};
            viewer_settings.SetString("SelectedProto", saved_selected_proto);
        });

        safe_call([&saved_selected_particle] {
            SettingsStorage particle_settings {"ParticleViewer"};
            particle_settings.SetString("SelectedPath", saved_selected_particle);
        });
    })};

    AnimationViewer animation_viewer {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr, &mapper->CritterFrames, &mapper->GameTime};
    ParticleViewer particle_viewer {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr};
    ParticleEditorManager particle_editor {mapper};

    auto preview_map {mapper->LoadMapFromText("PreviewMap", "PreviewMap.fomap", MakeMapText(MakeItemBlock(30, TILE_A, 5, 5)))};
    REQUIRE(preview_map);
    mapper->ShowMap(preview_map);

    REQUIRE_NOTHROW(particle_editor.Initialize());

    auto editor_shutdown {scope_exit([&particle_editor]() noexcept { safe_call([&particle_editor] { particle_editor.Shutdown(); }); })};

    CHECK_FALSE(animation_viewer.IsVisible());
    animation_viewer.SetVisible(true);
    animation_viewer.SetFillViewport(true);
    CHECK(animation_viewer.IsVisible());

    particle_viewer.SetVisible(true);
    particle_viewer.SetFillViewport(false);
    CHECK(particle_viewer.IsVisible());

    // Initialize opened the preview window and placed the configured effect, so the frames below draw the
    // populated panel; resetting the layout first would close it and leave only the early return covered
    REQUIRE_NOTHROW(particle_editor.OnFocusGained());

    constexpr int32_t VIEWER_FRAMES {3};

    for (int32_t frame {0}; frame < VIEWER_FRAMES; frame++) {
        ImGui::NewFrame();
        ImGui::LogToBuffer(12);

        REQUIRE_NOTHROW(animation_viewer.Draw());
        REQUIRE_NOTHROW(particle_viewer.Draw());
        REQUIRE_NOTHROW(particle_editor.DrawMenuItems());
        REQUIRE_NOTHROW(particle_editor.DrawWindows());

        ImGui::LogFinish();
        ImGui::Render();
    }

#if FO_SPARK_PARTICLES || FO_EFFEKSEER_PARTICLES
    // Nothing below the resource list runs until a control is pressed, so each press is queued against
    // the drawn window and consumed by the frame that follows it
    constexpr std::array PRESSED_CONTROLS {"Refresh", "Mouse position", "View center", "Play", "Restart", "Remove"};

    for (string_view control : PRESSED_CONTROLS) {
        INFO(control);
        REQUIRE(ImGuiTestHarness::ActivateItem("Particle Preview", control));

        ImGui::NewFrame();
        REQUIRE_NOTHROW(particle_editor.DrawWindows());
        ImGui::Render();
    }
#endif

    // The viewer lays its controls out in child windows, so each press is addressed to the owning child
    for (string_view toggle : {"Root", "Draw rect", "View rect"}) {
        INFO(toggle);
        REQUIRE(ImGuiTestHarness::ActivateChildItem("Animation Viewer", {"Preview"}, toggle));

        ImGui::NewFrame();
        REQUIRE_NOTHROW(animation_viewer.Draw());
        ImGui::Render();
    }

    for (string_view control : {"Loop", "Idle"}) {
        INFO(control);
        REQUIRE(ImGuiTestHarness::ActivateChildItem("Animation Viewer", {"RightColumn", "Animations"}, control));

        ImGui::NewFrame();
        REQUIRE_NOTHROW(animation_viewer.Draw());
        ImGui::Render();
    }

    // Picking a critter from the list is what loads a preview sprite in the first place
    REQUIRE(ImGuiTestHarness::ActivateChildItem("Animation Viewer", {"Critters"}, CRITTER_A));

    ImGui::NewFrame();
    REQUIRE_NOTHROW(animation_viewer.Draw());
    ImGui::Render();

#if FO_SPARK_PARTICLES
    // The SPARK browser sits behind a menu item, and DrawMenuItems draws into ImGui's implicit window
    // when no real menu bar hosts it - so the item is addressable there
    REQUIRE(ImGuiTestHarness::ActivateItem("Debug##Default", "SPARK particle editor"));

    {
        for (int32_t frame {0}; frame < 3; frame++) {
            ImGui::NewFrame();
            ImGui::LogToBuffer(12);
            REQUIRE_NOTHROW(particle_editor.DrawMenuItems());
            REQUIRE_NOTHROW(particle_editor.DrawWindows());
            ImGui::LogFinish();
            ImGui::Render();
        }

        // Refreshing the list and picking the one asset in it is what opens an editor window
        for (string_view browser_control : {"Refresh", "Particles/MapperEditorTest.spark"}) {
            INFO(browser_control);
            REQUIRE(ImGuiTestHarness::ActivateItem("SPARK Particle Editor", browser_control));

            ImGui::NewFrame();
            ImGui::LogToBuffer(12);
            REQUIRE_NOTHROW(particle_editor.DrawMenuItems());
            REQUIRE_NOTHROW(particle_editor.DrawWindows());
            ImGui::LogFinish();
            ImGui::Render();
        }

        for (int32_t frame {0}; frame < 2; frame++) {
            ImGui::NewFrame();
            ImGui::LogToBuffer(12);
            REQUIRE_NOTHROW(particle_editor.DrawMenuItems());
            REQUIRE_NOTHROW(particle_editor.DrawWindows());
            ImGui::LogFinish();
            ImGui::Render();
        }
    }
#endif

    // Switching away from the previewed map and then unloading it must take the placed sprite with it
    auto second_map {mapper->LoadMapFromText("PreviewMapB", "PreviewMapB.fomap", MakeMapText(MakeItemBlock(31, TILE_A, 6, 6)))};
    REQUIRE(second_map);
    REQUIRE_NOTHROW(particle_editor.OnCurrentMapChanging(second_map));
    mapper->ShowMap(second_map);
    REQUIRE_NOTHROW(particle_editor.OnMapUnloading(preview_map));
    mapper->UnloadMap(preview_map);

    // Closing the panel through the layout reset must tear the preview down instead of leaving it placed
    REQUIRE_NOTHROW(particle_editor.ResetLayout());

    // Hidden windows must be just as safe to drive as visible ones
    animation_viewer.SetVisible(false);
    particle_viewer.SetVisible(false);

    ImGui::NewFrame();
    REQUIRE_NOTHROW(animation_viewer.Draw());
    REQUIRE_NOTHROW(particle_viewer.Draw());
    REQUIRE_NOTHROW(particle_editor.DrawMenuItems());
    REQUIRE_NOTHROW(particle_editor.DrawWindows());
    ImGui::Render();

    REQUIRE_NOTHROW(animation_viewer.SaveSettings());
    REQUIRE_NOTHROW(particle_viewer.SaveSettings());

#if FO_SPARK_PARTICLES || FO_EFFEKSEER_PARTICLES
    CHECK(ImGui::GetFrameCount() >= VIEWER_FRAMES + numeric_cast<int32_t>(PRESSED_CONTROLS.size()) + 7);
#else
    CHECK(ImGui::GetFrameCount() >= VIEWER_FRAMES + 7);
#endif
}

#if (FO_SPARK_PARTICLES)
TEST_CASE("SparkParticleEditorDrawsHeadlessly")
{
    auto settings {MakeMapperTestSettings()};

    string asset_path {"Particles/MapperEditorTest.spark"};

    auto raw_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("SparkEditorRawResources")};
    raw_source->AddFile(asset_path, vector<uint8_t>(MAPPER_TEST_SPARK_ASSET.begin(), MAPPER_TEST_SPARK_ASSET.end()));

    FileSystem raw_resources {};
    raw_resources.AddCustomSource(std::move(raw_source));

    // The editor previews the *baked* particle, so the raw asset is run through the real baker first
    BakerTests::TestRig rig {};
    rig.AddSourceFile(asset_path, MAPPER_TEST_SPARK_ASSET, 10);

    ParticleBaker baker {rig.MakeContext()};
    baker.BakeFiles(rig.GetAllSourceFiles(), "");

    string baked_path {strex(asset_path).change_file_extension("spk").str()};
    REQUIRE(rig.Outputs.contains(baked_path));

    // The SPARK renderer resolves the effect named in the asset plus the whole atlas-variant family the
    // particle runtime registers up front, so all of them are baked into the fixture
    BakerTests::TestRig effect_rig {};

    for (string_view effect_name : {"Effects/Particles_ColorAdd.fofx", "Effects/Particles_ColorAddAtlas.fofx", "Effects/Particles_ColorMulAtlas.fofx", "Effects/Particles_ColorSubAtlas.fofx", "Effects/Particles_DistortionAtlas.fofx", "Effects/Particles_DistortionAddAtlas.fofx"}) {
        effect_rig.AddSourceFile(effect_name, MAPPER_TEST_PARTICLE_EFFECT, 10);
    }

    EffectBaker effect_baker {effect_rig.MakeContext()};
    effect_baker.BakeFiles(effect_rig.GetAllSourceFiles(), "");
    REQUIRE(effect_rig.Outputs.contains("Effects/Particles_ColorAdd.fofx"));

    auto baked_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("SparkEditorBakedResources")};
    baked_source->AddFile(baked_path, rig.Outputs.at(baked_path));

    for (const auto& [output_path, output_data] : effect_rig.Outputs) {
        baked_source->AddFile(output_path, output_data);
    }

    // The renderer resolves its texture relative to the particle asset directory
    baked_source->AddFile("Particles/TestParticle.png", BakerTests::MakeMinimalBakedSprite(4, 4));

    FileSystem baked_resources {};
    baked_resources.AddCustomSource(std::move(baked_source));

    REQUIRE(ImGui::GetCurrentContext() == nullptr);
    ImGuiExt::Init();

    auto destroy_context {scope_exit([]() noexcept {
        safe_call([] {
            if (ImGui::GetCurrentContext() != nullptr) {
                ImGui::DestroyContext();
            }
        });
    })};

    ImGuiIO& io {ImGui::GetIO()};
    io.DisplaySize = ImVec2 {1280.0f, 720.0f};
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;

    int32_t saved_calls {0};
    SparkParticleEditor editor {asset_path, &settings, &raw_resources, &baked_resources, [&saved_calls](string_view) { saved_calls++; }};

    CHECK(editor.GetAssetPath() == asset_path);
    CHECK_FALSE(editor.IsChanged());

    editor.BringToFront();

    // The window carries a stable "###" id suffix, which is what ImGui matches a window by
    string editor_window_title {strex("###SparkParticleEditor_{}", asset_path).str()};

    // Logging auto-expands the object tree so the per-node inspectors run instead of staying collapsed
    constexpr int32_t EDITOR_FRAMES {4};

    for (int32_t frame {0}; frame < EDITOR_FRAMES; frame++) {
        ImGui::NewFrame();
        ImGui::LogToBuffer(12);

        bool keep_open {true};
        REQUIRE_NOTHROW(keep_open = editor.Draw());
        CHECK(keep_open);

        ImGui::LogFinish();
        ImGui::Render();
    }

    // The editor's own controls live in a child window and only run when something is pressed
    constexpr std::array INFO_CONTROLS {"Adding mode", "Removing mode", "Naming mode", "Auto replay", "Respawn"};

    for (string_view control : INFO_CONTROLS) {
        INFO(control);
        REQUIRE(ImGuiTestHarness::ActivateChildItem(editor_window_title, {"Info"}, control));

        ImGui::NewFrame();
        ImGui::LogToBuffer(12);
        REQUIRE_NOTHROW((void)editor.Draw());
        ImGui::LogFinish();
        ImGui::Render();
    }

    editor.Hide();

    ImGui::NewFrame();
    REQUIRE_NOTHROW((void)editor.Draw());
    ImGui::Render();

    // Nothing above edits the asset, so the editor must not have written anything back
    CHECK(saved_calls == 0);
}
#endif

#if (FO_SPARK_PARTICLES)
TEST_CASE("MapperOpensTheConfiguredSparkEditorSourceAtStartup")
{
    string asset_path {"Particles/MapperEditorTest.spark"};
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    // The raw source is indexed in the Mapper's file system; the startup reads the setting from the same settings object
    auto raw_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("SparkEditorStartupRawSources")};
    raw_source->AddFile(asset_path, vector<uint8_t>(MAPPER_TEST_SPARK_ASSET.begin(), MAPPER_TEST_SPARK_ASSET.end()));
    mapper->MapsFileSys.AddCustomSource(std::move(raw_source));

    SECTION("AnIndexedSourceOpensItsEditor")
    {
        BakerTests::OverrideSetting(settings.Mapper.SparkEditorSource, asset_path);

        REQUIRE(ImGui::GetCurrentContext() == nullptr);
        ImGuiExt::Init();

        auto destroy_context {scope_exit([]() noexcept {
            safe_call([] {
                if (ImGui::GetCurrentContext() != nullptr) {
                    ImGui::DestroyContext();
                }
            });
        })};

        ImGuiIO& io {ImGui::GetIO()};
        io.DisplaySize = ImVec2 {1280.0f, 720.0f};
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;

        // The editor opens without the source browser being opened
        REQUIRE_NOTHROW(mapper->ParticleEditors.Initialize());

        for (int32_t frame {0}; frame < 2; frame++) {
            ImGui::NewFrame();
            REQUIRE_NOTHROW(mapper->ParticleEditors.DrawWindows());
            ImGui::Render();
        }

        CHECK(ImGuiTestHarness::FindWindow(strex("###SparkParticleEditor_{}", asset_path).str()));
        CHECK_FALSE(ImGuiTestHarness::FindWindow("SPARK Particle Editor"));
    }

    SECTION("AnUnindexedSourceFailsTheStartup")
    {
        BakerTests::OverrideSetting(settings.Mapper.SparkEditorSource, string {"Particles/NoSuchSource.spark"});

        CHECK_THROWS_AS(mapper->ParticleEditors.Initialize(), VerificationException);
    }

    SECTION("NoConfiguredSourceOpensNothing")
    {
        REQUIRE_NOTHROW(mapper->ParticleEditors.Initialize());
    }
}
#endif

TEST_CASE("MapperProcessesInputEventsAndDrawsFrame")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};

    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    // The key sweep below presses F11, which dumps the atlases, so the directories it writes are cleared
    // once the case is done
    set<string> tex_dumps_before {TexDumpArtifacts::CollectDumpDirs()};

    auto remove_tex_dumps {scope_exit([&tex_dumps_before]() noexcept { safe_call([&tex_dumps_before] { TexDumpArtifacts::RemoveNewDumpDirs(tex_dumps_before); }); })};

    mapper->InitIface();

    string body {MakeItemBlock(10, TILE_A, 5, 5) + MakeItemBlock(11, TILE_B, 7, 7)};
    auto map {mapper->LoadMapFromText("InputMap", "InputMap.fomap", MakeMapText(body))};
    REQUIRE(map);
    mapper->ShowMap(map);

    REQUIRE(ImGui::GetCurrentContext() == nullptr);
    ImGuiExt::Init();

    auto destroy_context {scope_exit([]() noexcept {
        safe_call([] {
            if (ImGui::GetCurrentContext() != nullptr) {
                ImGui::DestroyContext();
            }
        });
    })};

    ImGuiIO& io {ImGui::GetIO()};
    io.DisplaySize = ImVec2 {1280.0f, 720.0f};
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;

    auto make_key_event {[](InputEvent::EventType type, KeyCode code, string_view text = {}) {
        InputEvent ev {};
        ev.Type = type;

        if (type == InputEvent::EventType::KeyDownEvent) {
            ev.KeyDown.Code = code;
            ev.KeyDown.Text = string {text};
        }
        else {
            ev.KeyUp.Code = code;
        }

        return ev;
    }};

    SECTION("MouseAndWheelEventsAreProcessed")
    {
        ImGui::NewFrame();

        InputEvent move {};
        move.Type = InputEvent::EventType::MouseMoveEvent;
        move.MouseMove.MouseX = 100;
        move.MouseMove.MouseY = 100;
        move.MouseMove.DeltaX = 4;
        move.MouseMove.DeltaY = 4;
        REQUIRE_NOTHROW(mapper->ProcessMapperInputEvent(move));

        for (MouseButton button : {MouseButton::Left, MouseButton::Right, MouseButton::Middle}) {
            InputEvent down {};
            down.Type = InputEvent::EventType::MouseDownEvent;
            down.MouseDown.Button = button;
            REQUIRE_NOTHROW(mapper->ProcessMapperInputEvent(down));

            InputEvent up {};
            up.Type = InputEvent::EventType::MouseUpEvent;
            up.MouseUp.Button = button;
            REQUIRE_NOTHROW(mapper->ProcessMapperInputEvent(up));
        }

        InputEvent wheel {};
        wheel.Type = InputEvent::EventType::MouseWheelEvent;
        wheel.MouseWheel.Delta = 3;
        REQUIRE_NOTHROW(mapper->ProcessMapperInputEvent(wheel));
        wheel.MouseWheel.Delta = -3;
        REQUIRE_NOTHROW(mapper->ProcessMapperInputEvent(wheel));

        REQUIRE_NOTHROW(mapper->ProcessRightMouseInertia());

        ImGui::Render();
    }

    SECTION("SelectingAndDraggingOverTheMapDrivesTheEditorCursor")
    {
        auto mouse_move {[](int32_t x, int32_t y, int32_t dx, int32_t dy) {
            InputEvent ev {};
            ev.Type = InputEvent::EventType::MouseMoveEvent;
            ev.MouseMove.MouseX = x;
            ev.MouseMove.MouseY = y;
            ev.MouseMove.DeltaX = dx;
            ev.MouseMove.DeltaY = dy;
            return ev;
        }};

        auto mouse_button {[](InputEvent::EventType type, MouseButton button) {
            InputEvent ev {};
            ev.Type = type;

            if (type == InputEvent::EventType::MouseDownEvent) {
                ev.MouseDown.Button = button;
            }
            else {
                ev.MouseUp.Button = button;
            }

            return ev;
        }};

        // Press over the map, drag across it and release: this is the rubber-band selection path, which is
        // where the cursor modes, the hit tests and the selection move live
        for (int32_t mode : {MapperEngine::INT_MODE_ITEM, MapperEngine::INT_MODE_TILE, MapperEngine::INT_MODE_CRIT}) {
            mapper->SetActivePanelMode(mode);

            ImGui::NewFrame();
            REQUIRE_NOTHROW(mapper->ProcessMapperInputEvent(mouse_move(300, 300, 0, 0)));
            REQUIRE_NOTHROW(mapper->ProcessMapperInputEvent(mouse_button(InputEvent::EventType::MouseDownEvent, MouseButton::Left)));

            for (int32_t step {1}; step <= 4; step++) {
                REQUIRE_NOTHROW(mapper->ProcessMapperInputEvent(mouse_move(300 + step * 20, 300 + step * 15, 20, 15)));
                REQUIRE_NOTHROW(mapper->DrawMapperFrame());
            }

            REQUIRE_NOTHROW(mapper->ProcessMapperInputEvent(mouse_button(InputEvent::EventType::MouseUpEvent, MouseButton::Left)));
            REQUIRE_NOTHROW(mapper->DrawMapperFrame());
            ImGui::Render();
        }

        // With everything selected, pressing on a selected entity switches the drag into selection-move
        // instead of rubber-banding, so the press has to land on a hex that actually holds one
        mapper->SelectAll();
        REQUIRE_FALSE(mapper->SelectedEntities.empty());

        // Rather than deriving the screen point from a hex, ask the map itself where something is: the
        // press has to land on a hit-testable entity for the drag to become a selection move
        ptr<MapView> cur_map {mapper->GetCurMap()};
        cur_map->InstantScrollTo(mpos {5, 5});
        cur_map->RebuildMap();

        ipos32 hex_screen_pos {};
        bool found_entity {false};

        for (int32_t y {0}; y < 720 && !found_entity; y += 8) {
            for (int32_t x {0}; x < 1280 && !found_entity; x += 8) {
                if (cur_map->GetEntityAtScreen(ipos32 {x, y}, 0, false).first) {
                    hex_screen_pos = ipos32 {x, y};
                    found_entity = true;
                }
            }
        }

        CHECK(found_entity);

        ImGui::NewFrame();
        mapper->SetCurMode(MapperEngine::CUR_MODE_MOVE_SELECTION);
        REQUIRE_NOTHROW(mapper->ProcessMapperInputEvent(mouse_move(hex_screen_pos.x, hex_screen_pos.y, 0, 0)));
        REQUIRE_NOTHROW(mapper->ProcessMapperInputEvent(mouse_button(InputEvent::EventType::MouseDownEvent, MouseButton::Left)));

        for (int32_t step {1}; step <= 3; step++) {
            REQUIRE_NOTHROW(mapper->ProcessMapperInputEvent(mouse_move(hex_screen_pos.x + step * 24, hex_screen_pos.y + step * 18, 24, 18)));
            REQUIRE_NOTHROW(mapper->DrawMapperFrame());
        }

        REQUIRE_NOTHROW(mapper->ProcessMapperInputEvent(mouse_button(InputEvent::EventType::MouseUpEvent, MouseButton::Left)));
        REQUIRE_NOTHROW(mapper->DrawMapperFrame());
        ImGui::Render();

        // Placing mode drops a new object under the cursor
        ImGui::NewFrame();
        mapper->SetCurMode(MapperEngine::CUR_MODE_PLACE_OBJECT);
        REQUIRE_NOTHROW(mapper->ProcessMapperInputEvent(mouse_move(360, 340, 0, 0)));
        REQUIRE_NOTHROW(mapper->ProcessMapperInputEvent(mouse_button(InputEvent::EventType::MouseDownEvent, MouseButton::Left)));
        REQUIRE_NOTHROW(mapper->ProcessMapperInputEvent(mouse_button(InputEvent::EventType::MouseUpEvent, MouseButton::Left)));
        REQUIRE_NOTHROW(mapper->DrawMapperFrame());
        ImGui::Render();

        mapper->SetCurMode(MapperEngine::CUR_MODE_DEFAULT);
    }

    SECTION("SwitchingEdgeScrollOffStopsTheMap")
    {
        ptr<MapView> cur_map {mapper->GetCurMap()};
        mapper->WindowedMouseScroll = true;
        mapper->MousePos = {0, 10};
        REQUIRE(mapper->BeginMapperFrameInput());
        CHECK(mapper->ScrollMouseLeft);
        CHECK(cur_map->IsManualScrolling());

        // The cursor stays at the edge, only the switch changes
        mapper->WindowedMouseScroll = false;
        REQUIRE(mapper->BeginMapperFrameInput());
        CHECK_FALSE(mapper->ScrollMouseLeft);
        CHECK_FALSE(cur_map->IsManualScrolling());

        mapper->WindowedMouseScroll = true;
        REQUIRE(mapper->BeginMapperFrameInput());
        CHECK(mapper->ScrollMouseLeft);

        mapper->SetInputLocked(true);
        REQUIRE(mapper->BeginMapperFrameInput());
        CHECK_FALSE(mapper->ScrollMouseLeft);
        CHECK_FALSE(cur_map->IsManualScrolling());
    }

    SECTION("FullEditorFrameRenders")
    {
        // DrawMapperFrame drives the whole editor frame: map draw, interface events and every panel
        for (int32_t frame {0}; frame < 2; frame++) {
            ImGui::NewFrame();
            REQUIRE_NOTHROW(mapper->DrawMapperFrame());
            ImGui::Render();
        }
    }

    SECTION("FrameRendersAcrossZoomAndScrollStates")
    {
        // A denser map plus zoom/scroll changes walks far more of the map-view draw path than a
        // single static frame does
        string dense {};

        for (int32_t i {0}; i < 12; i++) {
            dense += MakeItemBlock(100 + i, TILE_A, 4 + i, 4 + (i % 3));
            dense += MakeItemBlock(200 + i, TILE_B, 6 + i, 8 + (i % 4));
        }

        auto dense_map {mapper->LoadMapFromText("DenseMap", "DenseMap.fomap", MakeMapText(dense))};
        REQUIRE(dense_map);
        mapper->ShowMap(dense_map);

        vector<float32_t> zooms {1.0f, 2.0f, 0.5f, 1.0f};

        for (float32_t zoom : zooms) {
            REQUIRE_NOTHROW(mapper->ChangeZoom(zoom));

            InputEvent scroll {};
            scroll.Type = InputEvent::EventType::MouseWheelEvent;
            scroll.MouseWheel.Delta = zoom > 1.0f ? 2 : -2;
            REQUIRE_NOTHROW(mapper->ProcessMapperInputEvent(scroll));

            ImGui::NewFrame();
            REQUIRE_NOTHROW(mapper->DrawMapperFrame());
            ImGui::Render();
        }

        // Selecting everything makes the frame draw selection decoration on every item too
        mapper->SelectAll();

        ImGui::NewFrame();
        REQUIRE_NOTHROW(mapper->DrawMapperFrame());
        ImGui::Render();

        mapper->UnloadMap(dense_map);
    }

    SECTION("KeyboardHotkeysAreProcessed")
    {
        ImGui::NewFrame();

        // The editor's hotkey tables are wide switch statements, so the whole common key range is walked
        vector<KeyCode> keys {
            KeyCode::Escape,
            KeyCode::Delete,
            KeyCode::Tab,
            KeyCode::Space,
            KeyCode::Up,
            KeyCode::Down,
            KeyCode::Left,
            KeyCode::Right,
            KeyCode::A,
            KeyCode::B,
            KeyCode::C,
            KeyCode::D,
            KeyCode::E,
            KeyCode::F,
            KeyCode::G,
            KeyCode::H,
            KeyCode::L,
            KeyCode::M,
            KeyCode::S,
            KeyCode::V,
            KeyCode::X,
            KeyCode::Z,
            KeyCode::C1,
            KeyCode::C2,
            KeyCode::C3,
            KeyCode::C0,
        };

        for (KeyCode key : keys) {
            REQUIRE_NOTHROW(mapper->HandlePrimaryMapperHotkeys(key, false));
            REQUIRE_NOTHROW(mapper->HandleShiftMapperHotkeys(key, false));
            REQUIRE_NOTHROW(mapper->HandleCtrlMapperHotkeys(key, false));
            REQUIRE_NOTHROW(mapper->UpdateArrowScrollKeys(key, KeyCode::None));
            REQUIRE_NOTHROW(mapper->UpdateArrowScrollKeys(KeyCode::None, key));
        }

        // The function keys drive the panel toggles, the view modes and the window state, and F8/F11/F12
        // reach through to the process-global app window, so the original state is put back afterwards
        bool saved_fullscreen {GetApp()->MainWindow.IsFullscreen()};

        auto restore_fullscreen {scope_exit([saved_fullscreen]() noexcept { safe_call([saved_fullscreen] { (void)GetApp()->MainWindow.ToggleFullscreen(saved_fullscreen); }); })};

        // With an entity selected and the inspector up, F9, Delete and Escape take their other branches.
        // This runs before the sweep below, which toggles the layer visibility a selection depends on
        mapper->SelectAll();
        REQUIRE_FALSE(mapper->SelectedEntities.empty());
        mapper->InspectorVisible = true;
        REQUIRE_NOTHROW(mapper->HandlePrimaryMapperHotkeys(KeyCode::F9, false));
        REQUIRE_NOTHROW(mapper->HandlePrimaryMapperHotkeys(KeyCode::F9, false));
        REQUIRE_NOTHROW(mapper->HandlePrimaryMapperHotkeys(KeyCode::Escape, false));
        REQUIRE_NOTHROW(mapper->HandlePrimaryMapperHotkeys(KeyCode::Delete, false));

        for (KeyCode function_key : {KeyCode::F1, KeyCode::F2, KeyCode::F3, KeyCode::F4, KeyCode::F5, KeyCode::F6, KeyCode::F7, KeyCode::F8, KeyCode::F9, KeyCode::F10, KeyCode::F11, KeyCode::F12}) {
            REQUIRE_NOTHROW(mapper->HandlePrimaryMapperHotkeys(function_key, false));
        }

        // The modifier state comes only from SDL, and a simulated key event does not set it, so these tables stay
        // unreachable from a test
        for (KeyCode shift_key : {KeyCode::F7, KeyCode::F11, KeyCode::C0, KeyCode::Numpad0, KeyCode::Tab}) {
            REQUIRE_NOTHROW(mapper->HandleShiftMapperHotkeys(shift_key, false));
        }

        for (KeyCode ctrl_key : {KeyCode::A, KeyCode::C, KeyCode::X, KeyCode::V, KeyCode::Z, KeyCode::Y, KeyCode::D, KeyCode::B}) {
            REQUIRE_NOTHROW(mapper->HandleCtrlMapperHotkeys(ctrl_key, false));
        }

        // Blocked hotkeys must take the early-out path instead of acting
        REQUIRE_NOTHROW(mapper->HandlePrimaryMapperHotkeys(KeyCode::Delete, true));
        REQUIRE_NOTHROW(mapper->HandleShiftMapperHotkeys(KeyCode::Delete, true));
        REQUIRE_NOTHROW(mapper->HandleCtrlMapperHotkeys(KeyCode::Z, true));

        REQUIRE_NOTHROW(mapper->ProcessMapperInputEvent(make_key_event(InputEvent::EventType::KeyDownEvent, KeyCode::A, "a")));
        REQUIRE_NOTHROW(mapper->ProcessMapperInputEvent(make_key_event(InputEvent::EventType::KeyUpEvent, KeyCode::A)));

        REQUIRE_NOTHROW(mapper->HandleMapperConsoleKeyDown(KeyCode::A, "a"));
        REQUIRE_NOTHROW(mapper->HandleMapperConsoleKeyDown(KeyCode::Back, {}));
        REQUIRE_NOTHROW(mapper->HandleMapperConsoleKeyDown(KeyCode::Return, {}));

        ImGui::Render();
    }
}

TEST_CASE("MapViewItemHitTestingUsesActiveItemSprites")
{
    GlobalSettings settings {MakeMapperTestSettings()};
    refcount_ptr<MapperEngine> mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};

    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    nptr<MapView> map {mapper->LoadMapFromText("ItemHitMap", "ItemHitMap.fomap", MakeMapText(MakeItemBlock(10, TILE_A, 8, 8)))};
    REQUIRE(map);
    mapper->ShowMap(map);

    ptr<MapView> map_ptr {map};
    map_ptr->InstantScrollTo(mpos {8, 8});
    map_ptr->RebuildMap();

    span<refcount_ptr<ItemHexView>> items {map_ptr->GetItems()};
    REQUIRE(items.size() == 1);
    ptr<ItemHexView> item {items.front()};
    REQUIRE(item->IsMapSpriteVisible());

    irect32 first_rect {item->GetMapSprite()->GetDrawRect()};
    ipos32 first_pos {map_ptr->MapToScreenPos({first_rect.x + first_rect.width / 2, first_rect.y + first_rect.height / 2})};
    bool item_egg {false};
    pair<nptr<ItemHexView>, nptr<const MapSprite>> first_hit {map_ptr->GetItemAtScreen(first_pos, item_egg, 0, false)};
    CHECK(first_hit.first == item);
    CHECK_FALSE(item_egg);

    map_ptr->MoveItem(item, mpos {9, 8});
    REQUIRE(item->IsMapSpriteVisible());

    irect32 moved_rect {item->GetMapSprite()->GetDrawRect()};
    ipos32 moved_pos {map_ptr->MapToScreenPos({moved_rect.x + moved_rect.width / 2, moved_rect.y + moved_rect.height / 2})};
    pair<nptr<ItemHexView>, nptr<const MapSprite>> moved_hit {map_ptr->GetItemAtScreen(moved_pos, item_egg, 0, false)};
    CHECK(moved_hit.first == item);

    map_ptr->DestroyItem(item);
    pair<nptr<ItemHexView>, nptr<const MapSprite>> removed_hit {map_ptr->GetItemAtScreen(moved_pos, item_egg, 0, false)};
    CHECK_FALSE(removed_hit.first);
}

TEST_CASE("MapperCritterPlacementRejectsOnlyPathfindingObstacles")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};

    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    auto map {mapper->LoadMapFromText("PlacementMap", "PlacementMap.fomap", MakeMapText(MakeCritterBlock(20, CRITTER_A, 6, 6)))};
    REQUIRE(map);
    mapper->ShowMap(map.as_ptr());

    ptr<MapView> map_ptr {map.as_ptr()};
    mpos occupied_hex {6, 6};
    hstring critter_pid {mapper->Hashes.to_hashed_string(CRITTER_A)};
    REQUIRE(map_ptr->GetCrittersOnHex(occupied_hex, CritterFindType::Any).size() == 1);
    ptr<CritterHexView> resident {map_ptr->GetCrittersOnHex(occupied_hex, CritterFindType::Any).front()};

    SECTION("AnObstacleOnTheHexRejectsThePlacement")
    {
        resident->SetPathfindingObstacle(true);

        CHECK_THROWS_AS(mapper->CreateCritter(critter_pid, occupied_hex), GenericException);
        CHECK(map_ptr->GetCrittersOnHex(occupied_hex, CritterFindType::Any).size() == 1);
    }

    SECTION("CrittersThatDoNotBlockPathfindingShareTheHex")
    {
        resident->SetPathfindingObstacle(false);

        ptr<CritterView> placed {mapper->CreateCritter(critter_pid, occupied_hex)};
        CHECK(placed->GetHex() == occupied_hex);
        CHECK(map_ptr->GetCrittersOnHex(occupied_hex, CritterFindType::Any).size() == 2);

        // Once the newcomer blocks pathfinding, the hex rejects the next placement although the resident still does not
        placed->SetPathfindingObstacle(true);
        CHECK_THROWS_AS(mapper->CreateCritter(critter_pid, occupied_hex), GenericException);
        CHECK(map_ptr->GetCrittersOnHex(occupied_hex, CritterFindType::Any).size() == 2);
    }
}

TEST_CASE("MapViewLightingAndViewportOperations")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};

    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    // A light-emitting item drives the light fan machinery: tracing, marking the fan ends and cleaning it up
    // on every rebuild. Without a light source those paths never run, whatever else the map contains
    string light_props {"LightSource = true\nLightIntensity = 50\nLightDistance = 6\nLightFlags = 0\nLightColor = 0xFFFFFFFF"};
    string body {MakeItemBlock(10, TILE_A, 8, 8, light_props) + MakeItemBlock(11, TILE_B, 12, 12, light_props) + MakeItemBlock(12, TILE_A, 5, 5)};

    // A map critter exercises the critter map view alongside the item paths. Its light properties are
    // client-scoped, so they cannot be authored in the map text and are switched on at runtime below
    body += MakeCritterBlock(20, CRITTER_A, 6, 6);
    body += MakeCritterBlock(21, CRITTER_A, 10, 10);

    auto map {mapper->LoadMapFromText("LightMap", "LightMap.fomap", MakeMapText(body))};
    REQUIRE(map);
    mapper->ShowMap(map);

    ptr<MapView> map_ptr {map};

    for (auto& map_critter : map_ptr->GetCritters()) {
        map_critter->SetLightSource(true);
        map_critter->SetLightIntensity(int8_t {50});
        map_critter->SetLightDistance(int16_t {6});
    }

    map_ptr->RebuildMap();

    SECTION("CritterViewsAnimateAndMoveOverFrames")
    {
        // A critter view only advances its animation while the map is processed, so nothing under the
        // per-frame animation walk runs in a test that just builds the map and looks at it
        auto critters {map_ptr->GetCritters()};
        REQUIRE_FALSE(critters.empty());

        ptr<CritterHexView> critter {critters.front()};

        auto process_frames {[&map_ptr](int32_t count) {
            for (int32_t frame {0}; frame < count; frame++) {
                REQUIRE_NOTHROW(map_ptr->Process());
            }
        }};

        // Queued animations play one after another, and appending adds to the queue instead of replacing
        REQUIRE_NOTHROW(critter->AppendAnim(static_cast<CritterStateAnim>(1), static_cast<CritterActionAnim>(1), nullptr));
        REQUIRE_NOTHROW(critter->AppendAnim(static_cast<CritterStateAnim>(1), static_cast<CritterActionAnim>(3), nullptr));
        process_frames(12);

        // Direction changes and the view refresh rebuild the sprite the animation walks over
        for (int32_t dir {0}; dir < 6; dir++) {
            REQUIRE_NOTHROW(critter->ChangeLookDir(mdir {numeric_cast<uint8_t>(dir)}));
            REQUIRE_NOTHROW(critter->ChangeMoveDir(mdir {numeric_cast<uint8_t>(dir)}));
            process_frames(2);
        }

        REQUIRE_NOTHROW(critter->RefreshView(false));
        REQUIRE_NOTHROW(critter->RefreshView(true));
#if FO_ENABLE_3D
        REQUIRE_NOTHROW(critter->RefreshModel());
#endif
        process_frames(4);

        ignore_unused(critter->IsAnimPlaying());
        ignore_unused(critter->IsMoving());

        // The screen position is the middle of the view rect's top edge without any offset
        irect32 view_rect {critter->GetViewRect()};
        ipos32 expected_top_pos {map_ptr->MapToScreenPos({view_rect.x + view_rect.width / 2, view_rect.y})};
        ipos32 top_pos {};
        CHECK(critter->GetTopScreenPos(top_pos));
        CHECK(top_pos == expected_top_pos);

        // A hidden sprite keeps its place on the map
        critter->SetSpriteVisiblity(false);
        ipos32 hidden_top_pos {};
        CHECK(critter->GetTopScreenPos(hidden_top_pos));
        CHECK(hidden_top_pos == expected_top_pos);
    }

    SECTION("LightSourcesSurviveRebuildsAndMoves")
    {
        REQUIRE_NOTHROW(map_ptr->RebuildMap());

        auto items {map_ptr->GetItems()};
        REQUIRE_FALSE(items.empty());

        // Moving a light source retraces its fan from the new hex
        for (auto& item : items) {
            if (item->GetLightSource()) {
                REQUIRE_NOTHROW(map_ptr->MoveItem(item, mpos {9, 9}));
                break;
            }
        }

        REQUIRE_NOTHROW(map_ptr->RebuildMap());
    }

    SECTION("CritterViewsProcessAnimationAndVisibility")
    {
        auto critters {map_ptr->GetCritters()};
        REQUIRE_FALSE(critters.empty());

        for (auto& cr : critters) {
            ptr<CritterHexView> cr_ptr {cr};

            REQUIRE_NOTHROW(cr_ptr->RefreshView());
            REQUIRE_NOTHROW(cr_ptr->ChangeDir(mdir {2}));
            REQUIRE_NOTHROW(cr_ptr->StopAnim());
            REQUIRE_NOTHROW(cr_ptr->Process());
        }

        REQUIRE_NOTHROW(map_ptr->Process());
        REQUIRE_NOTHROW(map_ptr->RebuildMap());
    }

    SECTION("ScrollingAndZoomingRetraceTheVisibleArea")
    {
        REQUIRE_NOTHROW(map_ptr->ChangeZoom(1.5f, fpos32 {}));
        REQUIRE_NOTHROW(map_ptr->ChangeZoom(0.5f, fpos32 {}));
        REQUIRE_NOTHROW(map_ptr->ChangeZoom(1.0f, fpos32 {}));

        REQUIRE_NOTHROW(map_ptr->InstantScrollTo(mpos {12, 12}));
        REQUIRE_NOTHROW(map_ptr->InstantScrollTo(mpos {2, 2}));

        // Auto-scroll and auto-zoom advance from the frame delta, so the pumping has to let real time pass
        // between frames or the animation steps are all zero-length and never run
        REQUIRE_NOTHROW(map_ptr->ScrollToHex(mpos {8, 8}, ipos16 {}, 5, false));

        for (int32_t i {0}; i < 8; i++) {
            mapper->GameTime.FrameAdvance(true);
            REQUIRE_NOTHROW(map_ptr->Process());
            std::this_thread::sleep_for(std::chrono::milliseconds {12});
        }

        REQUIRE_NOTHROW(map_ptr->ApplyScrollOffset(ipos32 {20, 20}, 5, false));

        for (int32_t i {0}; i < 8; i++) {
            mapper->GameTime.FrameAdvance(true);
            REQUIRE_NOTHROW(map_ptr->Process());
            std::this_thread::sleep_for(std::chrono::milliseconds {12});
        }

        REQUIRE_NOTHROW(map_ptr->SetScreenSize(isize32 {800, 600}));
        REQUIRE_NOTHROW(map_ptr->SetScreenSize(isize32 {1024, 768}));
    }

    SECTION("TheMapDrawsWithLights")
    {
        REQUIRE(ImGui::GetCurrentContext() == nullptr);
        ImGuiExt::Init();

        auto destroy_context {scope_exit([]() noexcept {
            safe_call([] {
                if (ImGui::GetCurrentContext() != nullptr) {
                    ImGui::DestroyContext();
                }
            });
        })};

        ImGuiIO& io {ImGui::GetIO()};
        io.DisplaySize = ImVec2 {1280.0f, 720.0f};
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;

        for (int32_t frame {0}; frame < 3; frame++) {
            ImGui::NewFrame();
            REQUIRE_NOTHROW(map_ptr->Process());
            REQUIRE_NOTHROW(map_ptr->DrawMap());
            ImGui::Render();
        }
    }
}

TEST_CASE("MapperSavesMapsToADiskMapsRoot")
{
    // Saving resolves the on-disk Maps root from an existing map container, so the fixture needs a real
    // directory with a reference .fomap in it - a memory-only resource set can never reach this path
    auto maps_dir {std::filesystem::temp_directory_path() / std::format("fo_engine_mapper_save_test_{}", std::chrono::steady_clock::now().time_since_epoch().count())};
    std::error_code remove_error {};
    std::filesystem::remove_all(maps_dir, remove_error);
    std::filesystem::create_directories(maps_dir);

    auto cleanup_maps_dir {scope_exit([maps_dir]() noexcept {
        safe_call([maps_dir] {
            std::error_code ignored {};
            std::filesystem::remove_all(maps_dir, ignored);
        });
    })};

    string reference_map {MakeMapText(MakeItemBlock(10, TILE_A, 5, 5))};
    REQUIRE(fs::write_file((maps_dir / "ReferenceMap.fomap").generic_string(), reference_map));

    string first_sibling {"[ProtoMap]\n$Name = FirstMap\n# first sibling spelling\nSize = 32 32\nWorkHex = 0 0\n\n" + MakeItemBlock(30, TILE_A, 5, 5)};
    string middle_sibling {"[ProtoMap]\n$Name = MiddleMap\n# middle sibling spelling\nSize = 32 32\nWorkHex = 0 0\n\n" + MakeItemBlock(31, TILE_B, 6, 6)};
    string last_sibling {"[ProtoMap]\n$Name = LastMap\n# last sibling spelling\nSize = 32 32\nWorkHex = 0 0\n\n[$Name/Item]\n$Id = 32\n$Proto = MapperMergeTileA\nHex = 7 7\n"};
    REQUIRE(fs::write_file((maps_dir / "CombinedMaps.fomap").generic_string(), first_sibling + middle_sibling + last_sibling));

    string first_tail_sibling {"[ProtoMap]\n$Name = TailFirst\nSize = 32 32\nWorkHex = 0 0\n\n" + MakeItemBlock(40, TILE_A, 8, 8)};
    string untouched_tail_sibling {"[ProtoMap]\n$Name = TailLast\n# preserve this noncanonical tail\nSize = 32 32\nWorkHex = 0 0\n\n" + MakeItemBlock(41, TILE_B, 9, 9) + "\n\n"};
    REQUIRE(fs::write_file((maps_dir / "UntouchedTail.fomap").generic_string(), first_tail_sibling + untouched_tail_sibling));

    auto check_terminal_newline {[](const string& saved) {
        REQUIRE_FALSE(saved.empty());
        CHECK(saved.ends_with("\n"));
        CHECK_FALSE(saved.ends_with("\n\n"));
    }};

    auto settings {MakeMapperTestSettings()};
    BakerTests::OverrideSetting(settings.Baking.ProtoFileExtensions, vector<string> {"fopro", "fomap"});
    auto pack_config {ConfigFile(strex("[ResourcePack]\nName = MapperSaveTestPack\nInputDirs = {}\n", maps_dir.generic_string()).str())};
    settings.ApplyConfigFile(pack_config, "");

    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};

    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    auto map {mapper->LoadMapFromText("SaveMap", "SaveMap.fomap", MakeMapText(MakeItemBlock(11, TILE_B, 6, 6)))};
    REQUIRE(map);
    mapper->ShowMap(map);

    SECTION("CanonicalTextPreservesInternalSeparatorsAndOneTerminalNewline")
    {
        string saved {map->SaveToText("SavedRoundTrip")};
        check_terminal_newline(saved);
        CHECK(saved.find("\n\n[$Name/Item]\n") != string::npos);

        auto reloaded {mapper->LoadMapFromText("SavedRoundTrip", "SavedRoundTrip.fomap", saved)};
        REQUIRE(reloaded);
        REQUIRE(reloaded->GetItems().size() == 1);
        CHECK(reloaded->GetItems().front()->GetId() == ident_t {11});
        CHECK(reloaded->SaveToText("SavedRoundTrip") == saved);

        auto empty {mapper->LoadMapFromText("EmptyMap", "EmptyMap.fomap", MakeMapText(""))};
        REQUIRE(empty);
        string empty_saved {empty->SaveToText("EmptyRoundTrip")};
        check_terminal_newline(empty_saved);

        auto empty_reloaded {mapper->LoadMapFromText("EmptyRoundTrip", "EmptyRoundTrip.fomap", empty_saved)};
        REQUIRE(empty_reloaded);
        CHECK(empty_reloaded->GetItems().empty());
        CHECK(empty_reloaded->SaveToText("EmptyRoundTrip") == empty_saved);
    }

    SECTION("SavingADeclaredSingleMapUsesItsDiskContainer")
    {
        auto reference {mapper->LoadMap("ReferenceMap")};
        REQUIRE(reference);
        reference->SetWorkHex(mpos {3, 4});

        REQUIRE_NOTHROW(mapper->SaveMap(reference, "ReferenceMap"));
        auto saved {fs::read_file((maps_dir / "ReferenceMap.fomap").generic_string())};
        REQUIRE(saved);
        check_terminal_newline(*saved);
        CHECK(saved->find("WorkHex = 3 4\n") != string::npos);
        CHECK(saved->find("\n\n[$Name/Item]\n") != string::npos);

        REQUIRE_NOTHROW(mapper->SaveMap(reference, "ReferenceMap"));
        CHECK(fs::read_file((maps_dir / "ReferenceMap.fomap").generic_string()) == saved);
    }

    SECTION("ReplacingAContainerMapPreservesSeparatorsAndExactSiblings")
    {
        for (string_view selected_name : {"FirstMap", "MiddleMap", "LastMap"}) {
            DYNAMIC_SECTION(selected_name)
            {
                auto selected {mapper->LoadMap(selected_name)};
                REQUIRE(selected);
                selected->SetWorkHex(mpos {3, 4});

                string selected_text {selected->SaveToText(selected_name)};
                check_terminal_newline(selected_text);
                REQUIRE_NOTHROW(mapper->SaveMap(selected, selected_name));
                auto saved {fs::read_file((maps_dir / "CombinedMaps.fomap").generic_string())};
                REQUIRE(saved);
                check_terminal_newline(*saved);

                string expected {};

                if (selected_name == "FirstMap") {
                    expected = selected_text + "\n" + middle_sibling + last_sibling;
                }
                else if (selected_name == "MiddleMap") {
                    expected = first_sibling + selected_text + "\n" + last_sibling;
                }
                else {
                    expected = first_sibling + middle_sibling + selected_text;
                }

                CHECK(*saved == expected);
                REQUIRE_NOTHROW(mapper->SaveMap(selected, selected_name));
                CHECK(fs::read_file((maps_dir / "CombinedMaps.fomap").generic_string()) == saved);

                for (string_view reloaded_name : {"FirstMap", "MiddleMap", "LastMap"}) {
                    auto reloaded {mapper->LoadMapFromText(reloaded_name, "CombinedMaps.fomap", *saved)};
                    REQUIRE(reloaded);
                    REQUIRE(reloaded->GetItems().size() == 1);

                    if (reloaded_name == selected_name) {
                        CHECK(reloaded->GetWorkHex() == mpos {3, 4});
                    }
                }
            }
        }
    }

    SECTION("ReplacingFirstMapDoesNotTrimAnUntouchedSiblingTail")
    {
        auto selected {mapper->LoadMap("TailFirst")};
        REQUIRE(selected);
        selected->SetWorkHex(mpos {3, 4});

        string selected_text {selected->SaveToText("TailFirst")};
        check_terminal_newline(selected_text);
        REQUIRE_NOTHROW(mapper->SaveMap(selected, "TailFirst"));
        auto saved {fs::read_file((maps_dir / "UntouchedTail.fomap").generic_string())};
        REQUIRE(saved);
        CHECK(*saved == selected_text + "\n" + untouched_tail_sibling);
        CHECK(saved->ends_with(untouched_tail_sibling));

        REQUIRE_NOTHROW(mapper->SaveMap(selected, "TailFirst"));
        CHECK(fs::read_file((maps_dir / "UntouchedTail.fomap").generic_string()) == saved);
    }

    SECTION("SavingIntoASubDirectoryWritesTheFile")
    {
        REQUIRE_NOTHROW(mapper->SaveMapToDir(map, "Generated", "SavedByTest"));
        CHECK(std::filesystem::exists(maps_dir / "Generated" / "SavedByTest.fomap"));
        auto saved {fs::read_file((maps_dir / "Generated" / "SavedByTest.fomap").generic_string())};
        REQUIRE(saved);
        check_terminal_newline(*saved);
        CHECK(saved->find("\n\n[$Name/Item]\n") != string::npos);

        // Re-saving the same name overwrites in place instead of appending a second container
        REQUIRE_NOTHROW(mapper->SaveMapToDir(map, "Generated", "SavedByTest"));
        CHECK(std::filesystem::exists(maps_dir / "Generated" / "SavedByTest.fomap"));
        CHECK(fs::read_file((maps_dir / "Generated" / "SavedByTest.fomap").generic_string()) == saved);
    }

    SECTION("SavingUnderTheReferenceContainerSplicesIntoIt")
    {
        // SaveMap falls back to the first source file's directory when the map has no container of its
        // own, which in this fixture is the working directory - so the sandboxed writer is used instead
        REQUIRE_NOTHROW(mapper->SaveMapToDir(map, "", "SaveMap"));
        CHECK(std::filesystem::exists(maps_dir / "SaveMap.fomap"));
    }

    SECTION("TheMapListWindowEnumeratesTheDiskMapsRoot")
    {
        REQUIRE(ImGui::GetCurrentContext() == nullptr);
        ImGuiExt::Init();

        auto destroy_context {scope_exit([]() noexcept {
            safe_call([] {
                if (ImGui::GetCurrentContext() != nullptr) {
                    ImGui::DestroyContext();
                }
            });
        })};

        ImGuiIO& io {ImGui::GetIO()};
        io.DisplaySize = ImVec2 {1280.0f, 720.0f};
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;

        mapper->MapListWindowVisible = true;

        for (int32_t frame {0}; frame < 3; frame++) {
            ImGui::NewFrame();
            ImGui::LogToBuffer(12);
            REQUIRE_NOTHROW(mapper->DrawMapListWindowImGui());
            ImGui::LogFinish();
            ImGui::Render();
        }
    }

    SECTION("SavingAnUnloadedMapIsRejected")
    {
        auto other {mapper->LoadMapFromText("OtherMap", "OtherMap.fomap", MakeMapText(MakeItemBlock(12, TILE_A, 7, 7)))};
        REQUIRE(other);

        // The engine's only owning reference lives in LoadedMaps, so unloading destroys the view outright. Hold
        // an own reference across it, or the rejection below reads freed memory instead of exercising the guard
        ptr<MapView> other_view {other};
        refcount_ptr<MapView> unloaded {refcount_ptr<MapView>::from_addref(other_view.get())};

        mapper->UnloadMap(other_view);

        CHECK_THROWS(mapper->SaveMapToDir(unloaded, "Generated", "NotLoaded"));
    }
}

TEST_CASE("MapperConsoleCommands")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};

    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    SECTION("EmptyAndUnknownInputIsIgnored")
    {
        REQUIRE_NOTHROW(mapper->ParseCommand(""));
        REQUIRE_NOTHROW(mapper->ParseCommand("no leading sigil"));
        REQUIRE_NOTHROW(mapper->ParseCommand("*"));
        REQUIRE_NOTHROW(mapper->ParseCommand("*unknown-subcommand"));
    }

    SECTION("MapLifecycleCommandsRunAgainstAFreshMap")
    {
        REQUIRE_NOTHROW(mapper->ParseCommand("*new"));
        REQUIRE(mapper->GetCurMap());

        REQUIRE_NOTHROW(mapper->ParseCommand("*size 40 40"));
        REQUIRE_NOTHROW(mapper->ParseCommand("*reverse-light"));
        REQUIRE_NOTHROW(mapper->ParseCommand("*merge-items"));
        REQUIRE_NOTHROW(mapper->ParseCommand("*break-items"));
        REQUIRE_NOTHROW(mapper->ParseCommand("*unload"));
    }

    SECTION("LoadAndSaveCommandsReportTheirOutcome")
    {
        // Both sigils validate the name before touching the filesystem
        REQUIRE_NOTHROW(mapper->ParseCommand("~"));
        REQUIRE_NOTHROW(mapper->ParseCommand("~NoSuchMapName"));
        REQUIRE_NOTHROW(mapper->ParseCommand("^"));
        REQUIRE_NOTHROW(mapper->ParseCommand("^SomeName"));
    }

    SECTION("ScriptAndAnimationCommandsHandleAMissingTarget")
    {
        REQUIRE_NOTHROW(mapper->ParseCommand("#"));
        REQUIRE_NOTHROW(mapper->ParseCommand("#NoSuchFunction argument"));
        REQUIRE_NOTHROW(mapper->ParseCommand("@"));
        REQUIRE_NOTHROW(mapper->ParseCommand("@1 2"));
    }

    SECTION("AnimationCommandsWalkTheCrittersOfALoadedMap")
    {
        auto map {mapper->LoadMapFromText("ConsoleMap", "ConsoleMap.fomap", MakeMapText(MakeItemBlock(10, TILE_A, 5, 5)))};
        REQUIRE(map);
        mapper->ShowMap(map);

        REQUIRE_NOTHROW(mapper->ParseCommand("@1 2"));
        REQUIRE_NOTHROW(mapper->ParseCommand("@"));
    }

    SECTION("ConsoleTypingReachesTheParser")
    {
        // The console edit buffer accumulates characters and submits on Return
        mapper->HandleMapperConsoleKeyDown(KeyCode::Return, {});

        for (char ch : string {"*new"}) {
            mapper->HandleMapperConsoleKeyDown(KeyCode::A, string {ch});
        }

        REQUIRE_NOTHROW(mapper->HandleMapperConsoleKeyDown(KeyCode::Return, {}));
    }
}

TEST_CASE("MapperDynamicItemAuthoringRejectsUndeliveredOverrides")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};
    auto map {mapper->LoadMapFromText("DynamicAuthoring", "DynamicAuthoring.fomap", MakeMapText(MakeItemBlock(10, SCENERY_A, 8, 8)))};
    REQUIRE(map);
    mapper->ShowMap(map);
    auto item {map->GetItems().front().as_ptr()};
    REQUIRE_FALSE(item->GetStatic());

    SECTION("Constants and persistent NoSync data reject zero false and empty overrides atomically")
    {
        for (auto [name, value] : {pair<string_view, string_view> {"AuthoringNumber", "0"}, {"AuthoringFlag", "False"}, {"AuthoringText", ""}, {"AuthoringList", ""}, {"AuthoringPrivate", "1"}, {"DrawFlatten", "True"}, {"AuthoringClient", "0"}}) {
            auto prop {item->GetProperties()->GetRegistrar()->FindProperty(name)};
            REQUIRE(prop);
            string before {item->GetProperties()->SavePropertyToText(prop)};
            CHECK_FALSE(mapper->ApplyEntityPropertyText(item, prop, value));
            CHECK(item->GetProperties()->SavePropertyToText(prop) == before);
            CHECK_FALSE(mapper->IsMapDirty(map));
        }
    }

    SECTION("Equal prototype values are accepted without a dirty change")
    {
        for (auto name : {"AuthoringNumber", "AuthoringClient"}) {
            auto prop {item->GetProperties()->GetRegistrar()->FindProperty(name)};
            REQUIRE(prop);
            CHECK(mapper->ApplyEntityPropertyText(item, prop, "20"));
            CHECK_FALSE(mapper->IsMapDirty(map));
        }
    }

    SECTION("Static placements retain client-only configuration overrides")
    {
        auto static_map {mapper->LoadMapFromText("StaticClient", "StaticClient.fomap", MakeMapText(MakeItemBlock(20, SCENERY_A, 12, 12, "Static = True\nAuthoringClient = 0")))};
        REQUIRE(static_map);
        auto static_item {static_map->GetItems().front().as_ptr()};
        auto prop {static_item->GetProperties()->GetRegistrar()->FindProperty("AuthoringClient")};
        REQUIRE(prop);
        CHECK(static_item->GetProperties()->GetValueFast<int32_t>(prop) == 0);
        CHECK_NOTHROW(static_map->SaveToText("StaticClient"));
    }

    SECTION("Existing public owner and server channels remain authorable")
    {
        for (auto name : {"LightDistance", "AuthoringOwner", "AuthoringServer"}) {
            auto prop {item->GetProperties()->GetRegistrar()->FindProperty(name)};
            REQUIRE(prop);
            CHECK(mapper->ApplyEntityPropertyText(item, prop, "3"));
            CHECK(item->GetProperties()->SavePropertyToText(prop) == "3");
        }

        CHECK_NOTHROW(map->SaveToText("AllowedChannels"));
    }

    SECTION("Static transition checks all overrides before committing")
    {
        auto static_map {mapper->LoadMapFromText("StaticAuthoring", "StaticAuthoring.fomap", MakeMapText(MakeItemBlock(20, TILE_A, 12, 12, "DrawFlatten = True")))};
        REQUIRE(static_map);
        mapper->ShowMap(static_map);
        auto static_item {static_map->GetItems().front().as_ptr()};
        CHECK_FALSE(mapper->ApplyEntityPropertyText(static_item, static_item->GetPropertyStatic(), "False"));
        CHECK(static_item->GetStatic());
        CHECK(static_item->GetDrawFlatten());
        CHECK_FALSE(mapper->IsMapDirty(static_map));
    }

    SECTION("A rejected dynamic sibling leaves the primary static item unchanged")
    {
        string body {MakeItemBlock(20, TILE_A, 12, 12) + MakeItemBlock(21, TILE_A, 13, 12, "Static = False")};
        auto mixed_map {mapper->LoadMapFromText("MixedAuthoring", "MixedAuthoring.fomap", MakeMapText(body))};
        REQUIRE(mixed_map);
        mapper->ShowMap(mixed_map);
        auto primary {mixed_map->GetItem(ident_t {20})};
        auto sibling {mixed_map->GetItem(ident_t {21})};
        REQUIRE(primary);
        REQUIRE(sibling);
        auto prop {primary->GetProperties()->GetRegistrar()->FindProperty("AuthoringNumber")};
        REQUIRE(prop);
        CHECK_FALSE(mapper->ApplyEntityPropertyText(primary, prop, "30"));
        CHECK(primary->GetProperties()->GetValueFast<int32_t>(prop) == 0);
        CHECK(sibling->GetProperties()->GetValueFast<int32_t>(prop) == 0);
        CHECK_FALSE(mapper->IsMapDirty(mixed_map));
    }

    SECTION("Manual source text cannot load an undelivered override")
    {
        CHECK_FALSE(mapper->LoadMapFromText("InvalidDynamic", "InvalidDynamic.fomap", MakeMapText(MakeItemBlock(30, SCENERY_A, 10, 10, "AuthoringNumber = 0"))));
    }

    SECTION("A worn item keeps its properties through copies and history")
    {
        bool paste {GENERATE(false, true)};
        auto cr {map->AddMapperCritter(mapper->Hashes.to_hashed_string(CRITTER_A), mpos {12, 12}, mdir {}, nullptr)};
        auto proto {mapper->GetProtoItem(item->GetProtoId())};
        REQUIRE(proto);
        auto carried {cr->AddMapperInvItem(map->GenTempEntityId(), proto, nullptr)};
        auto child {carried->AddMapperInnerItem(map->GenTempEntityId(), proto, nullptr)};
        auto prop {carried->GetProperties()->GetRegistrar()->FindProperty("AuthoringPublic")};
        REQUIRE(prop);
        REQUIRE(mapper->ApplyEntityPropertyText(carried, prop, "257"));
        REQUIRE(mapper->ApplyEntityPropertyText(carried, carried->GetPropertyLightDistance(), "7"));
        REQUIRE(mapper->ApplyEntityPropertyText(child, child->GetPropertyLightDistance(), "5"));

        mapper->SelectClear();

        if (paste) {
            mapper->SelectAdd(cr);
            mapper->BufferCopy();
            mapper->BufferPaste();
        }
        else {
            REQUIRE(mapper->CloneEntity(cr));
        }

        REQUIRE(mapper->SelectedEntities.size() == 1);
        ident_t copy_id {mapper->SelectedEntities.front()->GetId()};
        REQUIRE(copy_id != cr->GetId());

        auto verify_copy {[&] {
            auto copy {map->GetCritter(copy_id)};
            REQUIRE(copy);
            REQUIRE(copy->GetInvItems().size() == 1);
            auto copy_item {copy->GetInvItems().front().as_ptr()};
            CHECK(copy_item->GetId() != carried->GetId());
            CHECK(copy_item->GetCritterId() == copy_id);
            CHECK(copy_item->GetProperties()->GetValueFast<int32_t>(prop) == 257);
            CHECK(copy_item->GetLightDistance() == 7);
            REQUIRE(copy_item->GetInnerItems().size() == 1);
            auto copy_child {copy_item->GetInnerItems().front().as_ptr()};
            CHECK(copy_child->GetContainerId() == copy_item->GetId());
            CHECK(copy_child->GetLightDistance() == 5);
        }};

        verify_copy();
        REQUIRE(mapper->ExecuteUndo());
        CHECK_FALSE(map->GetCritter(copy_id));
        REQUIRE(mapper->ExecuteRedo());
        verify_copy();
    }

    SECTION("An edit of a worn item redraws the critter")
    {
        auto cr {map->AddMapperCritter(mapper->Hashes.to_hashed_string(CRITTER_A), mpos {12, 12}, mdir {}, nullptr)};
        auto proto {mapper->GetProtoItem(item->GetProtoId())};
        REQUIRE(proto);
        auto carried {cr->AddMapperInvItem(map->GenTempEntityId(), proto, nullptr)};
        auto child {carried->AddMapperInnerItem(map->GenTempEntityId(), proto, nullptr)};
        auto prop {carried->GetProperties()->GetRegistrar()->FindProperty("AuthoringPublic")};
        REQUIRE(prop);

        int32_t redraws {};
        Entity::EventCallbackData redraw {};
        redraw.Callback = [&redraws](FuncCallData&) {
            redraws++;
            return Entity::EventResult::ContinueChain;
        };
        redraw.SubscriptionPtr = reinterpret_cast<uintptr_t>(&redraws);
        mapper->OnCritterAnimationPlaybackInit.Subscribe(std::move(redraw));
        auto unsubscribe {scope_exit([&]() noexcept { mapper->OnCritterAnimationPlaybackInit.Unsubscribe(reinterpret_cast<uintptr_t>(&redraws)); })};

        REQUIRE(mapper->ApplyEntityPropertyText(carried, prop, "257"));
        CHECK(redraws == 1);
        REQUIRE(mapper->ApplyEntityPropertyText(carried, carried->GetPropertyLightDistance(), "7"));
        CHECK(redraws == 2);
        REQUIRE(mapper->ApplyEntityPropertyText(carried, prop, "257"));
        REQUIRE(mapper->ApplyEntityPropertyText(child, prop, "257"));
        CHECK(redraws == 2);
    }

    SECTION("A critter is drawn with the items it wears after every inventory change")
    {
        bool paste {GENERATE(false, true)};
        ident_t cr_id {20};
        ident_t worn_id {21};
        auto drawn {TrackDrawnInventory(mapper)};

        string body {MakeCritterBlock(20, CRITTER_A, 12, 12) + MakeItemBlock(21, SCENERY_A, 0, 0, "Ownership = CritterInventory\nCritterId = 20\nAuthoringPublic = 257")};
        auto worn_map {mapper->LoadMapFromText("WornItems", "WornItems.fomap", MakeMapText(body))};
        REQUIRE(worn_map);
        mapper->ShowMap(worn_map);
        auto cr {worn_map->GetCritter(cr_id)};
        REQUIRE(cr);
        auto worn {cr->GetInvItem(worn_id)};
        REQUIRE(worn);
        CHECK(drawn->at(cr_id) == 257);

        auto mark {worn->GetProperties()->GetRegistrar()->FindProperty("AuthoringPublic")};
        REQUIRE(mark);
        REQUIRE(mapper->ApplyEntityPropertyText(worn, mark, "513"));
        CHECK(drawn->at(cr_id) == 513);

        mapper->DeleteEntity(worn);
        CHECK(drawn->at(cr_id) == 0);
        REQUIRE(mapper->ExecuteUndo());
        CHECK(drawn->at(cr_id) == 513);

        mapper->SelectClear();

        if (paste) {
            mapper->SelectAdd(cr);
            mapper->BufferCopy();
            mapper->BufferPaste();
        }
        else {
            REQUIRE(mapper->CloneEntity(cr));
        }

        REQUIRE(mapper->SelectedEntities.size() == 1);
        ident_t copy_id {mapper->SelectedEntities.front()->GetId()};
        REQUIRE(copy_id != cr_id);
        CHECK(drawn->at(copy_id) == 513);

        REQUIRE(mapper->ExecuteUndo());
        drawn->erase(copy_id);
        REQUIRE(mapper->ExecuteRedo());
        CHECK(drawn->at(copy_id) == 513);

        drawn->erase(cr_id);
        (void)mapper->CreateItem(mapper->Hashes.to_hashed_string(SCENERY_A), mpos {}, cr);
        CHECK(drawn->at(cr_id) == 513);
    }

    SECTION("Save and clone creation reject direct raw property bypasses")
    {
        auto prop {item->GetProperties()->GetRegistrar()->FindProperty("AuthoringList")};
        REQUIRE(prop);
        item->GetPropertiesForEdit()->ApplyPropertyFromText(prop, "");
        CHECK_THROWS_AS(map->SaveToText("InvalidRaw"), MapLoaderException);
        size_t before_count {map->GetItems().size()};
        CHECK_THROWS_AS(map->AddMapperItem(item->GetProtoId(), mpos {10, 10}, item->GetProperties()), MapLoaderException);
        CHECK(map->GetItems().size() == before_count);

        auto cr {map->AddMapperCritter(mapper->Hashes.to_hashed_string(CRITTER_A), mpos {12, 12}, mdir {}, nullptr)};
        auto proto {mapper->GetProtoItem(item->GetProtoId())};
        REQUIRE(proto);
        CHECK_THROWS_AS(cr->AddMapperInvItem(ident_t {101}, proto, item->GetProperties()), MapLoaderException);
        CHECK(cr->GetInvItems().empty());
        CHECK_THROWS_AS(item->AddMapperInnerItem(ident_t {102}, proto, item->GetProperties()), MapLoaderException);
        CHECK(item->GetInnerItems().empty());
    }
}

TEST_CASE("MapperEditsItemsThatAMapFilePutsIntoAnOwner")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    string worn {MakeCritterBlock(20, CRITTER_A, 12, 12) + MakeItemBlock(21, SCENERY_A, 0, 0, "Ownership = CritterInventory\nCritterId = 20")};
    string contained {MakeItemBlock(22, SCENERY_A, 5, 5, "Static = False") + MakeItemBlock(23, SCENERY_A, 0, 0, "Ownership = ItemContainer\nContainerId = 22")};
    auto map {mapper->LoadMapFromText("HeldItems", "HeldItems.fomap", MakeMapText(worn + contained))};
    REQUIRE(map);
    mapper->ShowMap(map);

    REQUIRE(map->GetItems().size() == 1);

    for (ident_t id : {ident_t {21}, ident_t {23}}) {
        auto item {mapper->FindEntityById(map, id).dyn_cast<ItemView>()};
        REQUIRE(item);
        REQUIRE(mapper->ApplyEntityPropertyText(item, item->GetPropertyDir(), "90"));
        mapper->DeleteEntity(item);
        CHECK_FALSE(mapper->FindEntityById(map, id));
        REQUIRE(mapper->ExecuteUndo());

        auto restored {mapper->FindEntityById(map, id).dyn_cast<ItemView>()};
        REQUIRE(restored);
        CHECK(restored->GetDir() == mdir {90});
    }

    CHECK(map->GetItems().size() == 1);
}

TEST_CASE("MapperKeepsEditsWhoseDrawingFails")
{
    bool paste {GENERATE(false, true)};
    ident_t cr_id {20};
    ident_t worn_id {21};
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    // Only a critter that carries something cannot be drawn
    Entity::EventCallbackData draw {};
    draw.Callback = [](FuncCallData& call) {
        nptr<Entity> entity {*cast_from_void<Entity**>(call.ArgsData[0])};
        auto drawn_cr {entity.dyn_cast<CritterHexView>()};
        FO_VERIFY_AND_THROW(drawn_cr, "Drawn critter is missing");

        if (!drawn_cr->GetInvItems().empty()) {
            *cast_from_void<float32_t*>(call.ArgsData[8]) = 0.0f;
        }

        return Entity::EventResult::ContinueChain;
    };
    mapper->OnCritterAnimationPlaybackInit.Subscribe(std::move(draw));

    auto previous_exception_callback {exceptions::get_callback()};
    int32_t exception_reports {};
    exceptions::set_callback([&exception_reports](string_view, const stack_trace::catched_data&, bool) { exception_reports++; });
    auto restore_exception_callback {scope_exit([previous = std::move(previous_exception_callback)]() mutable noexcept { exceptions::set_callback(std::move(previous)); })};

    string held {"Ownership = CritterInventory\nCritterId = 20"};
    string body {MakeCritterBlock(20, CRITTER_A, 12, 12) + MakeItemBlock(21, SCENERY_A, 0, 0, held) + MakeItemBlock(22, SCENERY_A, 0, 0, held)};
    auto map {mapper->LoadMapFromText("FailedDraw", "FailedDraw.fomap", MakeMapText(body))};
    REQUIRE(map);
    CHECK(exception_reports == 1);
    CHECK(std::ranges::any_of(mapper->MessBox, [](const auto& message) { return message.Mess.find("Unable to draw critter") != string::npos; }));
    CHECK_FALSE(mapper->IsMapDirty(map));

    mapper->ShowMap(map);
    auto cr {map->GetCritter(cr_id)};
    REQUIRE(cr);
    REQUIRE(cr->GetInvItems().size() == 2);

    auto worn {cr->GetInvItem(worn_id)};
    REQUIRE(worn);
    mapper->DeleteEntity(worn);
    CHECK(exception_reports == 2);
    CHECK(cr->GetInvItems().size() == 1);
    CHECK(mapper->IsMapDirty(map));
    REQUIRE(mapper->ExecuteUndo());
    CHECK(exception_reports == 3);
    CHECK(cr->GetInvItem(worn_id));
    CHECK_FALSE(mapper->IsMapDirty(map));

    (void)mapper->CreateItem(mapper->Hashes.to_hashed_string(SCENERY_A), mpos {}, cr);
    CHECK(exception_reports == 4);
    CHECK(cr->GetInvItems().size() == 3);
    CHECK(mapper->IsMapDirty(map));
    REQUIRE(mapper->ExecuteUndo());
    CHECK(exception_reports == 5);
    CHECK(cr->GetInvItems().size() == 2);
    CHECK_FALSE(mapper->IsMapDirty(map));

    auto edited {cr->GetInvItem(worn_id)};
    REQUIRE(edited);
    auto mark {edited->GetProperties()->GetRegistrar()->FindProperty("AuthoringPublic")};
    REQUIRE(mark);
    mapper->ShowProps = {mark};
    mapper->InspectorSelectedLine = 3;
    mapper->InspectorSelectedLineInitialValue = "0";
    mapper->InspectorSelectedLineValue = "257";
    mapper->ApplyInspectorPropertyEdit(edited);
    CHECK(exception_reports == 6);
    CHECK(edited->GetProperties()->GetValueFast<int32_t>(mark) == 257);
    CHECK(mapper->IsMapDirty(map));
    REQUIRE(mapper->ExecuteUndo());
    CHECK(exception_reports == 7);
    CHECK(edited->GetProperties()->GetValueFast<int32_t>(mark) == 0);
    CHECK_FALSE(mapper->IsMapDirty(map));

    mapper->SelectClear();

    if (paste) {
        mapper->SelectAdd(cr);
        mapper->BufferCopy();
        mapper->BufferPaste();
    }
    else {
        REQUIRE(mapper->CloneEntity(cr));
    }

    CHECK(exception_reports == 8);
    REQUIRE(mapper->SelectedEntities.size() == 1);
    ident_t copy_id {mapper->SelectedEntities.front()->GetId()};
    REQUIRE(copy_id != cr_id);
    REQUIRE(mapper->ExecuteUndo());
    CHECK_FALSE(map->GetCritter(copy_id));
    REQUIRE(mapper->ExecuteRedo());
    CHECK(exception_reports == 9);
    CHECK(map->GetCritter(copy_id));

    // The undo of a resize loads the whole map again
    mapper->ResizeMap(map, 40, 40);
    int32_t reports_before_reload {exception_reports};
    REQUIRE(mapper->ExecuteUndo());
    CHECK(exception_reports == reports_before_reload + 2);
    REQUIRE(mapper->GetCurMap());
    CHECK(mapper->GetCurMap()->GetSize() == msize {32, 32});
    CHECK(mapper->GetCurMap()->GetCritters().size() == 2);
}

TEST_CASE("MapperDestroysAMapThatFailsWhileItIsLoaded")
{
    int32_t mesh_changes {};
    bool fail {true};
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    // Adjacent tiles are merged after the file has been read. The last step of the merge makes two more tiles alike,
    // so the merge is not over when it says so, and the load refuses the map
    auto registrar {mapper->GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME)};
    REQUIRE(registrar);
    auto mesh {registrar->FindProperty("MultihexMesh")};
    REQUIRE(mesh);
    mesh->AddPostSetter([&mesh_changes, &fail](nptr<Entity> entity, ptr<const Property>) {
        mesh_changes++;

        if (fail && mesh_changes == 2) {
            auto tile {entity.dyn_cast<ItemHexView>()};
            FO_VERIFY_AND_THROW(tile, "A mesh belongs to an item of a map");
            auto other_tile {tile->GetMap()->GetItem(ident_t {25})};
            FO_VERIFY_AND_THROW(other_tile, "The tile to change is not on the map");
            other_tile->SetLightDistance(7);
        }
    });

    auto previous_exception_callback {exceptions::get_callback()};
    int32_t exception_reports {};
    exceptions::set_callback([&exception_reports](string_view, const stack_trace::catched_data&, bool) { exception_reports++; });
    auto restore_exception_callback {scope_exit([previous = std::move(previous_exception_callback)]() mutable noexcept { exceptions::set_callback(std::move(previous)); })};

    // A map that is released without being destroyed reports every entity it still holds
    string worn {MakeCritterBlock(20, CRITTER_A, 12, 12) + MakeItemBlock(21, SCENERY_A, 0, 0, "Ownership = CritterInventory\nCritterId = 20")};
    string tiles {MakeItemBlock(22, TILE_A, 5, 5) + MakeItemBlock(23, TILE_A, 6, 5) + MakeItemBlock(24, TILE_A, 15, 15, "LightDistance = 7") + MakeItemBlock(25, TILE_A, 16, 15, "LightDistance = 9")};
    CHECK_THROWS_AS(mapper->LoadMapFromText("FailedLoad", "FailedLoad.fomap", MakeMapText(worn + tiles)), VerificationException);
    CHECK(mesh_changes >= 2);
    CHECK(exception_reports == 0);
    CHECK(mapper->LoadedMaps.empty());

    fail = false;
    CHECK(mapper->LoadMapFromText("FailedLoad", "FailedLoad.fomap", MakeMapText(worn + tiles)));
    CHECK(exception_reports == 0);
}

TEST_CASE("MapperDynamicItemsNeverCoalesceIntoMesh")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    for (auto proto : {TILE_A, TILE_U}) {
        string body {MakeItemBlock(10, proto, 8, 8, "Static = False") + MakeItemBlock(11, proto, 9, 8, "Static = False") + MakeItemBlock(12, proto, 10, 8)};
        auto map {mapper->LoadMapFromText("DynamicMerge", "DynamicMerge.fomap", MakeMapText(body))};
        REQUIRE(map);
        CHECK(map->GetItems().size() == 3);
        CHECK(mapper->MergeItemsToMultihexMeshes(map) == 0);

        for (const auto& item : map->GetItems()) {
            CHECK(item->GetMultihexMesh().empty());
        }

        CHECK_NOTHROW(map->SaveToText("DynamicMergeSaved"));
        mapper->UnloadMap(map);
    }
}

TEST_CASE("AnimationViewerListsAnimationsInTableOrderSortedAndSearched")
{
    // Labels are the lower-case "state / action" rows in the order the model description lists them
    vector<string> labels {"unarmed / walk", "knife / idle", "unarmed / idle", "unarmed / dance", "club / idle"};

    SECTION("TableOrderKeepsEveryRow")
    {
        CHECK(AnimationViewer::MakeAnimationListOrder(labels, false, "") == vector<int32_t> {0, 1, 2, 3, 4});
    }

    SECTION("SortingOrdersRowsByLabelAndKeepsTheirTableIndex")
    {
        CHECK(AnimationViewer::MakeAnimationListOrder(labels, true, "") == vector<int32_t> {4, 1, 3, 2, 0});
    }

    SECTION("SearchIsCaseInsensitiveAndNarrowsRowsInTheCurrentOrder")
    {
        CHECK(AnimationViewer::MakeAnimationListOrder(labels, false, "  IDLE ") == vector<int32_t> {1, 2, 4});
        CHECK(AnimationViewer::MakeAnimationListOrder(labels, true, "idle") == vector<int32_t> {4, 1, 2});
    }

    SECTION("SearchMatchesTheStatePartOfTheLabelToo")
    {
        CHECK(AnimationViewer::MakeAnimationListOrder(labels, true, "unarmed") == vector<int32_t> {3, 2, 0});
    }

    SECTION("NoMatchAndNoLabelsGiveNoRows")
    {
        CHECK(AnimationViewer::MakeAnimationListOrder(labels, true, "zzz").empty());
        CHECK(AnimationViewer::MakeAnimationListOrder({}, true, "").empty());
    }

    SECTION("EqualLabelsKeepTheirTableOrder")
    {
        vector<string> equal_labels {"unarmed / idle", "unarmed / idle", "unarmed / idle"};
        CHECK(AnimationViewer::MakeAnimationListOrder(equal_labels, true, "") == vector<int32_t> {0, 1, 2});
    }
}

TEST_CASE("AnimationViewerRestsACritterOfFramesInTheEmptyPair")
{
    auto settings {MakeMapperTestSettings()};
    auto resources {MakeMapperTestResources("Policy.fofrm")};
    auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("PreviewPolicyResources")};
    source->AddFile("Policy.fofrm", BakerTests::MakeMultiFrameBakedSprite(5, 2, 2, 100));
    resources.AddCustomSource(std::move(source));

    // The mapper opens a viewer of its own, and a critter that an interrupted run left in the store
    // would have every pair resolved and cached there before this test subscribes
    SettingsStorage viewer_settings {"AnimationViewer"};
    viewer_settings.Remove("SelectedProto");
    auto clear_settings {scope_exit([&]() noexcept { safe_call([&] { viewer_settings.Remove("SelectedProto"); }); })};

    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, std::move(resources), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};
    mapper->InitIface();
    auto sprite {mapper->ResMngr.LoadSprite("Policy.fofrm", AtlasType::MapSprites).dyn_cast<SpriteSheet>()};
    REQUIRE(sprite);
    uint32_t sprite_id {mapper->AnimAdd(sprite)};
    bool requested_rest {false};
    Entity::EventCallbackData resolution {};
    resolution.Callback = [&](FuncCallData& call) {
        auto state {*cast_from_void<CritterStateAnim*>(call.ArgsData[1])};
        auto action {*cast_from_void<CritterActionAnim*>(call.ArgsData[2])};

        // The animation list probes only pairs of real identifiers, so the empty one belongs to the resting pose
        if (state == CritterStateAnim::None && action == CritterActionAnim::None) {
            requested_rest = true;
            *cast_from_void<uint32_t*>(call.ArgsData[3]) = sprite_id;
        }

        return Entity::EventResult::ContinueChain;
    };

    mapper->OnCritterAnimationSprite.Subscribe(std::move(resolution));

    viewer_settings.SetString("SelectedProto", CRITTER_A);
    REQUIRE(ImGui::GetCurrentContext() == nullptr);
    ImGuiExt::Init();
    auto destroy_context {scope_exit([]() noexcept { ImGui::DestroyContext(); })};
    auto& io {ImGui::GetIO()};
    io.DisplaySize = ImVec2 {1280.0f, 720.0f};
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    AnimationViewer viewer {mapper.as_ptr(), &mapper->SprMngr, &mapper->ResMngr, &mapper->CritterFrames, &mapper->GameTime};
    viewer.SetVisible(true);
    viewer.SetFillViewport(true);

    for (int32_t frame {0}; frame < 3; frame++) {
        ImGui::NewFrame();
        REQUIRE_NOTHROW(viewer.Draw());
        ImGui::Render();
    }

    CHECK(requested_rest);
    CHECK(io.MetricsRenderVertices > 0);
}

TEST_CASE("CritterAnimationPreservesProjectSelectionWhileMoving")
{
    auto settings {MakeMapperTestSettings()};
    auto resources {MakeMapperTestResources()};
    auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("AnimationPolicyResources")};
    source->AddFile("Policy.fofrm", BakerTests::MakeMultiFrameBakedSprite(5, 2, 2, 100, ipos16 {2, 0}));
    vector<uint8_t> phase_data {BakerTests::MakeMultiFrameBakedSprite(16, 2, 2, 1600, ipos16 {2, 0})};
    source->AddFile("PhasePolicy.fofrm", phase_data);
    resources.AddCustomSource(std::move(source));
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, std::move(resources), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};
    mapper->InitIface();
    auto map {mapper->LoadMapFromText("AnimationPolicyMap", "AnimationPolicyMap.fomap", MakeMapText(MakeCritterBlock(20, CRITTER_A, 6, 6)))};
    REQUIRE(map);
    mapper->ShowMap(map);
    auto critter {map->GetCritters().front()};
    CritterActionAnim observed {};
    auto selected_action {static_cast<CritterActionAnim>(509)};
    auto sprite {mapper->ResMngr.LoadSprite("Policy.fofrm", AtlasType::MapSprites).dyn_cast<SpriteSheet>()};
    REQUIRE(sprite);

    for (int32_t index {0}; index < sprite->GetFramesCount(); index++) {
        sprite->SetFrame(index, sprite->GetSprite(index)->MakeCopy(), ipos32 {40 + index, -17}, sprite->GetSpriteMotion()[numeric_cast<size_t>(index)]);
    }

    uint32_t spr_id {mapper->AnimAdd(sprite)};
    auto flags {CritterAnimationFlags::None};
    float32_t normalized_position {0.0f};
    Entity::EventCallbackData selection {};
    selection.Callback = [&flags, &normalized_position, &selected_action](FuncCallData& call) {
        *cast_from_void<CritterStateAnim*>(call.ArgsData[1]) = static_cast<CritterStateAnim>(401);
        *cast_from_void<CritterActionAnim*>(call.ArgsData[2]) = selected_action;
        *cast_from_void<CritterAnimationFlags*>(call.ArgsData[6]) = flags;
        *cast_from_void<float32_t*>(call.ArgsData[7]) = normalized_position;
        return Entity::EventResult::ContinueChain;
    };
    mapper->OnCritterAnimationPlaybackInit.Subscribe(std::move(selection));
    Entity::EventCallbackData resolution {};
    resolution.Callback = [&observed, &spr_id](FuncCallData& call) {
        observed = *cast_from_void<CritterActionAnim*>(call.ArgsData[2]);
        *cast_from_void<uint32_t*>(call.ArgsData[3]) = spr_id;
        return Entity::EventResult::ContinueChain;
    };

    mapper->OnCritterAnimationSprite.Subscribe(std::move(resolution));
    critter->SetMoving(safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {60}, vector<mdir> {mdir {0}}, vector<uint16_t> {1}, mapper->GameTime.GetFrameTime(), timespan {}, critter->GetHex(), ipos16 {}, ipos16 {}));
    critter->RefreshView();
    CHECK(observed == static_cast<CritterActionAnim>(509));

    SECTION("PlaybackPositionUsesTheSelectedDrivingMode")
    {
        CAPTURE(phase_data.size(), phase_data.capacity());
        REQUIRE(phase_data.size() == 620);
        REQUIRE(phase_data.capacity() >= phase_data.size());
        SpriteResourceData decoded {ReadSpriteResource(phase_data)};
        REQUIRE(decoded.Directions.size() == 1);
        REQUIRE(decoded.Directions.front().Frames.size() == 16);

        for (const SpriteResourceFrameData& frame : decoded.Directions.front().Frames) {
            CAPTURE(frame.Size.width, frame.Size.height, frame.Pixels.size(), frame.Pixels.capacity());
            CHECK(frame.Size == isize32 {2, 2});
            CHECK(frame.Duration == timespan {std::chrono::milliseconds {100}});
            CHECK_FALSE(frame.SharedFrameIndex.has_value());
            REQUIRE(frame.Pixels.size() == 4);
            CHECK(make_const_span(frame.Pixels).size() == 16);
            CHECK(frame.Pixels.capacity() >= frame.Pixels.size());
            CHECK(std::ranges::all_of(frame.Pixels, [](ucolor pixel) { return pixel == ucolor {255, 255, 255, 255}; }));
        }

        auto phase_sprite {mapper->ResMngr.LoadSprite("PhasePolicy.fofrm", AtlasType::MapSprites).dyn_cast<SpriteSheet>()};
        REQUIRE(phase_sprite);
        REQUIRE(phase_sprite->GetFramesCount() == 16);
        REQUIRE(phase_sprite->GetDuration() == timespan {std::chrono::milliseconds {1600}});

        for (int32_t index = 0; index < phase_sprite->GetFramesCount(); index++) {
            phase_sprite->SetFrame(index, phase_sprite->GetSprite(index)->MakeCopy(), ipos32 {40 + index, -17}, ipos32 {2, 0});
        }

        spr_id = mapper->AnimAdd(phase_sprite);
        selected_action = static_cast<CritterActionAnim>(600);
        auto frames {mapper->CritterFrames.GetCritterAnimFrames(critter->GetModelName(), static_cast<CritterStateAnim>(401), selected_action, critter->GetDir())};
        REQUIRE(frames);
        REQUIRE(frames->GetFramesCount() == 16);

        for (int32_t index = 1; index < frames->GetFramesCount(); index++) {
            REQUIRE(frames->GetSprite(index) != frames->GetSprite(index - 1));
        }

        REQUIRE(frames->GetSprite(0) != frames->GetSprite(2));

        normalized_position = 0.1f;
        nanotime frame_time {mapper->GameTime.GetFrameTime()};

        SECTION("FreezeKeepsRoundedPositionBeforeAndAfterProcessing")
        {
            critter->StopMoving();
            flags = CritterAnimationFlags::Freeze;
            critter->RefreshView();
            CHECK(critter->GetMapSprite()->GetSprite() == frames->GetSprite(2));
            critter->Process();
            CHECK(critter->GetMapSprite()->GetSprite() == frames->GetSprite(2));
        }

        SECTION("AdvancingIdleAndQueuedInitUseTheDurationWeightedPosition")
        {
            critter->StopMoving();
            flags = CritterAnimationFlags::None;
            critter->RefreshView();
            CHECK(critter->GetMapSprite()->GetSprite() == frames->GetSprite(1));
            critter->Process();
            CHECK(critter->GetMapSprite()->GetSprite() == frames->GetSprite(1));
            critter->AppendAnim(static_cast<CritterStateAnim>(401), selected_action);
            REQUIRE(critter->IsAnimPlaying());
            CHECK(critter->GetMapSprite()->GetSprite() == frames->GetSprite(1));
            critter->Process();
            CHECK(critter->IsAnimPlaying());
            CHECK(critter->GetMapSprite()->GetSprite() == frames->GetSprite(1));
            critter->StopAnim();

            normalized_position = 0.125f;
            critter->RefreshView();
            CHECK(critter->GetMapSprite()->GetSprite() == frames->GetSprite(2));
            critter->Process();
            CHECK(critter->GetMapSprite()->GetSprite() == frames->GetSprite(2));

            flags = CritterAnimationFlags::Movement;
            normalized_position = 0.1f;
            critter->RefreshView();
            CHECK(critter->GetMapSprite()->GetSprite() == frames->GetSprite(1));
            critter->Process();
            CHECK(critter->GetMapSprite()->GetSprite() == frames->GetSprite(1));
        }

        SECTION("FailedMotionUpdateDoesNotLoseFrameChange")
        {
            auto timed {safe_alloc::make_shared<SpriteSheet>(&mapper->SprMngr, vector<vector<timespan>> {{timespan {std::chrono::milliseconds {100}}, timespan {std::chrono::hours {1}}}})};
            auto first_frame {phase_sprite->GetSprite(0)->MakeCopy()};
            auto second_frame {phase_sprite->GetSprite(1)->MakeCopy()};
            auto direction {timed->GetDirection(critter->GetDir())};
            REQUIRE(direction);
            direction->SetFrame(0, first_frame, ipos32 {}, ipos32 {std::numeric_limits<int32_t>::max() - 1, 0});
            direction->SetFrame(1, second_frame, ipos32 {}, ipos32 {2, 0});

            spr_id = mapper->AnimAdd(timed);
            selected_action = static_cast<CritterActionAnim>(603);
            critter->StopMoving();
            flags = CritterAnimationFlags::None;
            normalized_position = 0.0f;
            critter->RefreshView();
            auto faulty_frames {mapper->CritterFrames.GetCritterAnimFrames(critter->GetModelName(), static_cast<CritterStateAnim>(401), selected_action, critter->GetDir())};
            REQUIRE(faulty_frames);
            REQUIRE(critter->GetSprite() == faulty_frames->GetSprite(0));

            coarse_sleep(std::chrono::milliseconds {150});
            mapper->GameTime.FrameAdvance(false);
            frame_time = mapper->GameTime.GetFrameTime();

            CHECK_THROWS(critter->Process());
            CHECK(critter->GetSprite() == faulty_frames->GetSprite(0));

            // Repair the cached motion without replacing the currently displayed sprite
            const_cast<ipos32&>(faulty_frames->GetSpriteMotion()[0]) = {};
            const_cast<ipos32&>(faulty_frames->GetSpriteMotion()[1]) = {};
            REQUIRE_NOTHROW(critter->Process());
            CHECK(critter->GetSprite() == faulty_frames->GetSprite(1));
        }

        SECTION("UnequalDurationsSeparateAdvancingPhaseFromFrozenPosition")
        {
            auto unequal {safe_alloc::make_shared<SpriteSheet>(&mapper->SprMngr, vector<vector<timespan>> {{timespan {std::chrono::milliseconds {900}}, timespan {std::chrono::milliseconds {100}}}})};

            for (int32_t index = 0; index < unequal->GetFramesCount(); index++) {
                unequal->SetFrame(index, phase_sprite->GetSprite(index)->MakeCopy(), ipos32 {}, ipos32 {});
            }

            REQUIRE(unequal->GetDuration() == timespan {std::chrono::milliseconds {1000}});
            spr_id = mapper->AnimAdd(unequal);
            selected_action = static_cast<CritterActionAnim>(601);
            auto unequal_frames {mapper->CritterFrames.GetCritterAnimFrames(critter->GetModelName(), static_cast<CritterStateAnim>(401), selected_action, critter->GetDir())};
            REQUIRE(unequal_frames);
            REQUIRE(unequal_frames->GetFramesCount() == 2);
            REQUIRE(unequal_frames->GetSprite(0) != unequal_frames->GetSprite(1));
            critter->StopMoving();
            flags = CritterAnimationFlags::None;
            normalized_position = 0.75f;
            critter->RefreshView();
            CHECK(critter->GetMapSprite()->GetSprite() == unequal_frames->GetSprite(0));
            critter->Process();
            CHECK(critter->GetMapSprite()->GetSprite() == unequal_frames->GetSprite(0));
            flags = CritterAnimationFlags::Freeze;
            critter->RefreshView();
            CHECK(critter->GetMapSprite()->GetSprite() == unequal_frames->GetSprite(1));
            critter->Process();
            CHECK(critter->GetMapSprite()->GetSprite() == unequal_frames->GetSprite(1));
        }

        SECTION("UntimedManualPositionHoldsAndOnlyUnfrozenQueueCompletes")
        {
            auto untimed {safe_alloc::make_shared<SpriteSheet>(&mapper->SprMngr, vector<vector<timespan>> {vector<timespan>(16, timespan::zero)})};

            for (int32_t index = 0; index < untimed->GetFramesCount(); index++) {
                untimed->SetFrame(index, phase_sprite->GetSprite(index)->MakeCopy(), ipos32 {}, ipos32 {});
            }

            REQUIRE(untimed->GetDuration() == timespan::zero);
            spr_id = mapper->AnimAdd(untimed);
            selected_action = static_cast<CritterActionAnim>(602);
            auto untimed_frames {mapper->CritterFrames.GetCritterAnimFrames(critter->GetModelName(), static_cast<CritterStateAnim>(401), selected_action, critter->GetDir())};
            REQUIRE(untimed_frames);
            REQUIRE(untimed_frames->GetFramesCount() == 16);
            REQUIRE(untimed_frames->GetDuration() == timespan::zero);
            REQUIRE(untimed_frames->GetSprite(1) != untimed_frames->GetSprite(2));
            critter->StopMoving();
            flags = CritterAnimationFlags::None;
            critter->RefreshView();
            CHECK(critter->GetMapSprite()->GetSprite() == untimed_frames->GetSprite(2));
            critter->Process();
            CHECK(critter->GetMapSprite()->GetSprite() == untimed_frames->GetSprite(2));
            flags = CritterAnimationFlags::Freeze;
            critter->RefreshView();
            critter->Process();
            CHECK(critter->GetMapSprite()->GetSprite() == untimed_frames->GetSprite(2));
            flags = CritterAnimationFlags::None;
            critter->AppendAnim(static_cast<CritterStateAnim>(401), selected_action);
            REQUIRE(critter->IsAnimPlaying());
            CHECK(critter->GetMapSprite()->GetSprite() == untimed_frames->GetSprite(2));
            critter->Process();
            CHECK_FALSE(critter->IsAnimPlaying());
            CHECK(critter->GetMapSprite()->GetSprite() == untimed_frames->GetSprite(2));
            flags = CritterAnimationFlags::Freeze;
            critter->AppendAnim(static_cast<CritterStateAnim>(401), selected_action);
            critter->Process();
            CHECK(critter->IsAnimPlaying());
            CHECK(critter->GetMapSprite()->GetSprite() == untimed_frames->GetSprite(2));
        }

        SECTION("MovementSelectsThePoseUntilFreezeTakesPrecedence")
        {
            REQUIRE(critter->IsMoving());
            REQUIRE(critter->GetHexOffset() == ipos16 {});
            flags = CritterAnimationFlags::Movement;
            critter->RefreshView();
            CHECK(critter->GetMapSprite()->GetSprite() == frames->GetSprite(0));
            CHECK(*critter->GetMapSprite()->GetPSprOffset() == ipos32 {2, 0});
            critter->Process();
            CHECK(critter->GetMapSprite()->GetSprite() == frames->GetSprite(0));
            CHECK(*critter->GetMapSprite()->GetPSprOffset() == ipos32 {2, 0});
            flags = combine_enum(CritterAnimationFlags::Freeze, CritterAnimationFlags::Movement);
            critter->RefreshView();
            CHECK(critter->GetMapSprite()->GetSprite() == frames->GetSprite(2));
            CHECK(*critter->GetMapSprite()->GetPSprOffset() == ipos32 {6, 0});
            critter->Process();
            CHECK(critter->GetMapSprite()->GetSprite() == frames->GetSprite(2));
            CHECK(*critter->GetMapSprite()->GetPSprOffset() == ipos32 {6, 0});
        }

        CHECK(mapper->GameTime.GetFrameTime() == frame_time);
    }

    SECTION("FreezeSurvivesProcessingAndDirectionChangesUntilCleared")
    {
        critter->StopMoving();
        flags = CritterAnimationFlags::Freeze;
        normalized_position = 0.5f;
        critter->RefreshView();
        auto frames {mapper->CritterFrames.GetCritterAnimFrames(critter->GetModelName(), static_cast<CritterStateAnim>(401), static_cast<CritterActionAnim>(509), critter->GetDir())};
        REQUIRE(frames);
        CHECK(critter->GetMapSprite()->GetSprite() == frames->GetSprite(2));
        critter->Process();
        CHECK(critter->GetMapSprite()->GetSprite() == frames->GetSprite(2));
        normalized_position = 0.75f;
        critter->ChangeLookDir(mdir {1});
        critter->Process();
        CHECK(critter->GetMapSprite()->GetSprite() == frames->GetSprite(3));
        flags = CritterAnimationFlags::None;
        normalized_position = 0.0f;
        critter->RefreshView();
        CHECK(critter->GetMapSprite()->GetSprite() == frames->GetSprite(0));
    }

    SECTION("DrawOffsetAnchorsSpriteRootWithoutTouchingCumulativeMotion")
    {
        critter->StopMoving();
        flags = CritterAnimationFlags::Freeze;
        normalized_position = 0.5f;
        critter->RefreshView();
        auto frames {mapper->CritterFrames.GetCritterAnimFrames(critter->GetModelName(), static_cast<CritterStateAnim>(401), static_cast<CritterActionAnim>(509), critter->GetDir())};
        REQUIRE(frames);
        CHECK(critter->GetMapSprite()->GetSprite() == frames->GetSprite(2));
        CHECK(critter->GetMapSprite()->GetSpriteRootOffset() == ipos32 {-41, 19});
        CHECK(*critter->GetMapSprite()->GetPSprOffset() == ipos32 {6, 0});
    }

    SECTION("FrameOffsetsAnchorBeforeTheFirstProcessAtCurrentDisplacement")
    {
        critter->SetHexOffset(ipos16 {5, 0});
        flags = CritterAnimationFlags::Movement;
        critter->RefreshView();
        CHECK(*critter->GetMapSprite()->GetPSprOffset() == ipos32 {7, 0});
        CHECK(critter->GetHexOffset() == ipos16 {5, 0});
        CHECK(critter->GetMapSprite()->GetSpriteRootOffset() == ipos32 {-39, 19});
    }

    SECTION("AnimationOffsetCompensatesInterpolationWithoutChangingTheSelectedFrame")
    {
        flags = CritterAnimationFlags::Movement;
        critter->RefreshView();
        auto frame {critter->GetMapSprite()->GetSprite()};
        CHECK(*critter->GetMapSprite()->GetPSprOffset() == ipos32 {2, 0});
        critter->SetHexOffset(ipos16 {1, 0});
        critter->RefreshView();
        CHECK(critter->GetMapSprite()->GetSprite() == frame);
        CHECK(*critter->GetMapSprite()->GetPSprOffset() == ipos32 {2, 0});
        CHECK(critter->GetHexOffset() == ipos16 {1, 0});
        critter->AddExtraOffs({3, -4});
        CHECK(*critter->GetMapSprite()->GetPSprOffset() == ipos32 {5, -4});
    }

    SECTION("VisualOffsetShiftsTheSpriteWithoutTouchingTheLogicalOffset")
    {
        critter->StopMoving();
        flags = CritterAnimationFlags::Freeze;
        normalized_position = 0.5f;
        critter->RefreshView();
        ipos32 baseline {*critter->GetMapSprite()->GetPSprOffset()};
        // The client engine refreshes the offsets from the property's post-setter; the mapper engine has none
        critter->SetVisualOffset(ipos32 {7, -5});
        critter->RefreshOffs();
        CHECK(*critter->GetMapSprite()->GetPSprOffset() == ipos32 {baseline.x + 7, baseline.y - 5});
        CHECK(critter->GetHexOffset() == ipos16 {});
        critter->AddExtraOffs({3, -4});
        CHECK(*critter->GetMapSprite()->GetPSprOffset() == ipos32 {baseline.x + 10, baseline.y - 9});
        critter->SetVisualOffset(ipos32 {});
        critter->RefreshOffs();
        CHECK(*critter->GetMapSprite()->GetPSprOffset() == ipos32 {baseline.x + 3, baseline.y - 4});
    }

    SECTION("FrameAlignmentProjectsBothAxesAndFloorsNegativeCycles")
    {
        auto aligned {sprite->MakeCopy().dyn_cast<SpriteSheet>()};
        REQUIRE(aligned);
        const ipos32 deltas[] {{2, 1}, {2, 1}, {4, 2}, {}, {}};

        for (int32_t index {0}; index < aligned->GetFramesCount(); index++) {
            aligned->SetFrame(index, aligned->GetSprite(index)->MakeCopy(), aligned->GetSpriteOffset(index), deltas[index]);
        }

        spr_id = mapper->AnimAdd(aligned);
        selected_action = static_cast<CritterActionAnim>(512);
        flags = CritterAnimationFlags::Movement;
        critter->RefreshView();
        auto frames {mapper->CritterFrames.GetCritterAnimFrames(critter->GetModelName(), static_cast<CritterStateAnim>(401), selected_action, critter->GetDir())};
        REQUIRE(frames);

        // T=(8,4), cumulative projections 20,40,80; expected positions include complete cycles
        const tuple<ipos16, int32_t, ipos32> cases[] {
            {{3, 1}, 0, {2, 1}},
            {{3, 2}, 1, {4, 2}},
            {{4, 2}, 1, {4, 2}},
            {{7, 4}, 2, {8, 4}},
            {{11, 5}, 0, {10, 5}},
            {{-1, 0}, 2, {0, 0}},
            {{-1, 2}, 0, {2, 1}},
            {{-8, -4}, 0, {-6, -3}},
            {{-9, -4}, 2, {-8, -4}},
        };

        for (const auto& [position, frame, offset] : cases) {
            critter->SetHexOffset(position);
            critter->RefreshView();
            CHECK(critter->GetMapSprite()->GetSprite() == frames->GetSprite(frame));
            CHECK(*critter->GetMapSprite()->GetPSprOffset() == offset);
            CHECK(critter->GetHexOffset() == position);
        }
    }

    SECTION("FrameAlignmentKeepsTheFirstEquidistantPose")
    {
        flags = CritterAnimationFlags::Movement;
        critter->RefreshView();
        critter->SetHexOffset(ipos16 {3, 0});
        critter->RefreshView();
        // Positions 2 and 4 are equally close; retain the first pose, not the later one
        CHECK(*critter->GetMapSprite()->GetPSprOffset() == ipos32 {2, 0});
        CHECK(critter->GetMapSprite()->GetSpriteRootOffset() == ipos32 {-39, 19});
    }

    SECTION("SheetReplacementRoundsSignedHalfPhaseAwayFromZero")
    {
        flags = CritterAnimationFlags::Movement;
        critter->RefreshView();
        critter->SetHexOffset(ipos16 {5, 0});
        critter->RefreshView();
        auto turned {sprite->MakeCopy().dyn_cast<SpriteSheet>()};
        REQUIRE(turned);

        for (int32_t index {0}; index < turned->GetFramesCount(); index++) {
            turned->SetFrame(index, turned->GetSprite(index)->MakeCopy(), turned->GetSpriteOffset(index), index == 0 ? ipos32 {-5, 7} : ipos32 {});
        }

        spr_id = mapper->AnimAdd(turned);
        selected_action = static_cast<CritterActionAnim>(513);
        critter->RefreshView();
        // Half of (-5,7) rounds to (-3,4): anchor=(8,-4), first cumulative=(-5,7).
        CHECK(*critter->GetMapSprite()->GetPSprOffset() == ipos32 {3, 3});
        CHECK(critter->GetHexOffset() == ipos16 {5, 0});
    }

    SECTION("SheetReplacementPreservesNegativeAndFractionalPhase")
    {
        const auto [position, expected] {GENERATE((tuple<ipos16, ipos32> {ipos16 {4, 2}, ipos32 {2, 5}}), (tuple<ipos16, ipos32> {ipos16 {-4, -2}, ipos32 {-6, 1}}), (tuple<ipos16, ipos32> {ipos16 {2, 1}, ipos32 {-2, 6}}))};
        auto source_frames {sprite->MakeCopy().dyn_cast<SpriteSheet>()};
        REQUIRE(source_frames);
        const ipos32 deltas[] {{2, 1}, {2, 1}, {4, 2}, {}, {}};

        for (int32_t index {0}; index < source_frames->GetFramesCount(); index++) {
            source_frames->SetFrame(index, source_frames->GetSprite(index)->MakeCopy(), source_frames->GetSpriteOffset(index), deltas[index]);
        }

        spr_id = mapper->AnimAdd(source_frames);
        selected_action = static_cast<CritterActionAnim>(516);
        flags = CritterAnimationFlags::Movement;
        critter->RefreshView();
        critter->SetHexOffset(position);
        critter->RefreshView();
        auto target_frames {sprite->MakeCopy().dyn_cast<SpriteSheet>()};
        REQUIRE(target_frames);

        for (int32_t index {0}; index < target_frames->GetFramesCount(); index++) {
            target_frames->SetFrame(index, target_frames->GetSprite(index)->MakeCopy(), target_frames->GetSpriteOffset(index), index == 0 ? ipos32 {-5, 7} : ipos32 {});
        }

        spr_id = mapper->AnimAdd(target_frames);
        selected_action = static_cast<CritterActionAnim>(517);
        critter->RefreshView();
        // T=(8,4): positive/negative halves map to(-3,4), one quarter maps to(-1,2).
        CHECK(*critter->GetMapSprite()->GetPSprOffset() == expected);
        CHECK(critter->GetHexOffset() == position);
    }

    SECTION("SheetReplacementScalesPhaseWithoutOverflowingTheNumerator")
    {
        auto long_cycle {sprite->MakeCopy().dyn_cast<SpriteSheet>()};
        REQUIRE(long_cycle);

        for (int32_t index {0}; index < long_cycle->GetFramesCount(); index++) {
            long_cycle->SetFrame(index, long_cycle->GetSprite(index)->MakeCopy(), long_cycle->GetSpriteOffset(index), index == 0 ? ipos32 {1000000000, 0} : ipos32 {});
        }

        spr_id = mapper->AnimAdd(long_cycle);
        selected_action = static_cast<CritterActionAnim>(514);
        flags = CritterAnimationFlags::Movement;
        critter->RefreshView();
        critter->SetHexOffset(ipos16 {32767, 0});
        critter->RefreshView();
        auto turned {sprite->MakeCopy().dyn_cast<SpriteSheet>()};
        REQUIRE(turned);

        for (int32_t index {0}; index < turned->GetFramesCount(); index++) {
            turned->SetFrame(index, turned->GetSprite(index)->MakeCopy(), turned->GetSpriteOffset(index), index == 0 ? ipos32 {-2000000001, 2000000001} : ipos32 {});
        }

        spr_id = mapper->AnimAdd(turned);
        selected_action = static_cast<CritterActionAnim>(515);
        critter->RefreshView();
        // 32767/1e9 of the new cycle rounds to (-65534,65534); the naive numerator exceeds int64_t
        CHECK(*critter->GetMapSprite()->GetPSprOffset() == ipos32 {-1999901700, 1999934467});
        CHECK(critter->GetHexOffset() == ipos16 {32767, 0});
    }

    SECTION("MotionReplacementTransfersPhaseBeforeTheNextProcess")
    {
        flags = CritterAnimationFlags::Movement;
        critter->RefreshView();
        critter->SetHexOffset(ipos16 {5, 0});
        critter->RefreshView();
        auto turned {sprite->MakeCopy().dyn_cast<SpriteSheet>()};
        REQUIRE(turned);

        for (int32_t index {0}; index < turned->GetFramesCount(); index++) {
            turned->SetFrame(index, turned->GetSprite(index)->MakeCopy(), turned->GetSpriteOffset(index), ipos32 {0, 4});
        }

        spr_id = mapper->AnimAdd(turned);
        selected_action = static_cast<CritterActionAnim>(510);
        critter->ChangeLookDir(mdir {1});
        // Half of (10,0) becomes half of (0,20): anchor=(5,-10), closest cumulative=(0,8).
        CHECK(*critter->GetMapSprite()->GetPSprOffset() == ipos32 {5, -2});
        CHECK(critter->GetHexOffset() == ipos16 {5, 0});
        CHECK(critter->GetMapSprite()->GetSpriteRootOffset() == ipos32 {-40, 19});
    }

    SECTION("ZeroTotalMotionAndFrozenPoseUseSeparateOffsetPolicies")
    {
        auto zero {sprite->MakeCopy().dyn_cast<SpriteSheet>()};
        REQUIRE(zero);

        for (int32_t index {0}; index < zero->GetFramesCount(); index++) {
            ipos32 motion {index == 0 ? ipos32 {4, -2} : index == 1 ? ipos32 {-4, 2} : ipos32 {}};
            zero->SetFrame(index, zero->GetSprite(index)->MakeCopy(), zero->GetSpriteOffset(index), motion);
        }

        spr_id = mapper->AnimAdd(zero);
        selected_action = static_cast<CritterActionAnim>(511);
        critter->SetHexOffset(ipos16 {5, 3});
        flags = CritterAnimationFlags::Movement;
        critter->RefreshView();
        CHECK(*critter->GetMapSprite()->GetPSprOffset() == ipos32 {5, 3});
        flags = CritterAnimationFlags::Freeze;
        critter->RefreshView();
        CHECK(*critter->GetMapSprite()->GetPSprOffset() == ipos32 {9, 1});
    }

    SECTION("FrozenMotionTakesPrecedenceOverMovementAlignment")
    {
        flags = combine_enum(CritterAnimationFlags::Movement, CritterAnimationFlags::Freeze);
        normalized_position = 0.5f;
        critter->SetHexOffset(ipos16 {5, 0});
        critter->RefreshView();
        CHECK(*critter->GetMapSprite()->GetPSprOffset() == ipos32 {11, 0});
        CHECK(critter->GetMapSprite()->GetSpriteRootOffset() == ipos32 {-41, 19});
    }

    SECTION("StoppedMovementFlagDoesNotApplyThePreviousMotionCorrection")
    {
        flags = CritterAnimationFlags::Movement;
        critter->RefreshView();
        CHECK(*critter->GetMapSprite()->GetPSprOffset() == ipos32 {2, 0});
        critter->StopMoving();
        critter->RefreshView();
        CHECK(*critter->GetMapSprite()->GetPSprOffset() == ipos32(critter->GetHexOffset()));
    }

#if FO_ENABLE_3D
    SECTION("ModelRefreshClearsMotionBeforeAReplacementFrame")
    {
        critter->StopMoving();
        flags = CritterAnimationFlags::Freeze;
        normalized_position = 0.5f;
        critter->RefreshView();
        critter->AddExtraOffs({3, -4});
        auto mspr {critter->GetMapSprite()};
        CHECK(*mspr->GetPSprOffset() == ipos32 {9, -4});
        critter->RefreshModel();
        CHECK(*mspr->GetPSprOffset() == ipos32 {3, -4});
    }
#endif

    SECTION("MovementFlagAlignsFramesWithPathForAnArbitraryAction")
    {
        flags = CritterAnimationFlags::Movement;
        critter->RefreshView();
        critter->SetHexOffset(ipos16 {5, 0});
        critter->RefreshView();
        auto driven_offset {*critter->GetMapSprite()->GetPSprOffset()};
        flags = CritterAnimationFlags::None;
        critter->RefreshView();
        auto timed_offset {*critter->GetMapSprite()->GetPSprOffset()};
        CHECK(driven_offset == ipos32 {4, 0});
        CHECK(timed_offset == ipos32 {7, 0});
    }

    SECTION("QueuedActionKeepsSelectedFrameUntilStopped")
    {
        critter->StopMoving();
        flags = CritterAnimationFlags::Freeze;
        normalized_position = 0.5f;
        critter->AppendAnim(static_cast<CritterStateAnim>(401), static_cast<CritterActionAnim>(509));
        critter->Process();
        CHECK(critter->IsAnimPlaying());
        flags = CritterAnimationFlags::None;
        normalized_position = 0.0f;
        critter->StopAnim();
        CHECK_FALSE(critter->IsAnimPlaying());
        auto frames {mapper->CritterFrames.GetCritterAnimFrames(critter->GetModelName(), static_cast<CritterStateAnim>(401), static_cast<CritterActionAnim>(509), critter->GetDir())};
        REQUIRE(frames);
        CHECK(critter->GetMapSprite()->GetSprite() == frames->GetSprite(0));
    }

    SECTION("InvalidSelectionDoesNotLeaveAnUninitializedQueuedAnimation")
    {
        normalized_position = 2.0f;
        CHECK_THROWS(critter->AppendAnim(static_cast<CritterStateAnim>(401), static_cast<CritterActionAnim>(509)));
        REQUIRE_FALSE(critter->IsAnimPlaying());
        normalized_position = 0.0f;
        CHECK_NOTHROW(critter->Process());
    }

    SECTION("MapperAppliesDrawFlattenWithoutExplicitReapply")
    {
        critter->SetDrawFlatten(true);
        CHECK(critter->GetMapSprite()->GetDrawOrder() == DrawOrderType::GroundCritter);
        critter->SetDrawFlatten(false);
        CHECK(critter->GetMapSprite()->GetDrawOrder() == DrawOrderType::Critter);
    }

    SECTION("MapperPropertyTextEditInvokesPostSetterWithCommittedValue")
    {
        int32_t observed_scale {};
        critter->GetPropertyScaleFactor()->AddPostSetter([&](nptr<Entity>, ptr<const Property>) { observed_scale = critter->GetScaleFactor(); });
        CHECK(mapper->ApplyEntityPropertyText(critter, critter->GetPropertyScaleFactor(), "7"));
        CHECK(observed_scale == 7);
    }
}

TEST_CASE("MapperPropertyTextEditHandlesReentrantPostSetters")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};
    auto body {MakeItemBlock(20, TILE_A, 12, 12, "LightDistance = 7") + MakeItemBlock(21, TILE_A, 13, 12, "LightDistance = 9") + MakeCritterBlock(30, CRITTER_A, 8, 8)};
    auto map {mapper->LoadMapFromText("PropertyCallbacks", "PropertyCallbacks.fomap", MakeMapText(body))};
    REQUIRE(map);
    mapper->ShowMap(map);
    REQUIRE_FALSE(mapper->IsMapDirty(map));

    SECTION("SwitchingTheCurrentMapKeepsTheEditOnItsOriginalMap")
    {
        auto other_map {mapper->LoadMapFromText("OtherPropertyCallbacks", "OtherPropertyCallbacks.fomap", MakeMapText(""))};
        REQUIRE(other_map);
        auto critter {map->GetCritters().front()};
        bool callback_ran {false};
        critter->GetPropertyScaleFactor()->AddPostSetter([&](nptr<Entity>, ptr<const Property>) {
            callback_ran = true;
            CHECK(mapper->IsMapDirty(map));
            mapper->ShowMap(other_map);
        });

        CHECK(mapper->ApplyEntityPropertyText(critter, critter->GetPropertyScaleFactor(), "7"));
        CHECK(callback_ran);
        CHECK(mapper->GetCurMap() == other_map);
        CHECK(mapper->IsMapDirty(map));
        CHECK_FALSE(mapper->IsMapDirty(other_map));
    }

    SECTION("UnloadingTheEditedMapDoesNotLeaveDeadTargetsOrDirtyEntries")
    {
        // Retain the map while checking its terminal state after the callback unloads it
        auto held_map {map.hold_ref()};
        ptr<CritterHexView> critter {map->GetCritters().front()};
        auto prop {critter->GetPropertyScaleFactor()};
        bool callback_ran {false};
        prop->AddPostSetter([&](nptr<Entity>, ptr<const Property>) {
            callback_ran = true;
            CHECK(mapper->IsMapDirty(map));
            mapper->UnloadMap(map);
        });

        CHECK(mapper->ApplyEntityPropertyText(critter, prop, "7"));
        CHECK(callback_ran);
        CHECK(held_map->IsDestroyed());
        CHECK_FALSE(mapper->IsMapDirty(held_map));
        CHECK_FALSE(mapper->GetCurMap());
    }

    SECTION("FailingPostSetterLeavesTheEditInPlace")
    {
        auto primary {map->GetItem(ident_t {20})};
        REQUIRE(primary);
        auto prop {primary->GetProperties()->GetRegistrar()->FindProperty("AuthoringNumber")};
        REQUIRE(prop);
        prop->AddPostSetter([](nptr<Entity>, ptr<const Property>) { throw GenericException("Deliberate failure behind the store"); });

        CHECK(mapper->ApplyEntityPropertyText(primary, prop, "30"));
        CHECK(primary->GetProperties()->SavePropertyToText(prop) == "30");
        CHECK(mapper->IsMapDirty(map));
    }

    SECTION("RefusedValueEndsTheEdit")
    {
        auto primary {map->GetItem(ident_t {20})};
        REQUIRE(primary);
        auto prop {primary->GetProperties()->GetRegistrar()->FindProperty("AuthoringNumber")};
        REQUIRE(prop);
        string prev_text {primary->GetProperties()->SavePropertyToText(prop)};
        prop->AddSetter([](nptr<Entity>, ptr<const Property>, PropertyRawData&) { throw GenericException("Deliberate refusal of the value"); });

        CHECK_THROWS_WITH(mapper->ApplyEntityPropertyText(primary, prop, "30"), Catch::Matchers::ContainsSubstring("Deliberate refusal"));
        CHECK(primary->GetProperties()->SavePropertyToText(prop) == prev_text);
    }

    SECTION("DestroyingAnotherPreparedSiblingSkipsItsLaterCommit")
    {
        auto primary {map->GetItem(ident_t {20})};
        auto sibling {map->GetItem(ident_t {21})};
        REQUIRE(primary);
        REQUIRE(sibling);
        auto prop {primary->GetProperties()->GetRegistrar()->FindProperty("AuthoringNumber")};
        REQUIRE(prop);
        bool callback_ran {false};
        prop->AddPostSetter([&](nptr<Entity> entity, ptr<const Property>) {
            if (entity == primary) {
                callback_ran = true;
                CHECK(mapper->IsMapDirty(map));
                mapper->DeleteEntity(sibling);
            }
        });

        CHECK_NOTHROW(mapper->ApplyEntityPropertyText(primary, prop, "30"));
        CHECK(callback_ran);
        CHECK(primary->GetProperties()->SavePropertyToText(prop) == "30");
        CHECK_FALSE(map->GetItem(ident_t {21}));
    }

    SECTION("InspectorHistoryStaysWithTheOriginalMapAfterCallbackSwitchesMaps")
    {
        auto other_map {mapper->LoadMapFromText("OtherInspectorMap", "OtherInspectorMap.fomap", MakeMapText(""))};
        REQUIRE(other_map);
        auto primary {map->GetItem(ident_t {20})};
        REQUIRE(primary);
        auto prop {primary->GetProperties()->GetRegistrar()->FindProperty("AuthoringNumber")};
        REQUIRE(prop);
        mapper->ShowProps = {prop};
        mapper->InspectorSelectedLine = 3;
        mapper->InspectorSelectedLineInitialValue = "0";
        mapper->InspectorSelectedLineValue = "30";
        prop->AddPostSetter([&](nptr<Entity> entity, ptr<const Property>) {
            if (entity == primary && primary->GetProperties()->SavePropertyToText(prop) == "30") {
                mapper->ShowMap(other_map);
            }
        });

        REQUIRE_NOTHROW(mapper->ApplyInspectorPropertyEdit(primary));
        CHECK(mapper->GetCurMap() == other_map);
        CHECK_FALSE(mapper->CanUndo());
        mapper->ShowMap(map);
        REQUIRE(mapper->CanUndo());
        REQUIRE(mapper->ExecuteUndo());
        CHECK(primary->GetProperties()->SavePropertyToText(prop) == "0");
        REQUIRE(mapper->ExecuteRedo());
        CHECK(mapper->GetCurMap() == other_map);
        CHECK_FALSE(mapper->CanUndo());
    }

    SECTION("InspectorEditCanUnloadItsMapDuringPostSetter")
    {
        auto held_map {map.hold_ref()};
        ptr<CritterHexView> critter {map->GetCritters().front()};
        auto prop {critter->GetPropertyScaleFactor()};
        mapper->ShowProps = {prop};
        mapper->InspectorSelectedLine = 3;
        mapper->InspectorSelectedLineInitialValue = "0";
        mapper->InspectorSelectedLineValue = "7";
        prop->AddPostSetter([&](nptr<Entity>, ptr<const Property>) { mapper->UnloadMap(map); });
        CHECK_NOTHROW(mapper->ApplyInspectorPropertyEdit(critter));
        CHECK(held_map->IsDestroyed());
        CHECK_FALSE(mapper->GetCurMap());
        CHECK_FALSE(mapper->IsMapDirty(held_map));
    }

    SECTION("UndoCanUnloadTheEditedMapFromItsPostSetter")
    {
        auto held_map {map.hold_ref()};
        auto primary {map->GetItem(ident_t {20})};
        REQUIRE(primary);
        auto prop {primary->GetProperties()->GetRegistrar()->FindProperty("AuthoringNumber")};
        REQUIRE(prop);
        mapper->ShowProps = {prop};
        mapper->InspectorSelectedLine = 3;
        mapper->InspectorSelectedLineInitialValue = "0";
        mapper->InspectorSelectedLineValue = "30";
        mapper->ApplyInspectorPropertyEdit(primary);
        REQUIRE(mapper->CanUndo());
        prop->AddPostSetter([&](nptr<Entity>, ptr<const Property>) { mapper->UnloadMap(map); });
        CHECK_FALSE(mapper->ExecuteUndo());
        CHECK(held_map->IsDestroyed());
        CHECK_FALSE(mapper->GetCurMap());
        CHECK_FALSE(mapper->IsMapDirty(held_map));
    }

    SECTION("RedoCanUnloadTheEditedMapFromItsPostSetter")
    {
        auto held_map {map.hold_ref()};
        auto primary {map->GetItem(ident_t {20})};
        REQUIRE(primary);
        auto prop {primary->GetProperties()->GetRegistrar()->FindProperty("AuthoringNumber")};
        REQUIRE(prop);
        mapper->ShowProps = {prop};
        mapper->InspectorSelectedLine = 3;
        mapper->InspectorSelectedLineInitialValue = "0";
        mapper->InspectorSelectedLineValue = "30";
        mapper->ApplyInspectorPropertyEdit(primary);
        REQUIRE(mapper->ExecuteUndo());
        REQUIRE(mapper->CanRedo());
        prop->AddPostSetter([&](nptr<Entity>, ptr<const Property>) { mapper->UnloadMap(map); });
        CHECK_FALSE(mapper->ExecuteRedo());
        CHECK(held_map->IsDestroyed());
        CHECK_FALSE(mapper->GetCurMap());
        CHECK_FALSE(mapper->IsMapDirty(held_map));
    }
}

static void SetupMapperImGui()
{
    REQUIRE(ImGui::GetCurrentContext() == nullptr);
    ImGuiExt::Init();

    ImGuiIO& io {ImGui::GetIO()};
    io.DisplaySize = ImVec2 {1920.0f, 1080.0f};
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
}

static void DestroyMapperImGui() noexcept
{
    safe_call([] {
        if (ImGui::GetCurrentContext() != nullptr) {
            ImGui::DestroyContext();
        }
    });
}

static void PressMapperKey(ptr<MapperEngine> mapper, KeyCode code)
{
    InputEvent down {};
    down.Type = InputEvent::EventType::KeyDownEvent;
    down.KeyDown.Code = code;
    mapper->ProcessMapperInputEvent(down);

    InputEvent up {};
    up.Type = InputEvent::EventType::KeyUpEvent;
    up.KeyUp.Code = code;
    mapper->ProcessMapperInputEvent(up);
}

static void ClickMapperMouse(ptr<MapperEngine> mapper, ipos32 screen_pos)
{
    mapper->MousePos = screen_pos;

    InputEvent down {};
    down.Type = InputEvent::EventType::MouseDownEvent;
    down.MouseDown.Button = MouseButton::Left;
    mapper->ProcessMapperInputEvent(down);

    InputEvent up {};
    up.Type = InputEvent::EventType::MouseUpEvent;
    up.MouseUp.Button = MouseButton::Left;
    mapper->ProcessMapperInputEvent(up);
}

static auto StepMapperHex(msize map_size, mpos hex, hdir dir, int32_t count = 1) -> mpos
{
    ipos32 raw_hex {hex.x, hex.y};

    for (int32_t i {0}; i < count; i++) {
        GeometryHelper::MoveHexByDirUnsafe(raw_hex, dir);
    }

    return map_size.from_raw_pos(raw_hex);
}

static auto GetMapperUndoDepth(ptr<MapperEngine> mapper, ptr<MapView> map) -> size_t
{
    auto ctx {mapper->GetUndoContext(nptr<MapView> {map}, false)};
    return ctx ? ctx->UndoStack.size() : 0;
}

static auto GetItemFootprintEntries(ptr<const ItemHexView> item) -> vector<mpos>
{
    auto entries {item->GetMultihexEntries()};
    return entries ? *entries : vector<mpos> {};
}

TEST_CASE("MapperRotatesSelectedItems")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    // Item 13 is a same-prototype neighbour of item 10 that the tests never select
    mpos neighbour_hex {StepMapperHex(msize {32, 32}, mpos {5, 5}, hdir::East)};
    string body {MakeItemBlock(10, GEOMETRY_A, 5, 5, "Dir = 30") + MakeItemBlock(11, GEOMETRY_A, 15, 15, "Dir = 90") + MakeItemBlock(12, TILE_A, 25, 25) + MakeItemBlock(13, GEOMETRY_A, neighbour_hex.x, neighbour_hex.y, "Dir = 150") + MakeItemBlock(14, GEOMETRY_TILE, 25, 5, "Dir = 90")};
    auto map {mapper->LoadMapFromText("RotateMap", "RotateMap.fomap", MakeMapText(body))};
    REQUIRE(map);
    mapper->ShowMap(map);

    SetupMapperImGui();
    auto destroy_context {scope_exit([]() noexcept { DestroyMapperImGui(); })};

    ptr<ItemHexView> item_a {map->GetItem(ident_t {10}).as_ptr()};
    ptr<ItemHexView> item_b {map->GetItem(ident_t {11}).as_ptr()};
    ptr<ItemHexView> plain {map->GetItem(ident_t {12}).as_ptr()};
    mpos east_of_a {StepMapperHex(map->GetSize(), item_a->GetHex(), hdir::East)};
    mpos east_of_b {StepMapperHex(map->GetSize(), item_b->GetHex(), hdir::East)};
    mpos south_east_of_b {StepMapperHex(map->GetSize(), item_b->GetHex(), hdir::SouthEast)};

    REQUIRE(item_a->GetSprite()->GetSize() == isize32 {4, 2});
    REQUIRE(item_b->GetSprite()->GetSize() == isize32 {6, 3});
    REQUIRE(GetItemFootprintEntries(item_a).empty());
    REQUIRE(GetItemFootprintEntries(item_b) == vector<mpos> {east_of_b});
    REQUIRE_FALSE(mapper->IsMapDirty(map));

    mapper->SelectAdd(item_a);
    mapper->SelectAdd(item_b);
    mapper->SelectAdd(plain);
    REQUIRE(mapper->SelectedEntities.size() == 3);

    size_t undo_depth_before {GetMapperUndoDepth(mapper, map)};

    SECTION("TheHotkeyStepsEveryItemToItsNextAngleWithOneUndo")
    {
        PressMapperKey(mapper, KeyCode::R);

        CHECK(item_a->GetDir() == mdir {90});
        CHECK(item_a->GetSprite()->GetSize() == isize32 {6, 3});
        CHECK(item_a->GetSpriteOffset() == ipos32 {5, 3});
        CHECK(GetItemFootprintEntries(item_a) == vector<mpos> {east_of_a});

        CHECK(item_b->GetDir() == mdir {150});
        CHECK(item_b->GetSprite()->GetSize() == isize32 {8, 4});
        CHECK(item_b->GetSpriteOffset() == ipos32 {-4, 6});
        CHECK(GetItemFootprintEntries(item_b) == vector<mpos> {south_east_of_b});

        CHECK(plain->GetDir() == mdir {});
        CHECK(mapper->IsMapDirty(map));

        REQUIRE(GetMapperUndoDepth(mapper, map) == undo_depth_before + 1);
        REQUIRE(mapper->ExecuteUndo());

        CHECK(item_a->GetDir() == mdir {30});
        CHECK(item_a->GetSprite()->GetSize() == isize32 {4, 2});
        CHECK(item_a->GetSpriteOffset() == ipos32 {2, -1});
        CHECK(GetItemFootprintEntries(item_a).empty());
        CHECK(item_b->GetDir() == mdir {90});
        CHECK(item_b->GetSprite()->GetSize() == isize32 {6, 3});
        CHECK(item_b->GetSpriteOffset() == ipos32 {5, 3});
        CHECK(GetItemFootprintEntries(item_b) == vector<mpos> {east_of_b});
        CHECK(GetMapperUndoDepth(mapper, map) == undo_depth_before);

        REQUIRE(mapper->ExecuteRedo());

        CHECK(item_a->GetDir() == mdir {90});
        CHECK(item_b->GetDir() == mdir {150});
        CHECK(item_b->GetSprite()->GetSize() == isize32 {8, 4});
    }

    SECTION("OnlySelectedItemsRotateAndUndoReplaysExactlyThem")
    {
        ptr<ItemHexView> neighbour {map->GetItem(ident_t {13}).as_ptr()};
        REQUIRE(neighbour->GetHex() == neighbour_hex);
        REQUIRE(neighbour->GetDir() == mdir {150});

        mapper->SelectClear();
        mapper->SelectAdd(item_a);

        mapper->HandleRotateItemsHotkey(false);

        CHECK(item_a->GetDir() == mdir {90});
        CHECK(neighbour->GetDir() == mdir {150});
        CHECK(item_b->GetDir() == mdir {90});
        REQUIRE(mapper->ExecuteUndo());

        CHECK(item_a->GetDir() == mdir {30});
        CHECK(neighbour->GetDir() == mdir {150});
        REQUIRE(mapper->ExecuteRedo());

        CHECK(item_a->GetDir() == mdir {90});
        CHECK(neighbour->GetDir() == mdir {150});
    }

    SECTION("TwoSelectedItemsRotateIndependentlyAndUndoRestoresEach")
    {
        mapper->SelectClear();
        mapper->SelectAdd(item_a);
        mapper->SelectAdd(item_b);

        mapper->HandleRotateItemsHotkey(false);
        mapper->HandleRotateItemsHotkey(false);

        CHECK(item_a->GetDir() == mdir {150});
        CHECK(item_b->GetDir() == mdir {30});
        REQUIRE(mapper->ExecuteUndo());

        CHECK(item_a->GetDir() == mdir {90});
        CHECK(item_b->GetDir() == mdir {150});
        REQUIRE(mapper->ExecuteUndo());

        CHECK(item_a->GetDir() == mdir {30});
        CHECK(item_b->GetDir() == mdir {90});
    }

    SECTION("TheReverseHotkeyWrapsAroundTheAngles")
    {
        mapper->HandleRotateItemsHotkey(true);

        CHECK(item_a->GetDir() == mdir {150});
        CHECK(item_a->GetSprite()->GetSize() == isize32 {8, 4});
        CHECK(item_b->GetDir() == mdir {30});
        CHECK(item_b->GetSprite()->GetSize() == isize32 {4, 2});
        CHECK(GetItemFootprintEntries(item_b).empty());
        CHECK(GetMapperUndoDepth(mapper, map) == undo_depth_before + 1);

        mapper->HandleRotateItemsHotkey(false);

        CHECK(item_a->GetDir() == mdir {30});
        CHECK(item_b->GetDir() == mdir {90});
    }

    SECTION("TheSavedMapKeepsTheNewDirections")
    {
        mapper->RotateSelectedItems(1);

        string saved {map->SaveToText("RotateSaved")};
        CHECK(saved.find("Dir = 90") != string::npos);
        CHECK(saved.find("Dir = 150") != string::npos);
        CHECK(saved.find("Dir = 30") == string::npos);
    }

    SECTION("ItemsWithoutGeometryAreSkipped")
    {
        mapper->SelectClear();
        mapper->SelectAdd(plain);

        CHECK_FALSE(mapper->CanRotateItems());

        mapper->HandleRotateItemsHotkey(false);

        CHECK(plain->GetDir() == mdir {});
        CHECK(GetMapperUndoDepth(mapper, map) == undo_depth_before);
        CHECK_FALSE(mapper->IsMapDirty(map));
    }

    SECTION("TilesKeepTheirDirectionLikeInPlacementMode")
    {
        ptr<ItemHexView> tile {map->GetItem(ident_t {14}).as_ptr()};
        REQUIRE(tile->GetIsTile());
        REQUIRE(tile->GetDir() == mdir {90});

        mapper->SelectClear();
        mapper->SelectAdd(tile);

        CHECK_FALSE(mapper->CanRotateItems());

        PressMapperKey(mapper, KeyCode::R);
        mapper->RotateSelectedItems(1);

        CHECK(tile->GetDir() == mdir {90});
        CHECK(GetMapperUndoDepth(mapper, map) == undo_depth_before);
        CHECK_FALSE(mapper->IsMapDirty(map));

        // A tile in the selection does not stop the standing items beside it
        mapper->SelectAdd(item_a);

        CHECK(mapper->CanRotateItems());

        PressMapperKey(mapper, KeyCode::R);

        CHECK(item_a->GetDir() == mdir {90});
        CHECK(tile->GetDir() == mdir {90});
        CHECK(GetMapperUndoDepth(mapper, map) == undo_depth_before + 1);
    }

    SECTION("TypingTextBlocksTheHotkey")
    {
        ImGui::GetIO().WantTextInput = true;
        PressMapperKey(mapper, KeyCode::R);

        CHECK(item_a->GetDir() == mdir {30});
        CHECK(item_b->GetDir() == mdir {90});
        CHECK(GetMapperUndoDepth(mapper, map) == undo_depth_before);
    }
}

TEST_CASE("MapperEditRefreshesDirAndPicMap")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    auto map {mapper->LoadMapFromText("EditMap", "EditMap.fomap", MakeMapText(MakeItemBlock(10, GEOMETRY_A, 5, 5, "Dir = 30")))};
    REQUIRE(map);
    mapper->ShowMap(map);

    ptr<ItemHexView> item {map->GetItem(ident_t {10}).as_ptr()};
    mpos south_east {StepMapperHex(map->GetSize(), item->GetHex(), hdir::SouthEast)};

    REQUIRE(item->GetSprite()->GetSize() == isize32 {4, 2});

    SECTION("DirEditSwitchesTheSpriteAngleAndFootprint")
    {
        REQUIRE(mapper->ApplyEntityPropertyText(item, item->GetPropertyDir(), "150"));

        CHECK(item->GetDir() == mdir {150});
        CHECK(item->GetSprite()->GetSize() == isize32 {8, 4});
        CHECK(item->GetSpriteOffset() == ipos32 {-4, 6});
        CHECK(GetItemFootprintEntries(item) == vector<mpos> {south_east});
        CHECK(item->GetFootprintHexes() == vector<mpos> {item->GetHex(), south_east});
    }

    SECTION("PicMapEditReloadsTheSpriteAndDropsTheFootprint")
    {
        REQUIRE(mapper->ApplyEntityPropertyText(item, item->GetPropertyDir(), "90"));
        REQUIRE_FALSE(GetItemFootprintEntries(item).empty());

        REQUIRE(mapper->ApplyEntityPropertyText(item, item->GetPropertyPicMap(), TILE_PICTURE));

        CHECK(item->GetSprite()->GetSize() == isize32 {32, 16});
        CHECK(item->GetSpriteOffset() == ipos32 {});
        CHECK(GetItemFootprintEntries(item).empty());

        REQUIRE(mapper->ApplyEntityPropertyText(item, item->GetPropertyPicMap(), BakerTests::ANGLE_SPRITE_PATH));

        CHECK(item->GetSprite()->GetSize() == isize32 {6, 3});
        CHECK_FALSE(GetItemFootprintEntries(item).empty());
    }

    SECTION("InspectorEditAndItsUndoRefreshTheItem")
    {
        mapper->ShowProps = {item->GetPropertyDir()};
        mapper->InspectorSelectedLine = 3;
        mapper->InspectorSelectedLineInitialValue = "30";
        mapper->InspectorSelectedLineValue = "150";

        mapper->ApplyInspectorPropertyEdit(item);

        CHECK(item->GetSprite()->GetSize() == isize32 {8, 4});
        CHECK(GetItemFootprintEntries(item) == vector<mpos> {south_east});
        REQUIRE(mapper->ExecuteUndo());

        CHECK(item->GetDir() == mdir {30});
        CHECK(item->GetSprite()->GetSize() == isize32 {4, 2});
        CHECK(GetItemFootprintEntries(item).empty());
        REQUIRE(mapper->ExecuteRedo());

        CHECK(item->GetSprite()->GetSize() == isize32 {8, 4});
        CHECK(GetItemFootprintEntries(item) == vector<mpos> {south_east});
    }
}

TEST_CASE("MapperPlacesItemsWithChosenDir")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    auto map {mapper->LoadMapFromText("PlaceMap", "PlaceMap.fomap", MakeMapText(""))};
    REQUIRE(map);
    mapper->ShowMap(map);
    mapper->SetActivePanelMode(MapperEngine::INT_MODE_ITEM);
    map->InstantScrollTo(mpos {12, 12});
    map->RebuildMap();

    SetupMapperImGui();
    auto destroy_context {scope_exit([]() noexcept { DestroyMapperImGui(); })};

    hstring geometry_a {mapper->Hashes.to_hashed_string(GEOMETRY_A)};
    hstring tile_a {mapper->Hashes.to_hashed_string(TILE_A)};

    auto pick_proto {[&](hstring proto_id) {
        REQUIRE(mapper->ActiveItemProtos);

        for (int32_t i {0}; i < numeric_cast<int32_t>(mapper->ActiveItemProtos->size()); i++) {
            if ((*mapper->ActiveItemProtos)[numeric_cast<size_t>(i)]->GetProtoId() == proto_id) {
                mapper->SetActiveProtoIndex(i);
                mapper->SetCurMode(MapperEngine::CUR_MODE_PLACE_OBJECT);
                return;
            }
        }

        FAIL("Prototype is missing from the item palette");
    }};

    // The hexes are spread out so that the placed items never merge into one mesh
    auto screen_pos_of {[&](mpos hex) {
        ipos32 origin_pos {map->MapToScreenPos(map->GetHexMapPos(hex))};
        ipos32 found_pos {};
        bool found {false};

        for (int32_t dy {0}; dy < 40 && !found; dy += 2) {
            for (int32_t dx {0}; dx < 40 && !found; dx += 2) {
                mpos hit_hex {};
                ipos32 pos {origin_pos.x + dx, origin_pos.y + dy};

                if (map->GetHexAtScreen(pos, hit_hex, nullptr) && hit_hex == hex) {
                    found_pos = pos;
                    found = true;
                }
            }
        }

        REQUIRE(found);
        return found_pos;
    }};

    auto find_item_on {[&](hstring proto_id, mpos hex) -> nptr<ItemHexView> {
        for (auto& item : map->GetItems()) {
            if (item->GetProtoId() == proto_id && item->GetHex() == hex) {
                return item;
            }
        }

        return nullptr;
    }};

    mpos first_hex {12, 12};
    pick_proto(geometry_a);
    REQUIRE(mapper->CanRotateItems());

    PressMapperKey(mapper, KeyCode::R);
    ClickMapperMouse(mapper, screen_pos_of(first_hex));

    auto placed {find_item_on(geometry_a, first_hex)};
    REQUIRE(placed);
    CHECK(placed->GetDir() == mdir {90});
    CHECK(placed->GetSprite()->GetSize() == isize32 {6, 3});
    CHECK(GetItemFootprintEntries(placed) == vector<mpos> {StepMapperHex(map->GetSize(), first_hex, hdir::East)});
    CHECK(mapper->CurMode == MapperEngine::CUR_MODE_DEFAULT);
    CHECK(mapper->IsMapDirty(map));

    ident_t placed_id {placed->GetId()};

    SECTION("UndoRemovesTheItemAndRedoRestoresItsDir")
    {
        REQUIRE(mapper->ExecuteUndo());
        CHECK_FALSE(find_item_on(geometry_a, first_hex));

        REQUIRE(mapper->ExecuteRedo());

        auto restored {map->GetItem(placed_id)};
        REQUIRE(restored);
        CHECK(restored->GetDir() == mdir {90});
        CHECK(restored->GetSprite()->GetSize() == isize32 {6, 3});
    }

    SECTION("EveryPaletteChoiceStartsFromThePrototypeDirection")
    {
        mpos second_hex {12, 17};
        mpos third_hex {17, 17};

        // Picking the same prototype again forgets the direction chosen before
        pick_proto(geometry_a);
        ClickMapperMouse(mapper, screen_pos_of(second_hex));
        REQUIRE(find_item_on(geometry_a, second_hex));
        CHECK(find_item_on(geometry_a, second_hex)->GetDir() == mdir {});

        // Choosing another prototype and coming back starts over too
        pick_proto(geometry_a);
        PressMapperKey(mapper, KeyCode::R);
        CHECK(mapper->PlaceItemDir == mdir {90});
        pick_proto(tile_a);
        pick_proto(geometry_a);
        CHECK(mapper->PlaceItemDir == mdir {});

        PressMapperKey(mapper, KeyCode::R);
        ClickMapperMouse(mapper, screen_pos_of(third_hex));
        REQUIRE(find_item_on(geometry_a, third_hex));
        CHECK(find_item_on(geometry_a, third_hex)->GetDir() == mdir {90});
    }

    SECTION("TilePrototypesDoNotTakePartInPlacementRotation")
    {
        pick_proto(mapper->Hashes.to_hashed_string(GEOMETRY_TILE));

        CHECK_FALSE(mapper->CanRotateItems());

        PressMapperKey(mapper, KeyCode::R);

        CHECK(mapper->PlaceItemDir == mdir {});
    }
}

TEST_CASE("MapperRotateButtonMatchesHotkey")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    string body {MakeItemBlock(10, GEOMETRY_A, 5, 5, "Dir = 30") + MakeItemBlock(11, GEOMETRY_A, 15, 15, "Dir = 90") + MakeItemBlock(12, GEOMETRY_TILE, 25, 5, "Dir = 30")};
    auto map {mapper->LoadMapFromText("ButtonMap", "ButtonMap.fomap", MakeMapText(body))};
    REQUIRE(map);
    mapper->ShowMap(map);

    SetupMapperImGui();
    auto destroy_context {scope_exit([]() noexcept { DestroyMapperImGui(); })};

    mapper->MapWindowVisible = true;

    ptr<ItemHexView> item_a {map->GetItem(ident_t {10}).as_ptr()};
    ptr<ItemHexView> item_b {map->GetItem(ident_t {11}).as_ptr()};

    auto draw_frame {[&] {
        ImGui::NewFrame();
        REQUIRE_NOTHROW(mapper->DrawMapWindowImGui());
        ImGui::Render();
    }};

    auto press_button {[&] {
        draw_frame();
        REQUIRE(ImGuiTestHarness::ActivateItem("Controls", "Rotate"));
        draw_frame();
    }};

    SECTION("PressingTheButtonDoesWhatTheHotkeyDoes")
    {
        mapper->SelectAdd(item_a);
        mapper->SelectAdd(item_b);

        press_button();

        CHECK(item_a->GetDir() == mdir {90});
        CHECK(item_a->GetSprite()->GetSize() == isize32 {6, 3});
        CHECK(item_b->GetDir() == mdir {150});
        CHECK(item_b->GetSprite()->GetSize() == isize32 {8, 4});
        CHECK(mapper->IsMapDirty(map));
        CHECK(mapper->GetUndoLabel() == "Rotate items");

        REQUIRE(mapper->ExecuteUndo());

        CHECK(item_a->GetDir() == mdir {30});
        CHECK(item_b->GetDir() == mdir {90});
    }

    SECTION("TheButtonIsUnavailableWithoutRotatableSelection")
    {
        CHECK_FALSE(mapper->CanRotateItems());

        press_button();

        CHECK(item_a->GetDir() == mdir {30});
        CHECK(item_b->GetDir() == mdir {90});
        CHECK_FALSE(mapper->CanUndo());
    }

    SECTION("TheButtonIsUnavailableWhenOnlyTilesAreSelected")
    {
        ptr<ItemHexView> tile {map->GetItem(ident_t {12}).as_ptr()};
        REQUIRE(tile->GetIsTile());

        mapper->SelectAdd(tile);

        CHECK_FALSE(mapper->CanRotateItems());

        press_button();

        CHECK(tile->GetDir() == mdir {30});
        CHECK_FALSE(mapper->CanUndo());
    }

    SECTION("TheButtonTooltipNamesTheHotkey")
    {
        mapper->SelectAdd(item_a);
        draw_frame();
        draw_frame();

        auto controls {ImGuiTestHarness::FindWindow("Controls")};
        REQUIRE(controls);

        ImGuiContext& context {*ImGui::GetCurrentContext()};
        ImGuiID button_id {ImGuiTestHarness::GetItemId(controls, "Rotate")};
        float32_t button_x {controls->Pos.x + 24.0f};
        bool hovered {false};

        // The button position is not known up front, so the cursor sweeps the window until the button reports a hover
        for (float32_t y {controls->Pos.y}; y < controls->Pos.y + controls->Size.y && !hovered; y += 2.0f) {
            ImGui::GetIO().AddMousePosEvent(button_x, y);
            ImGui::NewFrame();
            REQUIRE_NOTHROW(mapper->DrawMapWindowImGui());
            hovered = context.HoveredId == button_id;
            ImGui::Render();
        }

        REQUIRE(hovered);

        // The tooltip window sizes itself from the previous frame, so the hover is held for one more frame
        draw_frame();

        auto tooltip {ImGuiTestHarness::FindWindow("##Tooltip_00")};
        REQUIRE(tooltip);
        CHECK(tooltip->WasActive);

        float32_t text_width {tooltip->Size.x - ImGui::GetStyle().WindowPadding.x * 2.0f};
        CHECK(std::abs(text_width - ImGui::CalcTextSize("Rotate selected items, or the placement direction in placement mode (R / Shift+R)").x) < 1.0f);
    }
}

TEST_CASE("MapperMultihexToolsUseGeometryFootprint")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    hstring geometry_a {mapper->Hashes.to_hashed_string(GEOMETRY_A)};

    REQUIRE(mapper->GetProtoItem(geometry_a));
    REQUIRE(mapper->GetProtoItem(geometry_a)->GetMultihexLines().empty());
    REQUIRE(mapper->GetProtoItem(geometry_a)->GetMultihexGeneration() == MultihexGenerationType::SameSibling);

    int32_t map_counter {0};

    // Two items on one row: the offset decides whether the footprint of the first angle reaches the hex between them
    auto load_pair {[&](string_view dir_a, string_view dir_b, hdir offset_dir, int32_t offset_count) {
        mpos origin {10, 10};
        mpos other {StepMapperHex(msize {32, 32}, origin, offset_dir, offset_count)};
        string body {MakeItemBlock(10, GEOMETRY_A, origin.x, origin.y, strex("Dir = {}", dir_a).str()) + MakeItemBlock(11, GEOMETRY_A, other.x, other.y, strex("Dir = {}", dir_b).str())};
        string map_name {strex("PairMap{}", map_counter++).str()};

        return mapper->LoadMapFromText(map_name, strex("{}.fomap", map_name).str(), MakeMapText(body));
    }};

    SECTION("MergeCountsTheFootprintHexesOfTheAngle")
    {
        auto joined {load_pair("90", "90", hdir::East, 2)};
        REQUIRE(joined);
        CHECK(CountItemsOfProto(joined, geometry_a) == 1);

        auto apart {load_pair("30", "30", hdir::East, 2)};
        REQUIRE(apart);
        CHECK(CountItemsOfProto(apart, geometry_a) == 2);
    }

    SECTION("TheFootprintLinesJoinItemsWhoseOriginsAreNotAdjacent")
    {
        hstring bent {mapper->Hashes.to_hashed_string(GEOMETRY_B)};
        msize map_size {32, 32};

        auto footprint_of {[&](mpos origin) { return vector<mpos> {origin, StepMapperHex(map_size, origin, hdir::East), StepMapperHex(map_size, origin, hdir::SouthEast)}; }};

        auto is_near {[&](mpos hex, const vector<mpos>& hexes, bool allow_same) {
            for (mpos other : hexes) {
                if (hex == other) {
                    if (allow_same) {
                        return true;
                    }

                    continue;
                }

                for (int32_t i {0}; i < GameSettings::MAP_DIR_COUNT; i++) {
                    if (StepMapperHex(map_size, hex, hdir(i)) == other) {
                        return true;
                    }
                }
            }

            return false;
        }};

        // The second origin is two steps away along east minus south-east
        mpos first {10, 10};
        mpos second {StepMapperHex(map_size, StepMapperHex(map_size, StepMapperHex(map_size, StepMapperHex(map_size, first, hdir::East), hdir::NorthWest), hdir::East), hdir::NorthWest)};

        // The footprints touch each other while neither origin touches the other footprint
        bool footprints_touch {false};

        for (mpos hex : footprint_of(first)) {
            footprints_touch = footprints_touch || is_near(hex, footprint_of(second), true);
        }

        REQUIRE(footprints_touch);
        REQUIRE_FALSE(is_near(second, footprint_of(first), true));
        REQUIRE_FALSE(is_near(first, footprint_of(second), true));

        auto load_bent {[&](string_view dir) {
            string body {MakeItemBlock(10, GEOMETRY_B, first.x, first.y, strex("Dir = {}", dir).str()) + MakeItemBlock(11, GEOMETRY_B, second.x, second.y, strex("Dir = {}", dir).str())};
            string map_name {strex("BentMap{}", map_counter++).str()};

            return mapper->LoadMapFromText(map_name, strex("{}.fomap", map_name).str(), MakeMapText(body));
        }};

        auto joined {load_bent("210")};
        REQUIRE(joined);
        CHECK(CountItemsOfProto(joined, bent) == 1);

        // The single-hex angle leaves the same two origins unconnected
        auto apart {load_bent("30")};
        REQUIRE(apart);
        CHECK(CountItemsOfProto(apart, bent) == 2);
    }

    SECTION("ItemsWithDifferentDirsAreNotMerged")
    {
        auto same_dir {load_pair("90", "90", hdir::East, 1)};
        REQUIRE(same_dir);
        CHECK(CountItemsOfProto(same_dir, geometry_a) == 1);

        // A clean item matches its prototype, yet it must not join a neighbour that faces another way
        auto clean_neighbour {load_pair("90", "0", hdir::East, 1)};
        REQUIRE(clean_neighbour);
        CHECK(CountItemsOfProto(clean_neighbour, geometry_a) == 2);

        auto other_dir {load_pair("90", "150", hdir::East, 1)};
        REQUIRE(other_dir);
        CHECK(CountItemsOfProto(other_dir, geometry_a) == 2);
    }

    SECTION("ClickingAFootprintHexSelectsTheItem")
    {
        auto map {load_pair("90", "90", hdir::East, 2)};
        REQUIRE(map);
        mapper->ShowMap(map);
        REQUIRE(CountItemsOfProto(map, geometry_a) == 1);

        SetupMapperImGui();
        auto destroy_context {scope_exit([]() noexcept { DestroyMapperImGui(); })};

        nptr<ItemHexView> merged {};

        for (auto& item : map->GetItems()) {
            if (item->GetProtoId() == geometry_a) {
                merged = item;
            }
        }

        REQUIRE(merged);
        REQUIRE(merged->IsNonEmptyMultihexMesh());

        // The first line hex belongs to the item at the origin, the second one to the item in the mesh
        mpos origin_line_hex {StepMapperHex(map->GetSize(), mpos {10, 10}, hdir::East)};
        mpos mesh_line_hex {StepMapperHex(map->GetSize(), mpos {10, 10}, hdir::East, 3)};
        mpos mesh_hex {StepMapperHex(map->GetSize(), mpos {10, 10}, hdir::East, 2)};

        mapper->SelectAdd(merged, mesh_line_hex);

        REQUIRE(mapper->SelectedEntities.size() == 1);
        auto selected {mapper->SelectedEntities.front().dyn_cast<ItemHexView>()};
        REQUIRE(selected);
        CHECK(selected->GetHex() == mesh_hex);
        CHECK(selected->GetDir() == mdir {90});

        mapper->SelectClear();

        auto rest {map->GetItemsOnHex(mpos {10, 10})};
        REQUIRE_FALSE(rest.empty());

        mapper->SelectAdd(rest.front(), origin_line_hex);

        REQUIRE(mapper->SelectedEntities.size() == 1);
        CHECK(mapper->SelectedEntities.front().dyn_cast<ItemHexView>()->GetHex() == mpos {10, 10});
    }
}

// The strip sprites of an item: the primary one first, then the extra ones in creation order
static auto GetItemStripSprites(ptr<ItemHexView> item) -> vector<ptr<const MapSprite>>
{
    vector<ptr<const MapSprite>> sprites {};

    if (item->IsMapSpriteValid()) {
        sprites.emplace_back(item->GetMapSprite());
    }

    if (auto extras {item->GetExtraMapSprites()}) {
        for (auto&& [sprite, valid] : *extras) {
            if (valid) {
                sprites.emplace_back(sprite);
            }
        }
    }

    return sprites;
}

// A screen pixel four pixels inside the strip, on the sprite row middle
static auto GetStripScreenPos(ptr<MapView> map, const vector<ptr<const MapSprite>>& sprites, size_t index) -> ipos32
{
    irect32 rect {sprites[0]->GetDrawRect()};
    int32_t center_x {sprites[0]->GetHexOffset().x + sprites[0]->GetPHexOffset()->x};
    pair<int32_t, int32_t> clip {*sprites[index]->GetClipX()};
    int32_t x {center_x + (clip.first == std::numeric_limits<int32_t>::min() ? clip.second - 4 : clip.first + 4)};

    return map->MapToScreenPos({x, rect.y + rect.height / 2});
}

TEST_CASE("MapperClickOnAStripSelectsTheItemAtItsOrigin")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    SetupMapperImGui();
    auto destroy_context {scope_exit([]() noexcept { DestroyMapperImGui(); })};

    hstring bench_proto {mapper->Hashes.to_hashed_string(GEOMETRY_BENCH)};
    mpos origin {10, 10};
    mpos east {StepMapperHex(msize {32, 32}, origin, hdir::East)};

    auto show {[&](string_view body) {
        auto map {mapper->LoadMapFromText("StripClickMap", "StripClickMap.fomap", MakeMapText(body))};
        REQUIRE(map);
        mapper->ShowMap(map);
        map->InstantScrollTo(origin);
        map->RebuildMap();
        return map;
    }};

    // Clicks the second strip, which belongs to the item but stands over the east hex
    auto click_second_strip {[&](ptr<MapView> map, ptr<ItemHexView> item) {
        REQUIRE(item->IsMapSpriteVisible());

        auto sprites {GetItemStripSprites(item)};
        REQUIRE(sprites.size() == 2);
        REQUIRE(sprites[1]->GetHex() == east);

        ipos32 screen_pos {GetStripScreenPos(map, sprites, 1)};
        auto hit {map->GetEntityAtScreen(screen_pos, 0, true)};
        REQUIRE(hit.first == item);
        REQUIRE(hit.second->GetClipX().has_value());
        REQUIRE(hit.second->GetHex() == east);

        ClickMapperMouse(mapper, screen_pos);
    }};

    SECTION("AWholeItemIsSelectedAndNothingIsBrokenOut")
    {
        auto map {show(MakeItemBlock(10, GEOMETRY_BENCH, origin.x, origin.y, "Dir = 0"))};
        ptr<ItemHexView> item {map->GetItem(ident_t {10}).as_ptr()};
        REQUIRE(map->GetItems().size() == 1);

        click_second_strip(map.as_ptr(), item);

        REQUIRE(mapper->SelectedEntities.size() == 1);
        CHECK(mapper->SelectedEntities.front() == item);
        CHECK(map->GetItems().size() == 1);
        CHECK(item->GetHex() == origin);
    }

    SECTION("AMeshHolderWithAnOverrideIsBrokenOutAtItsOwnOrigin")
    {
        auto map {show(MakeItemBlock(10, GEOMETRY_BENCH, origin.x, origin.y, "Dir = 0") + MakeItemBlock(11, GEOMETRY_BENCH, east.x, east.y, "Dir = 0"))};
        nptr<ItemHexView> found_holder {};

        for (auto& item : map->GetItems()) {
            if (item->GetProtoId() == bench_proto) {
                found_holder = item;
            }
        }

        REQUIRE(map->GetItems().size() == 1);
        REQUIRE(found_holder);

        ptr<ItemHexView> holder {found_holder};
        REQUIRE(holder->IsNonEmptyMultihexMesh());
        REQUIRE(holder->GetHex() == origin);
        REQUIRE(holder->GetMultihexMesh() == vector<mpos> {east});

        // The strips keep following the box, while the override moves the footprint west of the origin, off the strip hex
        ipos32 raw_origin {origin};
        ipos32 raw_west {raw_origin};
        GeometryHelper::MoveHexByDirUnsafe(raw_west, hdir::West);
        holder->SetMultihexLines(SpriteGeometryHelper::EncodeMultihexLines(vector<ipos32> {raw_origin, raw_west}, raw_origin));
        map->RebuildMap();

        click_second_strip(map.as_ptr(), holder);

        // The strip is the holder's own, so the holder part is the one that leaves the mesh, never the item at the strip hex
        REQUIRE(mapper->SelectedEntities.size() == 1);
        auto selected {mapper->SelectedEntities.front().dyn_cast<ItemHexView>()};
        REQUIRE(selected);
        CHECK(selected->GetHex() == origin);
        CHECK(map->GetItems().size() == 2);
    }
}

TEST_CASE("MapperRotationRedrawsTheStrips")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    mpos origin {10, 10};
    auto map {mapper->LoadMapFromText("StripRotateMap", "StripRotateMap.fomap", MakeMapText(MakeItemBlock(10, GEOMETRY_BENCH, origin.x, origin.y, "Dir = 0")))};
    REQUIRE(map);
    mapper->ShowMap(map);
    map->InstantScrollTo(origin);

    SetupMapperImGui();
    auto destroy_context {scope_exit([]() noexcept { DestroyMapperImGui(); })};

    ptr<ItemHexView> bench {map->GetItem(ident_t {10}).as_ptr()};

    // A frame is what applies the refresh the rotation requested
    auto draw_frame {[&] {
        ImGui::NewFrame();
        REQUIRE_NOTHROW(mapper->DrawMapperFrame());
        ImGui::Render();
    }};

    // The drawn strips are exactly the strips of the current direction
    auto check_strips_of {[&](mdir dir) {
        REQUIRE(bench->GetDir() == dir);

        auto expected {ItemFootprint::GetStrips(*mapper, bench->GetPicMap(), bench->GetHex(), dir, map->GetSize())};
        auto sprites {GetItemStripSprites(bench)};
        REQUIRE(expected.size() == 2);
        REQUIRE(sprites.size() == expected.size());

        for (size_t i {0}; i < expected.size(); i++) {
            CHECK(sprites[i]->GetHex() == expected[i].Hex);
            REQUIRE(sprites[i]->GetClipX().has_value());
            CHECK(sprites[i]->GetClipX()->first == expected[i].Left);
            CHECK(sprites[i]->GetClipX()->second == expected[i].Right);
        }

        return expected;
    }};

    draw_frame();
    auto first_strips {check_strips_of(mdir {0})};

    mapper->SelectAdd(bench);
    mapper->HandleRotateItemsHotkey(false);
    draw_frame();

    auto rotated_strips {check_strips_of(mdir {60})};

    // The second strip moved from the east hex to the south-east one
    REQUIRE(first_strips[1].Hex != rotated_strips[1].Hex);
    CHECK(rotated_strips[1].Hex == StepMapperHex(map->GetSize(), origin, hdir::SouthEast));

    REQUIRE(mapper->ExecuteUndo());
    draw_frame();
    check_strips_of(mdir {0});

    REQUIRE(mapper->ExecuteRedo());
    draw_frame();
    check_strips_of(mdir {60});
}

TEST_CASE("MapperRotateHandlesReentrantDirPostSetters")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    string body {MakeItemBlock(10, GEOMETRY_A, 5, 5, "Dir = 30") + MakeItemBlock(11, GEOMETRY_A, 15, 15, "Dir = 90")};
    auto map {mapper->LoadMapFromText("ReentrantRotateMap", "ReentrantRotateMap.fomap", MakeMapText(body))};
    REQUIRE(map);
    mapper->ShowMap(map);

    ptr<ItemHexView> item_a {map->GetItem(ident_t {10}).as_ptr()};
    ptr<ItemHexView> item_b {map->GetItem(ident_t {11}).as_ptr()};
    ptr<const Property> dir_prop {item_a->GetPropertyDir()};

    mapper->SelectAdd(item_a);
    mapper->SelectAdd(item_b);
    REQUIRE(mapper->SelectedEntities.size() == 2);

    bool armed {true};

    SECTION("UnloadingTheMapStopsTheRotationAndPushesNoUndo")
    {
        auto held_map {map.hold_ref()};
        dir_prop->AddPostSetter([&](nptr<Entity>, ptr<const Property>) {
            if (armed) {
                armed = false;
                mapper->UnloadMap(map);
            }
        });

        CHECK_NOTHROW(mapper->RotateSelectedItems(1));

        CHECK_FALSE(armed);
        CHECK(held_map->IsDestroyed());
        CHECK_FALSE(mapper->GetCurMap());
        CHECK_FALSE(mapper->IsMapDirty(held_map));
        CHECK_FALSE(mapper->GetUndoContext(nptr<MapView> {held_map}, false));
    }

    SECTION("SwitchingTheMapStopsTheRotationAndKeepsTheUndoWithTheOriginalMap")
    {
        auto other_map {mapper->LoadMapFromText("OtherRotateMap", "OtherRotateMap.fomap", MakeMapText(""))};
        REQUIRE(other_map);
        dir_prop->AddPostSetter([&](nptr<Entity>, ptr<const Property>) {
            if (armed) {
                armed = false;
                mapper->ShowMap(other_map);
            }
        });

        mapper->RotateSelectedItems(1);

        CHECK_FALSE(armed);
        CHECK(item_a->GetDir() == mdir {90});
        CHECK(item_b->GetDir() == mdir {90});
        CHECK(mapper->GetCurMap() == other_map);
        CHECK_FALSE(mapper->CanUndo());
        CHECK(mapper->IsMapDirty(map));

        mapper->ShowMap(map);

        REQUIRE(mapper->CanUndo());
        REQUIRE(mapper->ExecuteUndo());

        CHECK(item_a->GetDir() == mdir {30});
        CHECK(item_b->GetDir() == mdir {90});
    }
}

static auto CountDistinctColors(const vector<PrimitivePoint>& points) -> size_t
{
    set<uint32_t> colors {};

    for (const auto& point : points) {
        colors.emplace(point.PointColor.underlying_value());
    }

    return colors.size();
}

static auto GetOverlayPercent(string_view label) -> int32_t
{
    return strex(label.substr(0, label.size() - 1)).to_int32();
}

static auto GetOverlayLocalToScreen(ptr<MapView> map, mpos hex, ipos32 local) -> ipos32
{
    ipos32 center {map->GetHexMapPos(hex) + ipos32 {GameSettings::MAP_HEX_WIDTH / 2, GameSettings::MAP_HEX_HEIGHT / 2}};

    return map->MapToScreenPos(center + local);
}

static auto ProjectOverlayGround(fpos32 ground, float32_t height) -> ipos32
{
    vec3 projected {GeometryHelper::ProjectWorldToMap(vec3 {ground.x, height, ground.y})};

    return ipos32 {iround<int32_t>(projected.x), iround<int32_t>(projected.y)};
}

static auto CountColoredVertices(const vector<PrimitivePoint>& points, ucolor color) -> size_t
{
    return numeric_cast<size_t>(std::ranges::count_if(points, [&](const PrimitivePoint& point) { return point.PointColor == color; }));
}

static auto GetOverlayHexCenter(ptr<MapView> map, mpos hex) -> ipos32
{
    ipos32 center {map->GetHexMapPos(hex) + ipos32 {GameSettings::MAP_HEX_WIDTH / 2, GameSettings::MAP_HEX_HEIGHT / 2}};

    return map->MapToScreenPos(center);
}

TEST_CASE("MapperGeometryOverlayBuildsLayers")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    // The bench at angle 0 spans its hex and the east neighbour; the corner item pokes outside the map
    string body {MakeItemBlock(10, GEOMETRY_BENCH, 8, 8, "Dir = 0") + MakeItemBlock(11, GEOMETRY_BENCH, 0, 0, "Dir = 0") + MakeItemBlock(12, TILE_A, 20, 20) + MakeItemBlock(13, GEOMETRY_BENCH, 16, 8, "Dir = 0") + MakeItemBlock(14, GEOMETRY_BENCH_TILE, 16, 16, "Dir = 0") + MakeItemBlock(15, GEOMETRY_BENCH_FLAT, 20, 12, "Dir = 0") + MakeItemBlock(16, GEOMETRY_BENCH, 12, 8, "Dir = 0\nElevation = 100")};
    auto map {mapper->LoadMapFromText("OverlayMap", "OverlayMap.fomap", MakeMapText(body))};
    REQUIRE(map);
    mapper->ShowMap(map);

    ptr<ItemHexView> bench {map->GetItem(ident_t {10}).as_ptr()};
    ptr<ItemHexView> corner {map->GetItem(ident_t {11}).as_ptr()};
    ptr<ItemHexView> plain {map->GetItem(ident_t {12}).as_ptr()};
    ptr<ItemHexView> overridden {map->GetItem(ident_t {13}).as_ptr()};
    ptr<ItemHexView> tile {map->GetItem(ident_t {14}).as_ptr()};
    ptr<ItemHexView> flat {map->GetItem(ident_t {15}).as_ptr()};
    ptr<ItemHexView> elevated {map->GetItem(ident_t {16}).as_ptr()};

    auto build {[&](ptr<ItemHexView> item, uint8_t layers) { return SpriteGeometryOverlay::Build(*mapper, *map, *item, layers); }};
    auto layer_bits {[](SpriteGeometryLayer layer) { return static_cast<uint8_t>(layer); }};

    auto strips {ItemFootprint::GetStrips(*mapper, bench->GetPicMap(), bench->GetHex(), bench->GetDir(), map->GetSize())};
    auto angle {ItemFootprint::GetAngle(*mapper, bench->GetPicMap(), bench->GetDir())};
    REQUIRE(strips.size() == 2);
    REQUIRE(angle);
    REQUIRE(SpriteGeometryHelper::GetWalkOrder(angle->MultihexLines, ipos32 {bench->GetHex()}).size() == 2);

    SECTION("TheBoxLayerDrawsTwelveEdgesAndTheFloor")
    {
        auto data {build(bench, layer_bits(SpriteGeometryLayer::Box))};

        // Twelve edges are the box colour, the base centre cross is two more lines of its own colour
        CHECK(CountColoredVertices(data.Lines, SpriteGeometryOverlay::BoxColor) == 24);
        CHECK(data.Lines.size() == 28);
        CHECK(data.Triangles.size() == 6);
        CHECK(data.Labels.empty());
        CHECK(CountDistinctColors(data.Lines) == 2);

        // The first edge starts at the first base corner of the box at this angle
        auto geometry {mapper->GetSpriteGeometry(bench->GetPicMap())};
        REQUIRE(geometry);
        vector<fpos32> base {SpriteGeometryHelper::GetBoxBasePolygon(geometry->Box, angle->Angle, angle->GroundShift)};
        CHECK(data.Lines.front().PointPos == GetOverlayLocalToScreen(map, bench->GetHex(), ProjectOverlayGround(base.front(), 0.0f)));

        // The base centre cross sits at the screen shift of the angle
        const PrimitivePoint& cross_left {data.Lines[data.Lines.size() - 4]};
        const PrimitivePoint& cross_right {data.Lines[data.Lines.size() - 3]};
        CHECK(cross_left.PointColor == SpriteGeometryOverlay::BaseCenterColor);
        CHECK((cross_left.PointPos.x + cross_right.PointPos.x) / 2 == GetOverlayLocalToScreen(map, bench->GetHex(), angle->ScreenShift).x);
        CHECK(cross_left.PointPos.y == GetOverlayLocalToScreen(map, bench->GetHex(), angle->ScreenShift).y);
    }

    SECTION("TheBoxStandsAtTheItemElevationLikeItsSprite")
    {
        REQUIRE(elevated->GetDrawElevation() == 100);
        REQUIRE(bench->IsMapSpriteValid());
        REQUIRE(elevated->IsMapSpriteValid());

        auto flat_box {build(bench, layer_bits(SpriteGeometryLayer::Box))};
        auto raised_box {build(elevated, layer_bits(SpriteGeometryLayer::Box))};
        REQUIRE(flat_box.Lines.size() == raised_box.Lines.size());

        // Positions relative to each own hex centre, so the two hexes can differ
        ipos32 flat_center {GetOverlayLocalToScreen(map, bench->GetHex(), ipos32 {})};
        ipos32 raised_center {GetOverlayLocalToScreen(map, elevated->GetHex(), ipos32 {})};
        int32_t box_shift {(raised_box.Lines.front().PointPos.y - raised_center.y) - (flat_box.Lines.front().PointPos.y - flat_center.y)};

        ipos32 flat_sprite_origin {bench->GetMapSprite()->GetDrawRect().x, bench->GetMapSprite()->GetDrawRect().y};
        ipos32 raised_sprite_origin {elevated->GetMapSprite()->GetDrawRect().x, elevated->GetMapSprite()->GetDrawRect().y};
        int32_t sprite_shift {(raised_sprite_origin.y - map->GetHexMapPos(elevated->GetHex()).y) - (flat_sprite_origin.y - map->GetHexMapPos(bench->GetHex()).y)};

        CHECK(box_shift < -50);
        CHECK(std::abs(box_shift - sprite_shift) <= 1);
    }

    SECTION("TheFootprintLayerLabelsOccupiedAndTouchedHexes")
    {
        auto data {build(bench, layer_bits(SpriteGeometryLayer::Footprint))};

        REQUIRE(data.Labels.size() > 2);
        CHECK(data.Triangles.empty());

        auto main_label {std::ranges::find_if(data.Labels, [&](const auto& label) { return label.first == GetOverlayHexCenter(map, bench->GetHex()); })};
        REQUIRE(main_label != data.Labels.end());
        CHECK(main_label->second.ends_with("%"));
        CHECK(GetOverlayPercent(main_label->second) >= 55);

        // The occupied east hex and at least one hex touched below the threshold are told apart by colour
        mpos east {StepMapperHex(map->GetSize(), bench->GetHex(), hdir::East)};
        auto east_label {std::ranges::find_if(data.Labels, [&](const auto& label) { return label.first == GetOverlayHexCenter(map, east); })};
        REQUIRE(east_label != data.Labels.end());
        CHECK(GetOverlayPercent(east_label->second) >= 55);

        for (const auto& label : data.Labels) {
            CHECK(label.second.ends_with("%"));
        }

        CHECK(CountDistinctColors(data.Lines) == 3);
    }

    SECTION("TheFootprintLayerShowsTheOverrideFootprintAsOccupied")
    {
        mpos west {StepMapperHex(map->GetSize(), overridden->GetHex(), hdir::West)};
        ipos32 raw_origin {overridden->GetHex()};
        ipos32 raw_west {west};
        overridden->SetMultihexLines(SpriteGeometryHelper::EncodeMultihexLines(vector<ipos32> {raw_origin, raw_west}, raw_origin));

        auto data {build(overridden, layer_bits(SpriteGeometryLayer::Footprint))};
        auto reference {build(bench, layer_bits(SpriteGeometryLayer::Footprint))};
        int32_t center_x {GetOverlayHexCenter(map, overridden->GetHex()).x};
        int32_t reference_center_x {GetOverlayHexCenter(map, bench->GetHex()).x};

        auto max_x_of {[](const vector<PrimitivePoint>& points, ucolor color) {
            int32_t max_x {std::numeric_limits<int32_t>::min()};

            for (const auto& point : points) {
                if (point.PointColor == color) {
                    max_x = std::max(max_x, point.PointPos.x);
                }
            }

            return max_x;
        }};

        // The override puts the occupied hex west of the main hex, and the box-claimed east hex is only touched
        REQUIRE(CountColoredVertices(data.Lines, SpriteGeometryOverlay::OccupiedHexColor) > 0);
        CHECK(max_x_of(data.Lines, SpriteGeometryOverlay::OccupiedHexColor) < center_x);
        CHECK(max_x_of(data.Lines, SpriteGeometryOverlay::TouchedHexColor) > center_x);

        // Without the override the same box claims the east hex
        CHECK(max_x_of(reference.Lines, SpriteGeometryOverlay::OccupiedHexColor) > reference_center_x);

        // Coverage stays the box coverage
        auto main_label {std::ranges::find_if(data.Labels, [&](const auto& label) { return label.first == GetOverlayHexCenter(map, overridden->GetHex()); })};
        REQUIRE(main_label != data.Labels.end());
        CHECK(GetOverlayPercent(main_label->second) >= 55);
    }

    SECTION("AnOccupiedHexTheBoxNeverTouchesIsLabelledZeroPercent")
    {
        // The override walks three hexes west of the origin, where the box projection reaches only part of the way
        vector<ipos32> chain {ipos32 {overridden->GetHex()}};

        for (int32_t i {0}; i < 3; i++) {
            ipos32 next {chain.back()};
            GeometryHelper::MoveHexByDirUnsafe(next, hdir::West);
            chain.emplace_back(next);
        }

        overridden->SetMultihexLines(SpriteGeometryHelper::EncodeMultihexLines(chain, chain.front()));

        auto data {build(overridden, layer_bits(SpriteGeometryLayer::Footprint))};
        mpos far_west {StepMapperHex(map->GetSize(), overridden->GetHex(), hdir::West, 3)};
        auto far_label {std::ranges::find_if(data.Labels, [&](const auto& label) { return label.first == GetOverlayHexCenter(map, far_west); })};

        REQUIRE(far_label != data.Labels.end());
        CHECK(far_label->second == "0%");

        for (const auto& label : data.Labels) {
            CHECK(label.second != "<1%");
        }
    }

    SECTION("AHexOutsideTheMapHasItsOwnColour")
    {
        auto inside {build(bench, layer_bits(SpriteGeometryLayer::Footprint))};
        auto outside {build(corner, layer_bits(SpriteGeometryLayer::Footprint))};

        set<uint32_t> inside_colors {};
        set<uint32_t> outside_colors {};

        for (const auto& point : inside.Lines) {
            inside_colors.emplace(point.PointColor.underlying_value());
        }

        for (const auto& point : outside.Lines) {
            outside_colors.emplace(point.PointColor.underlying_value());
        }

        // The colour of the outside hexes is the one the interior item never uses
        CHECK(std::ranges::any_of(outside_colors, [&](uint32_t color) { return !inside_colors.contains(color); }));
        CHECK(outside.Labels.size() > 2);
    }

    SECTION("TheStripLayerDrawsCutsAndHexLinks")
    {
        auto data {build(bench, layer_bits(SpriteGeometryLayer::Strips))};

        // One vertical line per cut and one link per strip, two vertices each
        CHECK(data.Lines.size() == 2 * ((strips.size() - 1) + strips.size()));
        CHECK(data.Labels.size() == strips.size());
        CHECK(data.Triangles.empty());

        // The cut stands at the strip boundary in map pixels from the main hex centre
        int32_t cut_x {GetOverlayLocalToScreen(map, bench->GetHex(), ipos32 {strips.front().Right, 0}).x};
        bool has_cut {false};

        for (size_t i {0}; i + 1 < data.Lines.size(); i += 2) {
            // A link can run straight down too, so the cut is the vertical line standing at the boundary
            if (data.Lines[i].PointPos.x == cut_x && data.Lines[i + 1].PointPos.x == cut_x && data.Lines[i].PointPos.y != data.Lines[i + 1].PointPos.y) {
                has_cut = true;
            }
        }

        CHECK(has_cut);

        for (const auto& label : data.Labels) {
            CHECK_FALSE(label.second.empty());
        }
    }

    SECTION("StripLabelsFollowTheDrawOrderOfTheirHexes")
    {
        // Angle 60 spans the origin and its south-east neighbour, which is drawn later
        bench->SetDir(mdir {60});

        auto data {build(bench, layer_bits(SpriteGeometryLayer::Strips))};

        REQUIRE(data.Labels.size() == 2);
        set<string> texts {};

        for (const auto& label : data.Labels) {
            texts.emplace(label.second);
        }

        CHECK(texts == set<string> {"#0", "#1"});

        // The strip linked to the south-east hex is drawn last
        mpos south_east {StepMapperHex(map->GetSize(), bench->GetHex(), hdir::SouthEast)};
        ipos32 south_east_center {GetOverlayHexCenter(map, south_east)};
        optional<ipos32> link_start {};

        for (size_t i {0}; i + 1 < data.Lines.size(); i += 2) {
            if (data.Lines[i + 1].PointPos == south_east_center) {
                link_start = data.Lines[i].PointPos;
            }
        }

        REQUIRE(link_start.has_value());
        auto south_east_label {std::ranges::find_if(data.Labels, [&](const auto& label) { return label.first == link_start.value(); })};
        REQUIRE(south_east_label != data.Labels.end());
        CHECK(south_east_label->second == "#1");
    }

    SECTION("OnlyStandingItemsAreCutIntoStrips")
    {
        REQUIRE_FALSE(bench->GetStrips(bench->GetHex()).empty());
        REQUIRE(tile->GetIsTile());
        REQUIRE(flat->GetDrawFlatten());

        for (ptr<ItemHexView> whole_item : {tile, flat}) {
            CHECK(whole_item->GetStrips(whole_item->GetHex()).empty());

            auto data {build(whole_item, layer_bits(SpriteGeometryLayer::Strips))};

            CHECK(data.Lines.empty());
            CHECK(data.Labels.empty());

            // The other layers still describe the box and the footprint
            CHECK(build(whole_item, layer_bits(SpriteGeometryLayer::Box)).Lines.size() == 28);
            CHECK_FALSE(build(whole_item, layer_bits(SpriteGeometryLayer::Footprint)).Labels.empty());
        }
    }

    SECTION("AnglePreviewCutsOnlyStandingItems")
    {
        hstring tile_proto {mapper->Hashes.to_hashed_string(GEOMETRY_BENCH_TILE)};
        hstring flat_proto {mapper->Hashes.to_hashed_string(GEOMETRY_BENCH_FLAT)};

        // The previews of all three share one picture, and only the standing item is drawn in strips
        auto standing_proto {mapper->GetProtoItem(bench->GetProtoId())};
        REQUIRE(standing_proto);

        auto standing_data {SpriteGeometryOverlay::BuildAngle(*mapper, *standing_proto, mdir {0}, layer_bits(SpriteGeometryLayer::Strips))};
        CHECK_FALSE(standing_data.Lines.empty());
        CHECK(standing_data.Labels.size() == strips.size());

        for (hstring proto_id : {tile_proto, flat_proto}) {
            auto proto {mapper->GetProtoItem(proto_id)};
            REQUIRE(proto);
            REQUIRE(proto->GetPicMap() == bench->GetPicMap());

            auto data {SpriteGeometryOverlay::BuildAngle(*mapper, *proto, mdir {0}, layer_bits(SpriteGeometryLayer::Strips))};

            CHECK(data.Lines.empty());
            CHECK(data.Labels.empty());
        }
    }

    SECTION("NoLayersBuildNothing")
    {
        for (uint8_t layers : {uint8_t {0}, layer_bits(SpriteGeometryLayer::ExplodedStrips)}) {
            auto data {build(bench, layers)};

            CHECK(data.Lines.empty());
            CHECK(data.Triangles.empty());
            CHECK(data.Labels.empty());
        }
    }

    SECTION("AnItemWithoutGeometryBuildsNothing")
    {
        auto data {build(plain, 0xFF)};

        CHECK(data.Lines.empty());
        CHECK(data.Triangles.empty());
        CHECK(data.Labels.empty());
    }

    SECTION("BuildingIsRepeatable")
    {
        auto first {build(bench, 0xFF)};
        auto second {build(bench, 0xFF)};

        REQUIRE(first.Lines.size() == second.Lines.size());
        REQUIRE(first.Triangles.size() == second.Triangles.size());
        REQUIRE(first.Labels == second.Labels);

        for (size_t i {0}; i < first.Lines.size(); i++) {
            CHECK(first.Lines[i].PointPos == second.Lines[i].PointPos);
            CHECK(first.Lines[i].PointColor == second.Lines[i].PointColor);
        }
    }

    SECTION("AnglePreviewUsesTheSameLayersWithoutAMap")
    {
        auto bench_proto {mapper->GetProtoItem(bench->GetProtoId())};
        auto plain_proto {mapper->GetProtoItem(plain->GetProtoId())};
        REQUIRE(bench_proto);
        REQUIRE(plain_proto);

        auto data {SpriteGeometryOverlay::BuildAngle(*mapper, *bench_proto, mdir {0}, 0xFF)};

        CHECK(data.Lines.size() >= 24);
        CHECK(data.Triangles.size() == 6);
        CHECK(data.Labels.size() > 2);
        CHECK(SpriteGeometryOverlay::BuildAngle(*mapper, *plain_proto, mdir {0}, 0xFF).Lines.empty());
        CHECK(SpriteGeometryOverlay::BuildAngle(*mapper, *bench_proto, mdir {0}, 0).Lines.empty());
    }
}

TEST_CASE("MapperExplodedStripsAreDrawnShiftedByTheirIndex")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    mpos origin {10, 10};
    auto map {mapper->LoadMapFromText("ExplodedMap", "ExplodedMap.fomap", MakeMapText(MakeItemBlock(10, GEOMETRY_BENCH, origin.x, origin.y, "Dir = 0")))};
    REQUIRE(map);
    mapper->ShowMap(map);
    map->InstantScrollTo(origin);

    SetupMapperImGui();
    auto destroy_context {scope_exit([]() noexcept { DestroyMapperImGui(); })};

    mapper->InterfaceHidden = true;
    map->RebuildMap();

    ptr<ItemHexView> bench {map->GetItem(ident_t {10}).as_ptr()};
    auto strips {ItemFootprint::GetStrips(*mapper, bench->GetPicMap(), bench->GetHex(), bench->GetDir(), map->GetSize())};
    REQUIRE(strips.size() == 2);

    // The recording effect catches every quad of the item sprite, the strips of the map and the exploded copies alike
    ClientEngineTests::RecordingQuadEffect effect {};
    REQUIRE(bench->GetSprite());
    bench->GetSprite()->SetDrawEffect(make_nptr(&effect));
    bench->SetDrawEffect(make_nptr(&effect));
    auto reset_effect {scope_exit([&]() noexcept {
        bench->SetDrawEffect(nullptr);
        bench->GetSprite()->SetDrawEffect(nullptr);
    })};

    auto draw_quads {[&](uint8_t layers) {
        mapper->GeometryLayers = layers;
        effect.Draws.clear();

        ImGui::NewFrame();
        REQUIRE_NOTHROW(mapper->MapperMainLoop());
        ImGui::EndFrame();

        vector<frect32> quads {};

        for (const auto& draw : effect.Draws) {
            for (size_t vertex {0}; vertex + 3 < draw.Vertices.size(); vertex += 4) {
                const Vertex2D& top_left {draw.Vertices[vertex + 1]};
                const Vertex2D& bottom_right {draw.Vertices[vertex + 3]};
                quads.emplace_back(top_left.PosX, top_left.PosY, bottom_right.PosX - top_left.PosX, bottom_right.PosY - top_left.PosY);
            }
        }

        return quads;
    }};

    auto count_quads {[](const vector<frect32>& quads, frect32 quad) {
        return std::ranges::count_if(quads, [&](const frect32& other) { //
            return std::abs(other.x - quad.x) < 0.01f && std::abs(other.y - quad.y) < 0.01f && std::abs(other.width - quad.width) < 0.01f && std::abs(other.height - quad.height) < 0.01f;
        });
    }};

    mapper->SelectAdd(bench);
    auto plain_quads {draw_quads(0)};
    REQUIRE(bench->IsMapSpriteValid());
    REQUIRE_FALSE(plain_quads.empty());

    auto exploded_quads {draw_quads(static_cast<uint8_t>(SpriteGeometryLayer::ExplodedStrips))};

    // One extra quad per strip, each cut from the sprite rectangle and shifted right by eight pixels per index
    CHECK(exploded_quads.size() == plain_quads.size() + strips.size());

    irect32 rect {bench->GetMapSprite()->GetDrawRect()};
    int32_t center_x {map->GetHexMapPos(bench->GetHex()).x + GameSettings::MAP_HEX_WIDTH / 2};
    float32_t zoom {map->GetSpritesZoom()};

    for (size_t i {0}; i < strips.size(); i++) {
        int32_t left {strips[i].Left == std::numeric_limits<int32_t>::min() ? rect.x : std::max(rect.x, center_x + strips[i].Left)};
        int32_t right {strips[i].Right == std::numeric_limits<int32_t>::max() ? rect.x + rect.width : std::min(rect.x + rect.width, center_x + strips[i].Right)};
        ipos32 screen_pos {map->MapToScreenPos(ipos32 {left, rect.y})};
        frect32 expected {numeric_cast<float32_t>(screen_pos.x + numeric_cast<int32_t>(i) * 8), numeric_cast<float32_t>(screen_pos.y), numeric_cast<float32_t>(right - left) * zoom, numeric_cast<float32_t>(rect.height) * zoom};

        INFO("strip " << i);
        REQUIRE(right > left);
        CHECK(count_quads(exploded_quads, expected) == count_quads(plain_quads, expected) + 1);
    }

    // The second strip stands eight pixels right of where its own region would sit on the map
    frect32 unshifted_second {};
    {
        int32_t left {std::max(rect.x, center_x + strips[1].Left)};
        int32_t right {rect.x + rect.width};
        ipos32 screen_pos {map->MapToScreenPos(ipos32 {left, rect.y})};
        unshifted_second = frect32 {numeric_cast<float32_t>(screen_pos.x), numeric_cast<float32_t>(screen_pos.y), numeric_cast<float32_t>(right - left) * zoom, numeric_cast<float32_t>(rect.height) * zoom};
    }

    CHECK(count_quads(exploded_quads, unshifted_second) == count_quads(plain_quads, unshifted_second));
}

TEST_CASE("MapperGeometryOverlayHonoursBoxYaw")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    string body {MakeItemBlock(10, GEOMETRY_YAWED, 8, 8, "Dir = 0")};
    auto map {mapper->LoadMapFromText("YawMap", "YawMap.fomap", MakeMapText(body))};
    REQUIRE(map);
    mapper->ShowMap(map);

    ptr<ItemHexView> yawed {map->GetItem(ident_t {10}).as_ptr()};
    auto geometry {mapper->GetSpriteGeometry(yawed->GetPicMap())};
    auto angle {ItemFootprint::GetAngle(*mapper, yawed->GetPicMap(), yawed->GetDir())};
    REQUIRE(geometry);
    REQUIRE(angle);
    REQUIRE(geometry->Box.Yaw == 40.0f);
    REQUIRE(angle->Angle == 0);

    SpriteGeometryBox plain_box {.Width = geometry->Box.Width, .Depth = geometry->Box.Depth, .Height = geometry->Box.Height};

    SECTION("TheBoxLayerDrawsTheBaseTurnedByTheYaw")
    {
        auto data {SpriteGeometryOverlay::Build(*mapper, *map, *yawed, static_cast<uint8_t>(SpriteGeometryLayer::Box))};
        REQUIRE(data.Lines.size() >= 2);

        vector<fpos32> turned {SpriteGeometryHelper::GetBoxBasePolygon(plain_box, 40, angle->GroundShift)};
        vector<fpos32> unturned {SpriteGeometryHelper::GetBoxBasePolygon(plain_box, 0, angle->GroundShift)};
        ipos32 first_corner {GetOverlayLocalToScreen(map, yawed->GetHex(), ProjectOverlayGround(turned.front(), 0.0f))};
        ipos32 unturned_corner {GetOverlayLocalToScreen(map, yawed->GetHex(), ProjectOverlayGround(unturned.front(), 0.0f))};

        CHECK(data.Lines.front().PointPos == first_corner);
        CHECK(data.Lines.front().PointPos != unturned_corner);

        // The second vertex of the first edge is the next corner of the turned base
        CHECK(data.Lines[1].PointPos == GetOverlayLocalToScreen(map, yawed->GetHex(), ProjectOverlayGround(turned[1], 0.0f)));
    }

    SECTION("TheFootprintLayerLabelsTheCoverageOfTheTurnedBase")
    {
        ipos32 origin_raw {yawed->GetHex()};
        fpos32 origin_ground {SpriteGeometryHelper::GetHexGroundPos(origin_raw)};
        fpos32 base_shift {angle->GroundShift.x + origin_ground.x, angle->GroundShift.y + origin_ground.y};
        vector<fpos32> turned {SpriteGeometryHelper::GetBoxBasePolygon(plain_box, 40, base_shift)};
        vector<fpos32> unturned {SpriteGeometryHelper::GetBoxBasePolygon(plain_box, 0, base_shift)};

        // The hex around the main one whose coverage the yaw changes the most tells the turned base from the unturned one
        mpos probe_hex {yawed->GetHex()};
        int32_t probe_turned {};
        int32_t probe_unturned {};

        for (int32_t dir {0}; dir < GameSettings::MAP_DIR_COUNT; dir++) {
            mpos hex {StepMapperHex(map->GetSize(), yawed->GetHex(), hdir(dir))};
            int32_t turned_percent {iround<int32_t>(SpriteGeometryHelper::GetCellCoverage(turned, ipos32(hex)) * 100.0f)};
            int32_t unturned_percent {iround<int32_t>(SpriteGeometryHelper::GetCellCoverage(unturned, ipos32(hex)) * 100.0f)};

            if (turned_percent >= 5 && std::abs(turned_percent - unturned_percent) > std::abs(probe_turned - probe_unturned)) {
                probe_hex = hex;
                probe_turned = turned_percent;
                probe_unturned = unturned_percent;
            }
        }

        REQUIRE(probe_hex != yawed->GetHex());
        REQUIRE(std::abs(probe_turned - probe_unturned) > 1);

        auto data {SpriteGeometryOverlay::Build(*mapper, *map, *yawed, static_cast<uint8_t>(SpriteGeometryLayer::Footprint))};
        auto main_label {std::ranges::find_if(data.Labels, [&](const auto& label) { return label.first == GetOverlayHexCenter(map, yawed->GetHex()); })};
        auto probe_label {std::ranges::find_if(data.Labels, [&](const auto& label) { return label.first == GetOverlayHexCenter(map, probe_hex); })};
        int32_t main_percent {iround<int32_t>(SpriteGeometryHelper::GetCellCoverage(turned, origin_raw) * 100.0f)};

        REQUIRE(main_label != data.Labels.end());
        REQUIRE(probe_label != data.Labels.end());
        CHECK(std::abs(GetOverlayPercent(main_label->second) - main_percent) <= 1);
        CHECK(std::abs(GetOverlayPercent(probe_label->second) - probe_turned) <= 1);
        CHECK(std::abs(GetOverlayPercent(probe_label->second) - probe_unturned) > 1);
    }

    SECTION("TheSpriteWidthLimitFollowsTheTurnedProjection")
    {
        // The sprite is 98 pixels wide: past the allowance of the unturned box and within the allowance of the turned one
        vector<fpos32> unturned {SpriteGeometryHelper::GetBoxBasePolygon(plain_box, 0, angle->GroundShift)};
        float32_t unturned_limit {std::abs(unturned.front().x) * 1.5f};
        REQUIRE(49.0f > unturned_limit);

        auto warnings {SpriteGeometryOverlay::GetWarnings(*mapper, *yawed)};
        CHECK(std::ranges::none_of(warnings, [](const string& warning) { return warning.contains("horizontally"); }));
    }
}

TEST_CASE("MapperGeometryLayerFlagsToggleIndependently")
{
    uint8_t layers {};

    layers = SpriteGeometryOverlay::SetLayerEnabled(layers, SpriteGeometryLayer::Footprint, true);
    layers = SpriteGeometryOverlay::SetLayerEnabled(layers, SpriteGeometryLayer::Strips, true);

    CHECK(SpriteGeometryOverlay::IsLayerEnabled(layers, SpriteGeometryLayer::Footprint));
    CHECK(SpriteGeometryOverlay::IsLayerEnabled(layers, SpriteGeometryLayer::Strips));
    CHECK_FALSE(SpriteGeometryOverlay::IsLayerEnabled(layers, SpriteGeometryLayer::Box));
    CHECK_FALSE(SpriteGeometryOverlay::IsLayerEnabled(layers, SpriteGeometryLayer::ExplodedStrips));

    layers = SpriteGeometryOverlay::SetLayerEnabled(layers, SpriteGeometryLayer::Footprint, false);

    CHECK_FALSE(SpriteGeometryOverlay::IsLayerEnabled(layers, SpriteGeometryLayer::Footprint));
    CHECK(SpriteGeometryOverlay::IsLayerEnabled(layers, SpriteGeometryLayer::Strips));
}

TEST_CASE("MapperGeometryWarnings")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    string body {MakeItemBlock(10, GEOMETRY_BENCH, 8, 8, "Dir = 0") + MakeItemBlock(11, GEOMETRY_BENCH, 12, 8, "Dir = 0") + MakeItemBlock(12, GEOMETRY_OVERSIZED, 16, 8, "Dir = 30") + MakeItemBlock(13, TILE_A, 20, 8) + MakeItemBlock(14, GEOMETRY_BENCH, 24, 8, "Dir = 0\nElevation = 100")};
    auto map {mapper->LoadMapFromText("WarningMap", "WarningMap.fomap", MakeMapText(body))};
    REQUIRE(map);
    mapper->ShowMap(map);

    ptr<ItemHexView> bench {map->GetItem(ident_t {10}).as_ptr()};
    ptr<ItemHexView> overridden {map->GetItem(ident_t {11}).as_ptr()};
    ptr<ItemHexView> oversized {map->GetItem(ident_t {12}).as_ptr()};
    ptr<ItemHexView> plain {map->GetItem(ident_t {13}).as_ptr()};
    ptr<ItemHexView> elevated {map->GetItem(ident_t {14}).as_ptr()};

    SECTION("ANormalItemHasNoWarnings")
    {
        CHECK(SpriteGeometryOverlay::GetWarnings(*mapper, *bench).empty());
    }

    SECTION("AnElevatedItemRaisesItsSpriteAndBoxTogether")
    {
        REQUIRE(elevated->GetDrawElevation() == 100);
        REQUIRE(bench->IsMapSpriteValid());
        REQUIRE(elevated->IsMapSpriteValid());

        // The premise: against the item standing on the ground, both the sprite and the box really moved up, by the same amount
        uint8_t box_layer {static_cast<uint8_t>(SpriteGeometryLayer::Box)};
        auto flat_box {SpriteGeometryOverlay::Build(*mapper, *map, *bench, box_layer)};
        auto raised_box {SpriteGeometryOverlay::Build(*mapper, *map, *elevated, box_layer)};
        REQUIRE(flat_box.Lines.size() == raised_box.Lines.size());

        auto lowest_y {[](const vector<PrimitivePoint>& lines) {
            int32_t result {std::numeric_limits<int32_t>::min()};

            for (const auto& point : lines) {
                result = std::max(result, point.PointPos.y);
            }

            return result;
        }};

        int32_t box_shift {(lowest_y(raised_box.Lines) - GetOverlayHexCenter(map, elevated->GetHex()).y) - (lowest_y(flat_box.Lines) - GetOverlayHexCenter(map, bench->GetHex()).y)};
        int32_t sprite_shift {(elevated->GetMapSprite()->GetDrawRect().y - map->GetHexMapPos(elevated->GetHex()).y) - (bench->GetMapSprite()->GetDrawRect().y - map->GetHexMapPos(bench->GetHex()).y)};

        CHECK(box_shift < -50);
        CHECK(sprite_shift < -50);
        CHECK(std::abs(box_shift - sprite_shift) <= 1);

        CHECK(SpriteGeometryOverlay::GetWarnings(*mapper, *elevated).empty());
    }

    SECTION("AnItemWithoutGeometryHasNoWarnings")
    {
        CHECK(SpriteGeometryOverlay::GetWarnings(*mapper, *plain).empty());
    }

    SECTION("AMultihexLinesOverrideWarns")
    {
        ipos32 raw_origin {overridden->GetHex()};
        ipos32 east {raw_origin};
        GeometryHelper::MoveHexByDirUnsafe(east, hdir::East);
        overridden->SetMultihexLines(SpriteGeometryHelper::EncodeMultihexLines(vector<ipos32> {raw_origin, east}, raw_origin));

        auto warnings {SpriteGeometryOverlay::GetWarnings(*mapper, *overridden)};

        REQUIRE(warnings.size() == 1);
        CHECK(warnings.front().find("MultihexLines") != string::npos);
        CHECK(SpriteGeometryOverlay::GetWarnings(*mapper, *bench).empty());
    }

    SECTION("ASpriteFarWiderThanTheBoxProjectionWarns")
    {
        auto warnings {SpriteGeometryOverlay::GetWarnings(*mapper, *oversized)};

        REQUIRE_FALSE(warnings.empty());
        CHECK(std::ranges::any_of(warnings, [](const string& warning) { return warning.find("horizontally") != string::npos; }));
    }
}

TEST_CASE("MapperGeometryInfoRowsDescribeTheResolvedAngle")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    // Dir 100 is not an authored angle and resolves to the nearest one, 90
    string body {MakeItemBlock(10, GEOMETRY_A, 5, 5, "Dir = 100") + MakeItemBlock(11, TILE_A, 9, 9)};
    auto map {mapper->LoadMapFromText("InfoMap", "InfoMap.fomap", MakeMapText(body))};
    REQUIRE(map);
    mapper->ShowMap(map);

    ptr<ItemHexView> item {map->GetItem(ident_t {10}).as_ptr()};
    ptr<ItemHexView> plain {map->GetItem(ident_t {11}).as_ptr()};

    auto find_row {[](const vector<pair<string, string>>& rows, string_view label) -> string {
        for (const auto& [row_label, row_value] : rows) {
            if (row_label == label) {
                return row_value;
            }
        }

        return "<missing>";
    }};

    auto rows {SpriteGeometryOverlay::GetInfoRows(*mapper, *item)};

    CHECK(find_row(rows, "Angles") == "30, 90, 150");
    CHECK(find_row(rows, "Set angle") == "100");
    CHECK(find_row(rows, "Effective angle") == "90");
    CHECK(find_row(rows, "Footprint source") == "Box");
    CHECK(find_row(rows, "Shift").find("ground") != string::npos);
    CHECK(find_row(rows, "Shift").find("screen (5, 3)") != string::npos);
    CHECK(SpriteGeometryOverlay::GetInfoRows(*mapper, *plain).empty());

    item->SetMultihexLines(vector<uint8_t> {1, 2, 3});

    CHECK(find_row(SpriteGeometryOverlay::GetInfoRows(*mapper, *item), "Footprint source") == "Manual MultihexLines");

    // Only a turned box reports its yaw
    CHECK(find_row(rows, "Box yaw") == "<missing>");

    string yawed_body {MakeItemBlock(10, GEOMETRY_YAWED, 5, 5, "Dir = 0")};
    auto yawed_map {mapper->LoadMapFromText("InfoYawMap", "InfoYawMap.fomap", MakeMapText(yawed_body))};
    REQUIRE(yawed_map);
    mapper->ShowMap(yawed_map);

    ptr<ItemHexView> yawed {yawed_map->GetItem(ident_t {10}).as_ptr()};

    CHECK(find_row(SpriteGeometryOverlay::GetInfoRows(*mapper, *yawed), "Box yaw") == "40.0");
}

static auto IsSameOverlay(const SpriteGeometryOverlayData& left, const SpriteGeometryOverlayData& right) -> bool
{
    auto same_points {[](const vector<PrimitivePoint>& points_a, const vector<PrimitivePoint>& points_b) { return std::ranges::equal(points_a, points_b, [](const PrimitivePoint& a, const PrimitivePoint& b) { return a.PointPos == b.PointPos && a.PointColor == b.PointColor; }); }};

    return same_points(left.Lines, right.Lines) && same_points(left.Triangles, right.Triangles) && left.Labels == right.Labels;
}

static auto IsSameAngle(const SpriteGeometryAngle& left, const SpriteGeometryAngle& right) -> bool
{
    return left.Angle == right.Angle && left.GroundShift == right.GroundShift && left.ScreenShift == right.ScreenShift && left.MultihexLines == right.MultihexLines && left.StripCuts == right.StripCuts && left.StripHexes == right.StripHexes;
}

static auto GetOverlayMinX(const vector<PrimitivePoint>& points, ucolor color) -> int32_t
{
    int32_t result {std::numeric_limits<int32_t>::max()};

    for (const auto& point : points) {
        if (point.PointColor == color) {
            result = std::min(result, point.PointPos.x);
        }
    }

    return result;
}

static auto GetOverlayMaxX(const vector<PrimitivePoint>& points, ucolor color) -> int32_t
{
    int32_t result {std::numeric_limits<int32_t>::min()};

    for (const auto& point : points) {
        if (point.PointColor == color) {
            result = std::max(result, point.PointPos.x);
        }
    }

    return result;
}

static auto FindInfoRow(const vector<pair<string, string>>& rows, string_view label) -> string
{
    for (const auto& [row_label, row_value] : rows) {
        if (row_label == label) {
            return row_value;
        }
    }

    return "<missing>";
}

TEST_CASE("SpriteGeometryOverlayBuildPictureRecomputesLikeTheBaker")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    hstring bench_pic {mapper->Hashes.to_hashed_string(BakerTests::STRIP_SPRITE_PATH)};
    hstring wide_pic {mapper->Hashes.to_hashed_string(BakerTests::WIDE_STRIP_SPRITE_PATH)};
    auto bench_geometry {mapper->GetSpriteGeometry(bench_pic)};
    auto wide_geometry {mapper->GetSpriteGeometry(wide_pic)};
    REQUIRE(bench_geometry);
    REQUIRE(wide_geometry);
    REQUIRE(bench_geometry->Angles.size() == 2);

    uint8_t all_layers {0xFF};

    SECTION("WithoutOverridesTheBakedAngleIsBuilt")
    {
        auto bench_proto {mapper->GetProtoItem(mapper->Hashes.to_hashed_string(GEOMETRY_BENCH))};
        REQUIRE(bench_proto);

        for (size_t index {0}; index < bench_geometry->Angles.size(); index++) {
            auto picture_data {SpriteGeometryOverlay::BuildPicture(*mapper, bench_pic, index, std::nullopt, std::nullopt, all_layers)};
            auto angle_data {SpriteGeometryOverlay::BuildAngle(*mapper, *bench_proto, mdir {numeric_cast<int32_t>(bench_geometry->Angles[index].Angle)}, all_layers)};

            REQUIRE_FALSE(picture_data.Lines.empty());
            CHECK(IsSameOverlay(picture_data, angle_data));
        }
    }

    SECTION("TheBakedBoxAndCoverageRecomputeTheBakedAngles")
    {
        for (size_t index {0}; index < bench_geometry->Angles.size(); index++) {
            auto baked {SpriteGeometryOverlay::BuildPicture(*mapper, bench_pic, index, std::nullopt, std::nullopt, all_layers)};

            CHECK(IsSameOverlay(baked, SpriteGeometryOverlay::BuildPicture(*mapper, bench_pic, index, bench_geometry->Box, std::nullopt, all_layers)));
            CHECK(IsSameOverlay(baked, SpriteGeometryOverlay::BuildPicture(*mapper, bench_pic, index, std::nullopt, bench_geometry->FootprintCoverage, all_layers)));
            CHECK(IsSameOverlay(baked, SpriteGeometryOverlay::BuildPicture(*mapper, bench_pic, index, bench_geometry->Box, bench_geometry->FootprintCoverage, all_layers)));
        }

        auto resolved {SpriteGeometryOverlay::ResolvePicture(*mapper, bench_pic, bench_geometry->Box, bench_geometry->FootprintCoverage)};
        REQUIRE(resolved.has_value());
        REQUIRE(resolved->Angles.size() == bench_geometry->Angles.size());
        CHECK(resolved->FootprintCoverage == bench_geometry->FootprintCoverage);

        for (size_t index {0}; index < resolved->Angles.size(); index++) {
            CHECK(IsSameAngle(resolved->Angles[index], bench_geometry->Angles[index]));
        }
    }

    SECTION("ABoxOverrideBuildsTheGeometryTheBakerWouldBakeForIt")
    {
        // The two-hex picture under the box of the three-hex picture is the three-hex picture
        auto widened {SpriteGeometryOverlay::BuildPicture(*mapper, bench_pic, 0, wide_geometry->Box, std::nullopt, all_layers)};
        auto reference {SpriteGeometryOverlay::BuildPicture(*mapper, wide_pic, 0, std::nullopt, std::nullopt, all_layers)};
        auto baked {SpriteGeometryOverlay::BuildPicture(*mapper, bench_pic, 0, std::nullopt, std::nullopt, all_layers)};

        CHECK(IsSameOverlay(widened, reference));
        CHECK_FALSE(IsSameOverlay(widened, baked));

        uint8_t strips_layer {static_cast<uint8_t>(SpriteGeometryLayer::Strips)};
        CHECK(SpriteGeometryOverlay::BuildPicture(*mapper, bench_pic, 0, std::nullopt, std::nullopt, strips_layer).Labels.size() == 2);
        CHECK(SpriteGeometryOverlay::BuildPicture(*mapper, bench_pic, 0, wide_geometry->Box, std::nullopt, strips_layer).Labels.size() == 3);

        auto resolved {SpriteGeometryOverlay::ResolvePicture(*mapper, bench_pic, wide_geometry->Box, std::nullopt)};
        REQUIRE(resolved.has_value());
        CHECK(resolved->Box.Width == wide_geometry->Box.Width);
        CHECK(IsSameAngle(resolved->Angles[0], wide_geometry->Angles[0]));
        CHECK(resolved->Angles[0].Angle == bench_geometry->Angles[0].Angle);
        CHECK(resolved->Angles[1].Angle == bench_geometry->Angles[1].Angle);
    }

    SECTION("TheCoverageThresholdMovesTheClaimedHexes")
    {
        auto claimed_hexes {[&](int32_t coverage) {
            auto resolved {SpriteGeometryOverlay::ResolvePicture(*mapper, wide_pic, std::nullopt, coverage)};
            REQUIRE(resolved.has_value());
            CHECK(resolved->FootprintCoverage == coverage);

            return SpriteGeometryHelper::GetWalkOrder(resolved->Angles[0].MultihexLines, ipos32 {}).size();
        }};

        size_t strict {claimed_hexes(95)};
        size_t baked {claimed_hexes(wide_geometry->FootprintCoverage)};
        size_t loose {claimed_hexes(5)};

        CHECK(strict < baked);
        CHECK(baked <= loose);
        CHECK(strict < loose);

        // The footprint layer outlines every hex the lower threshold claims
        uint8_t footprint_layer {static_cast<uint8_t>(SpriteGeometryLayer::Footprint)};
        auto strict_data {SpriteGeometryOverlay::BuildPicture(*mapper, wide_pic, 0, std::nullopt, 95, footprint_layer)};
        auto loose_data {SpriteGeometryOverlay::BuildPicture(*mapper, wide_pic, 0, std::nullopt, 5, footprint_layer)};

        CHECK(CountColoredVertices(strict_data.Lines, SpriteGeometryOverlay::OccupiedHexColor) < CountColoredVertices(loose_data.Lines, SpriteGeometryOverlay::OccupiedHexColor));
    }

    SECTION("AMissingPictureAndInvalidArgumentsAreHandledAtTheirOwner")
    {
        hstring missing {mapper->Hashes.to_hashed_string("gfx/missing.fofrm")};

        CHECK(SpriteGeometryOverlay::BuildPicture(*mapper, missing, 0, std::nullopt, std::nullopt, all_layers).Lines.empty());
        CHECK_FALSE(SpriteGeometryOverlay::ResolvePicture(*mapper, missing, std::nullopt, std::nullopt).has_value());
        CHECK_THROWS(SpriteGeometryOverlay::BuildPicture(*mapper, bench_pic, bench_geometry->Angles.size(), std::nullopt, std::nullopt, all_layers));
        CHECK_THROWS(SpriteGeometryOverlay::BuildPicture(*mapper, bench_pic, 0, SpriteGeometryBox {.Width = 0.0f, .Depth = 10.0f, .Height = 10.0f}, std::nullopt, all_layers));
        CHECK_THROWS(SpriteGeometryOverlay::BuildPicture(*mapper, bench_pic, 0, std::nullopt, 0, all_layers));
    }
}

TEST_CASE("SpriteGeometryOverlayBuildProtoAppliesThePrototypeRules")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    string body {MakeItemBlock(10, GEOMETRY_BENCH, 8, 8, "Dir = 0") + MakeItemBlock(11, GEOMETRY_BENCH, 16, 8, "Dir = 0") + MakeItemBlock(12, TILE_A, 20, 20)};
    auto map {mapper->LoadMapFromText("ProtoOverlayMap", "ProtoOverlayMap.fomap", MakeMapText(body))};
    REQUIRE(map);
    mapper->ShowMap(map);

    ptr<ItemHexView> bench {map->GetItem(ident_t {10}).as_ptr()};
    ptr<ItemHexView> overridden {map->GetItem(ident_t {11}).as_ptr()};
    ptr<ItemHexView> plain {map->GetItem(ident_t {12}).as_ptr()};

    auto bench_proto {mapper->GetProtoItem(bench->GetProtoId())};
    auto tile_proto {mapper->GetProtoItem(mapper->Hashes.to_hashed_string(GEOMETRY_BENCH_TILE))};
    auto flat_proto {mapper->GetProtoItem(mapper->Hashes.to_hashed_string(GEOMETRY_BENCH_FLAT))};
    REQUIRE(bench_proto);
    REQUIRE(tile_proto);
    REQUIRE(flat_proto);

    uint8_t all_layers {0xFF};
    uint8_t footprint_layer {static_cast<uint8_t>(SpriteGeometryLayer::Footprint)};
    uint8_t strips_layer {static_cast<uint8_t>(SpriteGeometryLayer::Strips)};

    SECTION("APrototypeWithoutAnOverrideShowsTheBakedAngle")
    {
        auto proto_data {SpriteGeometryOverlay::BuildProto(*mapper, *bench_proto, mdir {0}, all_layers)};

        REQUIRE_FALSE(proto_data.Lines.empty());
        CHECK(IsSameOverlay(proto_data, SpriteGeometryOverlay::BuildAngle(*mapper, *bench_proto, mdir {0}, all_layers)));
        CHECK(IsSameOverlay(proto_data, SpriteGeometryOverlay::BuildPicture(*mapper, bench_proto->GetPicMap(), 0, std::nullopt, std::nullopt, all_layers)));
        CHECK(SpriteGeometryOverlay::BuildProto(*mapper, *plain, mdir {0}, all_layers).Lines.empty());
        CHECK(SpriteGeometryOverlay::BuildProto(*mapper, *bench_proto, mdir {0}, 0).Lines.empty());
    }

    SECTION("TheMultihexLinesOverrideReplacesTheBoxFootprint")
    {
        mpos west {StepMapperHex(map->GetSize(), overridden->GetHex(), hdir::West)};
        ipos32 raw_origin {overridden->GetHex()};
        overridden->SetMultihexLines(SpriteGeometryHelper::EncodeMultihexLines(vector<ipos32> {raw_origin, ipos32 {west}}, raw_origin));

        auto data {SpriteGeometryOverlay::BuildProto(*mapper, *overridden, mdir {0}, footprint_layer)};
        auto reference {SpriteGeometryOverlay::BuildProto(*mapper, *bench_proto, mdir {0}, footprint_layer)};

        // The local origin is the main hex centre: the override occupies the west hex, the box alone the east one
        REQUIRE(CountColoredVertices(data.Lines, SpriteGeometryOverlay::OccupiedHexColor) > 0);
        CHECK(GetOverlayMaxX(data.Lines, SpriteGeometryOverlay::OccupiedHexColor) < 0);
        CHECK(GetOverlayMaxX(data.Lines, SpriteGeometryOverlay::TouchedHexColor) > 0);
        REQUIRE(CountColoredVertices(reference.Lines, SpriteGeometryOverlay::OccupiedHexColor) > 0);
        CHECK(GetOverlayMinX(reference.Lines, SpriteGeometryOverlay::OccupiedHexColor) > 0);
        CHECK_FALSE(IsSameOverlay(data, reference));

        // The override does not change the strips, which follow the baked angle
        CHECK(IsSameOverlay(SpriteGeometryOverlay::BuildProto(*mapper, *overridden, mdir {0}, strips_layer), SpriteGeometryOverlay::BuildProto(*mapper, *bench_proto, mdir {0}, strips_layer)));

        // The angle preview of a prototype keeps showing the baked footprint
        CHECK(IsSameOverlay(reference, SpriteGeometryOverlay::BuildAngle(*mapper, *overridden, mdir {0}, footprint_layer)));
    }

    SECTION("OnlyAStandingPrototypeIsCutIntoStrips")
    {
        CHECK(SpriteGeometryOverlay::BuildProto(*mapper, *bench_proto, mdir {0}, strips_layer).Labels.size() == 2);

        for (auto proto : {tile_proto, flat_proto}) {
            REQUIRE(proto->GetPicMap() == bench_proto->GetPicMap());

            CHECK(SpriteGeometryOverlay::BuildProto(*mapper, *proto, mdir {0}, strips_layer).Lines.empty());
            CHECK(SpriteGeometryOverlay::BuildProto(*mapper, *proto, mdir {0}, strips_layer).Labels.empty());
            CHECK_FALSE(SpriteGeometryOverlay::BuildProto(*mapper, *proto, mdir {0}, static_cast<uint8_t>(SpriteGeometryLayer::Box)).Lines.empty());
            CHECK_FALSE(SpriteGeometryOverlay::BuildProto(*mapper, *proto, mdir {0}, footprint_layer).Labels.empty());
        }
    }

    SECTION("TheDirectionPicksTheNearestAuthoredAngle")
    {
        auto data {SpriteGeometryOverlay::BuildProto(*mapper, *bench_proto, mdir {70}, all_layers)};

        CHECK(IsSameOverlay(data, SpriteGeometryOverlay::BuildPicture(*mapper, bench_proto->GetPicMap(), 1, std::nullopt, std::nullopt, all_layers)));
        CHECK_FALSE(IsSameOverlay(data, SpriteGeometryOverlay::BuildPicture(*mapper, bench_proto->GetPicMap(), 0, std::nullopt, std::nullopt, all_layers)));
    }
}

TEST_CASE("SpriteGeometryOverlayDescribesAPrototype")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    string body {MakeItemBlock(10, GEOMETRY_A, 5, 5, "Dir = 100") + MakeItemBlock(11, GEOMETRY_BENCH, 8, 8, "Dir = 0") + MakeItemBlock(12, GEOMETRY_OVERSIZED, 12, 8, "Dir = 30") + MakeItemBlock(13, TILE_A, 20, 20)};
    auto map {mapper->LoadMapFromText("ProtoInfoMap", "ProtoInfoMap.fomap", MakeMapText(body))};
    REQUIRE(map);
    mapper->ShowMap(map);

    ptr<ItemHexView> item {map->GetItem(ident_t {10}).as_ptr()};
    ptr<ItemHexView> bench {map->GetItem(ident_t {11}).as_ptr()};
    ptr<ItemHexView> oversized {map->GetItem(ident_t {12}).as_ptr()};
    ptr<ItemHexView> plain {map->GetItem(ident_t {13}).as_ptr()};

    SECTION("TheInfoRowsExtendTheItemRowsWithThePrototypeRules")
    {
        auto item_rows {SpriteGeometryOverlay::GetInfoRows(*mapper, *item)};
        auto rows {SpriteGeometryOverlay::GetProtoInfoRows(*mapper, *item, mdir {100})};

        REQUIRE(rows.size() > item_rows.size());

        for (size_t i {0}; i < item_rows.size(); i++) {
            CHECK(rows[i] == item_rows[i]);
        }

        CHECK(FindInfoRow(rows, "Angles") == "30, 90, 150");
        CHECK(FindInfoRow(rows, "Set angle") == "100");
        CHECK(FindInfoRow(rows, "Effective angle") == "90");
        CHECK(FindInfoRow(rows, "Offset") == "0, 0");
        CHECK(FindInfoRow(rows, "Strips") == "Whole (single strip)");
        CHECK(SpriteGeometryOverlay::GetProtoInfoRows(*mapper, *plain, mdir {0}).empty());

        item->SetMultihexLines(vector<uint8_t> {1, 2, 3});
        item->SetOffset(ipos16 {7, -2});

        auto changed_rows {SpriteGeometryOverlay::GetProtoInfoRows(*mapper, *item, mdir {100})};

        CHECK(FindInfoRow(changed_rows, "Footprint source") == "Manual MultihexLines");
        CHECK(FindInfoRow(changed_rows, "Offset") == "7, -2");
    }

    SECTION("TheStripRuleNamesTheKindOfPrototype")
    {
        auto strips_of {[&](string_view proto_name) {
            auto proto {mapper->GetProtoItem(mapper->Hashes.to_hashed_string(proto_name))};
            REQUIRE(proto);

            return FindInfoRow(SpriteGeometryOverlay::GetProtoInfoRows(*mapper, *proto, mdir {0}), "Strips");
        }};

        CHECK(strips_of(GEOMETRY_BENCH) == "Cut into 2 strips");
        CHECK(strips_of(GEOMETRY_BENCH_TILE) == "Whole (tile)");
        CHECK(strips_of(GEOMETRY_BENCH_FLAT) == "Whole (flattened)");
    }

    SECTION("TheSpriteOffsetAddsTheAngleShiftToThePrototypeOffset")
    {
        CHECK(SpriteGeometryOverlay::GetProtoSpriteOffset(*mapper, *item, mdir {100}) == ipos32 {5, 3});
        CHECK(SpriteGeometryOverlay::GetProtoSpriteOffset(*mapper, *plain, mdir {0}) == ipos32 {});

        item->SetOffset(ipos16 {7, -2});

        CHECK(SpriteGeometryOverlay::GetProtoSpriteOffset(*mapper, *item, mdir {100}) == ipos32 {12, 1});
    }

    SECTION("TheWarningsMatchTheItemWarningsAndFollowTheOffset")
    {
        REQUIRE(bench->GetSprite());
        REQUIRE(oversized->GetSprite());

        CHECK(SpriteGeometryOverlay::GetProtoWarnings(*mapper, *bench, mdir {0}, bench->GetSprite()).empty());
        CHECK(SpriteGeometryOverlay::GetProtoWarnings(*mapper, *plain, mdir {0}, bench->GetSprite()).empty());

        auto oversized_warnings {SpriteGeometryOverlay::GetProtoWarnings(*mapper, *oversized, mdir {30}, oversized->GetSprite())};

        REQUIRE_FALSE(oversized_warnings.empty());
        CHECK(oversized_warnings == SpriteGeometryOverlay::GetWarnings(*mapper, *oversized));
        CHECK(std::ranges::any_of(oversized_warnings, [](const string& warning) { return warning.contains("horizontally"); }));

        // A prototype Offset pushes the sprite off the box, so the same picture starts to warn
        bench->SetOffset(ipos16 {200, 0});

        auto shifted_warnings {SpriteGeometryOverlay::GetProtoWarnings(*mapper, *bench, mdir {0}, bench->GetSprite())};

        REQUIRE_FALSE(shifted_warnings.empty());
        CHECK(std::ranges::any_of(shifted_warnings, [](const string& warning) { return warning.contains("horizontally"); }));

        // Without a sprite only the override warning remains
        bench->SetMultihexLines(vector<uint8_t> {1, 2, 3});

        auto override_warnings {SpriteGeometryOverlay::GetProtoWarnings(*mapper, *bench, mdir {0}, nullptr)};

        REQUIRE(override_warnings.size() == 1);
        CHECK(override_warnings.front().contains("MultihexLines"));
    }
}

TEST_CASE("SpriteGeometryOverlayValidatesAndNormalizesAnOverride")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    hstring bench_pic {mapper->Hashes.to_hashed_string(BakerTests::STRIP_SPRITE_PATH)};
    auto bench_geometry {mapper->GetSpriteGeometry(bench_pic)};
    REQUIRE(bench_geometry);

    uint8_t all_layers {0xFF};
    SpriteGeometryBox baked_box {bench_geometry->Box};

    SECTION("TheYawIsFoldedIntoTheCanonicalRangeLikeTheBakerDoes")
    {
        SpriteGeometryBox negative {baked_box};
        negative.Yaw = -30.0f;

        auto resolved {SpriteGeometryOverlay::ResolvePicture(*mapper, bench_pic, negative, std::nullopt)};
        REQUIRE(resolved.has_value());
        CHECK(resolved->Box.Yaw == 330.0f);
        CHECK(resolved->Box.Width == baked_box.Width);

        SpriteGeometryBox canonical {baked_box};
        canonical.Yaw = 330.0f;
        CHECK(IsSameAngle(resolved->Angles[0], SpriteGeometryHelper::ComputeAngle(canonical, bench_geometry->Angles[0].Angle, bench_geometry->FootprintCoverage)));
        CHECK(IsSameOverlay(SpriteGeometryOverlay::BuildPicture(*mapper, bench_pic, 0, negative, std::nullopt, all_layers), SpriteGeometryOverlay::BuildPicture(*mapper, bench_pic, 0, canonical, std::nullopt, all_layers)));

        SpriteGeometryBox full_turn {baked_box};
        full_turn.Yaw = 360.0f;

        auto turned {SpriteGeometryOverlay::ResolvePicture(*mapper, bench_pic, full_turn, std::nullopt)};
        REQUIRE(turned.has_value());
        CHECK(turned->Box.Yaw == 0.0f);

        // A full turn is the baked box, which has no yaw
        for (size_t index {0}; index < turned->Angles.size(); index++) {
            CHECK(IsSameAngle(turned->Angles[index], bench_geometry->Angles[index]));
        }
    }

    SECTION("ABoxTheBakerRejectsIsReportedAndThrowsAtTheBuilders")
    {
        constexpr float32_t nan {std::numeric_limits<float32_t>::quiet_NaN()};
        constexpr float32_t inf {std::numeric_limits<float32_t>::infinity()};

        CHECK(SpriteGeometryOverlay::GetOverrideError(std::nullopt, std::nullopt).empty());
        CHECK(SpriteGeometryOverlay::GetOverrideError(baked_box, bench_geometry->FootprintCoverage).empty());

        for (SpriteGeometryBox box : {SpriteGeometryBox {baked_box.Width, baked_box.Depth, 0.0f, 0.0f}, SpriteGeometryBox {0.0f, baked_box.Depth, baked_box.Height, 0.0f}, SpriteGeometryBox {baked_box.Width, -1.0f, baked_box.Height, 0.0f}, SpriteGeometryBox {inf, baked_box.Depth, baked_box.Height, 0.0f}, SpriteGeometryBox {baked_box.Width, baked_box.Depth, baked_box.Height, nan}}) {
            CAPTURE(box.Width, box.Depth, box.Height, box.Yaw);
            CHECK_FALSE(SpriteGeometryOverlay::GetOverrideError(box, std::nullopt).empty());
            CHECK_THROWS_AS(SpriteGeometryOverlay::BuildPicture(*mapper, bench_pic, 0, box, std::nullopt, all_layers), VerificationException);
            CHECK_THROWS_AS(SpriteGeometryOverlay::ResolvePicture(*mapper, bench_pic, box, std::nullopt), VerificationException);
        }

        for (int32_t coverage : {0, -5, 101}) {
            CAPTURE(coverage);
            CHECK_FALSE(SpriteGeometryOverlay::GetOverrideError(std::nullopt, coverage).empty());
            CHECK_THROWS_AS(SpriteGeometryOverlay::ResolvePicture(*mapper, bench_pic, std::nullopt, coverage), VerificationException);
        }

        CHECK(SpriteGeometryOverlay::GetOverrideError(SpriteGeometryBox {baked_box.Width, baked_box.Depth, 0.0f, 0.0f}, std::nullopt).contains("height"));
    }
}

TEST_CASE("SpriteGeometryOverlayDrawsAnAlreadyResolvedAngle")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    hstring bench_pic {mapper->Hashes.to_hashed_string(BakerTests::STRIP_SPRITE_PATH)};
    hstring wide_pic {mapper->Hashes.to_hashed_string(BakerTests::WIDE_STRIP_SPRITE_PATH)};
    auto bench_geometry {mapper->GetSpriteGeometry(bench_pic)};
    auto wide_geometry {mapper->GetSpriteGeometry(wide_pic)};
    auto bench_proto {mapper->GetProtoItem(mapper->Hashes.to_hashed_string(GEOMETRY_BENCH))};
    auto flat_proto {mapper->GetProtoItem(mapper->Hashes.to_hashed_string(GEOMETRY_BENCH_FLAT))};
    REQUIRE(bench_geometry);
    REQUIRE(wide_geometry);
    REQUIRE(bench_proto);
    REQUIRE(flat_proto);

    uint8_t all_layers {0xFF};
    const SpriteGeometryAngle& angle {bench_geometry->Angles[0]};

    SECTION("ResolvedBuildersMatchThePictureAndPrototypeBuilders")
    {
        CHECK(IsSameOverlay(SpriteGeometryOverlay::BuildResolved(bench_pic, bench_geometry->Box, angle, angle.MultihexLines, true, all_layers), SpriteGeometryOverlay::BuildPicture(*mapper, bench_pic, 0, std::nullopt, std::nullopt, all_layers)));
        CHECK(IsSameOverlay(SpriteGeometryOverlay::BuildResolved(bench_pic, bench_geometry->Box, angle, angle.MultihexLines, true, all_layers), SpriteGeometryOverlay::BuildProto(*mapper, *bench_proto, mdir {0}, all_layers)));

        // A flattened item stays whole whatever its angle holds
        CHECK(IsSameOverlay(SpriteGeometryOverlay::BuildResolved(bench_pic, bench_geometry->Box, angle, angle.MultihexLines, false, all_layers), SpriteGeometryOverlay::BuildProto(*mapper, *flat_proto, mdir {0}, all_layers)));

        // An angle recomputed for another box draws the footprint that box claims
        SpriteGeometryAngle wide_angle {SpriteGeometryHelper::ComputeAngle(wide_geometry->Box, 0, bench_geometry->FootprintCoverage)};

        CHECK(IsSameOverlay(SpriteGeometryOverlay::BuildResolved(bench_pic, wide_geometry->Box, wide_angle, wide_angle.MultihexLines, true, all_layers), SpriteGeometryOverlay::BuildPicture(*mapper, bench_pic, 0, wide_geometry->Box, std::nullopt, all_layers)));
    }

    SECTION("TheHexCoverageMatchesTheFootprintLabels")
    {
        uint8_t footprint_layer {static_cast<uint8_t>(SpriteGeometryLayer::Footprint)};
        auto data {SpriteGeometryOverlay::BuildResolved(bench_pic, bench_geometry->Box, angle, angle.MultihexLines, true, footprint_layer)};
        ipos32 origin {SpriteGeometryOverlay::VirtualHex};
        vector<ipos32> hexes {SpriteGeometryHelper::GetWalkOrder(angle.MultihexLines, origin)};
        REQUIRE(hexes.size() == 2);

        for (const ipos32& hex : hexes) {
            float32_t coverage {SpriteGeometryOverlay::GetHexCoverage(bench_geometry->Box, angle, origin, hex)};
            ipos32 offset {GeometryHelper::GetHexOffset(origin, hex)};
            string label {strex("{}%", iround<int32_t>(coverage * 100.0f)).str()};

            CHECK(coverage > 0.5f);
            CHECK(std::ranges::find(data.Labels, pair<ipos32, string> {offset, label}) != data.Labels.end());
        }

        // A hex far from the box has none
        CHECK(SpriteGeometryOverlay::GetHexCoverage(bench_geometry->Box, angle, origin, ipos32 {origin.x + 12, origin.y}) == 0.0f);
    }

    SECTION("TheHexOutlineIsTheProjectedCell")
    {
        vector<ipos32> outline {SpriteGeometryOverlay::GetHexOutline()};

        REQUIRE(outline.size() == SpriteGeometryHelper::GetCellPolygon().size());

        // The cell is centred on the hex centre, which is the local origin
        int32_t left {std::numeric_limits<int32_t>::max()};
        int32_t right {std::numeric_limits<int32_t>::min()};

        for (const ipos32& point : outline) {
            left = std::min(left, point.x);
            right = std::max(right, point.x);
        }

        CHECK(left < 0);
        CHECK(right > 0);
    }

    SECTION("TheAngleWarningsMatchThePrototypeWarningsAndTheRuleRowsComeFromTheAngle")
    {
        auto oversized_proto {mapper->GetProtoItem(mapper->Hashes.to_hashed_string(GEOMETRY_OVERSIZED))};
        REQUIRE(oversized_proto);

        hstring oversized_pic {oversized_proto->GetPicMap()};
        auto oversized_geometry {mapper->GetSpriteGeometry(oversized_pic)};
        REQUIRE(oversized_geometry);

        auto sprite {mapper->ResMngr.LoadSprite(oversized_pic, AtlasType::IfaceSprites, mdir {30})};
        REQUIRE(sprite);

        const SpriteGeometryAngle& oversized_angle {oversized_geometry->Angles[0]};
        ipos32 sprite_offset {SpriteGeometryOverlay::GetProtoSpriteOffset(*mapper, *oversized_proto, mdir {30})};
        auto warnings {SpriteGeometryOverlay::GetAngleWarnings(oversized_geometry->Box, oversized_angle, false, sprite.get(), sprite_offset, 0.0f)};

        REQUIRE_FALSE(warnings.empty());
        CHECK(warnings == SpriteGeometryOverlay::GetProtoWarnings(*mapper, *oversized_proto, mdir {30}, sprite.get()));
        CHECK(SpriteGeometryOverlay::GetAngleWarnings(oversized_geometry->Box, oversized_angle, true, nullptr, sprite_offset, 0.0f).size() == 1);

        auto rule_rows {SpriteGeometryOverlay::GetProtoRuleRows(*bench_proto, angle)};
        auto info_rows {SpriteGeometryOverlay::GetProtoInfoRows(*mapper, *bench_proto, mdir {0})};

        REQUIRE(rule_rows.size() == 2);
        REQUIRE(info_rows.size() >= 2);
        CHECK(rule_rows[0] == info_rows[info_rows.size() - 2]);
        CHECK(rule_rows[1] == info_rows[info_rows.size() - 1]);
        CHECK(rule_rows[1].second == "Cut into 2 strips");
        CHECK(FindInfoRow(SpriteGeometryOverlay::GetProtoRuleRows(*flat_proto, angle), "Strips") == "Whole (flattened)");
    }
}

TEST_CASE("EngineMetadataEnumeratesTheSpriteGeometriesByPictureName")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    vector<string_view> expected {BakerTests::ANGLE_SPRITE_PATH, BENT_SPRITE_PATH, OVERSIZED_SPRITE_PATH, YAWED_SPRITE_PATH, BakerTests::STRIP_SPRITE_PATH, BakerTests::WIDE_STRIP_SPRITE_PATH};
    std::ranges::sort(expected);

    auto geometries {mapper->GetSpriteGeometries()};

    REQUIRE(geometries.size() == expected.size());

    for (size_t i {0}; i < expected.size(); i++) {
        CHECK(geometries[i].first.as_str() == expected[i]);
        CHECK(geometries[i].second == mapper->GetSpriteGeometry(geometries[i].first));
    }
}

TEST_CASE("MapperDrawsGeometryPanelsHeadlessly")
{
    // The mapper owns a Geometry Viewer that keeps its selection in the per-user store
    ViewerSettingsGuard viewer_settings_guard {};

    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    string body {MakeItemBlock(10, GEOMETRY_BENCH, 8, 8, "Dir = 60") + MakeItemBlock(11, GEOMETRY_A, 16, 16, "Dir = 90") + MakeItemBlock(12, GEOMETRY_OVERSIZED, 20, 8, "Dir = 30") + MakeItemBlock(13, TILE_A, 24, 24) + MakeItemBlock(14, GEOMETRY_BENCH_FLAT, 8, 20, "Dir = 60") + MakeItemBlock(15, GEOMETRY_BENCH_OVERRIDE, 12, 12, "Dir = 90")};
    auto map {mapper->LoadMapFromText("PanelsMap", "PanelsMap.fomap", MakeMapText(body))};
    REQUIRE(map);
    mapper->ShowMap(map);

    SetupMapperImGui();
    auto destroy_context {scope_exit([]() noexcept { DestroyMapperImGui(); })};

    mapper->MapWindowVisible = true;
    mapper->WorkspaceWindowVisible = true;
    mapper->InspectorVisible = true;

    ptr<ItemHexView> bench {map->GetItem(ident_t {10}).as_ptr()};
    ptr<ItemHexView> oversized {map->GetItem(ident_t {12}).as_ptr()};

    auto seed_controls_header {[&] {
        if (auto controls_window {make_nptr(ImGui::FindWindowByName("Controls"))}) {
            controls_window->StateStorage.SetInt(controls_window->GetID("Geometry"), 1);
        }
    }};

    auto draw_text {[&](auto&& draw_panels) {
        ImGui::NewFrame();
        seed_controls_header();
        ImGui::LogToBuffer(12);
        REQUIRE_NOTHROW(draw_panels());
        string text {ImGui::GetCurrentContext()->LogBuffer.c_str()};
        ImGui::LogFinish();
        ImGui::Render();
        return text;
    }};

    SECTION("TheViewMenuTogglesTheLayers")
    {
        auto draw_menu {[&] { mapper->DrawMainPanelImGui(); }};

        for (auto [label, layer] : {pair<string_view, SpriteGeometryLayer> {"Geometry box", SpriteGeometryLayer::Box}, {"Geometry footprint", SpriteGeometryLayer::Footprint}, {"Geometry strips", SpriteGeometryLayer::Strips}, {"Exploded strips", SpriteGeometryLayer::ExplodedStrips}}) {
            INFO(label);

            draw_text(draw_menu);

            // Menu bar items live under the "##MenuBar" id scope that ImGui pushes inside the bar window
            auto menu_bar {ImGuiTestHarness::FindWindow("##MainMenuBar")};
            REQUIRE(menu_bar);

            ImGui::NewFrame();
            ImGui::OpenPopupEx(ImHashStr("View", 0, ImHashStr("##MenuBar", 0, menu_bar->ID)), ImGuiPopupFlags_None);
            REQUIRE_NOTHROW(draw_menu());
            ImGui::Render();
            draw_text(draw_menu);

            auto menu_window {ImGuiTestHarness::FindWindow("View###Menu_00")};
            REQUIRE(menu_window);
            ImGui::ClearActiveID();
            ImGui::ActivateItemByID(ImGuiTestHarness::GetItemId(menu_window, label));
            draw_text(draw_menu);

            CHECK(SpriteGeometryOverlay::IsLayerEnabled(mapper->GeometryLayers, layer));
        }

        CHECK(mapper->GeometryLayers == 0x0F);
    }

    SECTION("TheControlsWindowTogglesTheLayers")
    {
        auto draw_controls {[&] { mapper->DrawMapWindowImGui(); }};

        for (auto [label, layer] : {pair<string_view, SpriteGeometryLayer> {"Geometry box", SpriteGeometryLayer::Box}, {"Geometry footprint", SpriteGeometryLayer::Footprint}, {"Geometry strips", SpriteGeometryLayer::Strips}, {"Exploded strips", SpriteGeometryLayer::ExplodedStrips}}) {
            INFO(label);

            draw_text(draw_controls);
            REQUIRE(ImGuiTestHarness::ActivateItem("Controls", label));
            draw_text(draw_controls);

            CHECK(SpriteGeometryOverlay::IsLayerEnabled(mapper->GeometryLayers, layer));
        }

        // A second press switches the layer off again
        draw_text(draw_controls);
        REQUIRE(ImGuiTestHarness::ActivateItem("Controls", "Geometry box"));
        draw_text(draw_controls);

        CHECK_FALSE(SpriteGeometryOverlay::IsLayerEnabled(mapper->GeometryLayers, SpriteGeometryLayer::Box));
        CHECK(SpriteGeometryOverlay::IsLayerEnabled(mapper->GeometryLayers, SpriteGeometryLayer::Strips));
    }

    SECTION("TheInspectorShowsTheGeometryOfTheSelectedItem")
    {
        mapper->SelectAdd(bench);
        REQUIRE(mapper->GetInspectorEntity() == bench.as_ptr());

        string text {};

        for (int32_t frame {0}; frame < 2; frame++) {
            text = draw_text([&] { mapper->DrawInspectorImGui(); });
        }

        INFO(text);
        CHECK(text.find("Angles") != string::npos);
        CHECK(text.find("0, 60") != string::npos);
        CHECK(text.find("Set angle") != string::npos);
        CHECK(text.find("Effective angle") != string::npos);
        CHECK(text.find("Footprint source") != string::npos);
        CHECK(text.find("Box") != string::npos);
        CHECK(text.find("Shift") != string::npos);
        CHECK(text.find("Warning") == string::npos);
    }

    SECTION("TheInspectorAndTheConsoleReportWarningsOnce")
    {
        auto count_warning_messages {[&] {
            int32_t count {0};

            for (const auto& message : mapper->MessBox) {
                if (message.Mess.find("horizontally") != string::npos) {
                    count++;
                }
            }

            return count;
        }};

        REQUIRE(count_warning_messages() == 0);

        mapper->SelectAdd(oversized);

        string text {};

        for (int32_t frame {0}; frame < 3; frame++) {
            text = draw_text([&] { mapper->DrawInspectorImGui(); });
        }

        INFO(text);
        CHECK(text.find("Warning") != string::npos);
        CHECK(text.find("horizontally") != string::npos);

        // The console line comes with the selection and is not repeated by the frames
        CHECK(count_warning_messages() == 1);

        mapper->SelectAdd(bench);
        CHECK(count_warning_messages() == 1);
    }

    SECTION("ThePaletteShowsTheAnglesWithoutPlacingAnything")
    {
        mapper->SetActivePanelMode(MapperEngine::INT_MODE_ITEM);
        REQUIRE(mapper->ActiveItemProtos);

        hstring geometry_a {mapper->Hashes.to_hashed_string(GEOMETRY_A)};
        int32_t proto_index {-1};

        for (int32_t i {0}; i < numeric_cast<int32_t>(mapper->ActiveItemProtos->size()); i++) {
            if ((*mapper->ActiveItemProtos)[numeric_cast<size_t>(i)]->GetProtoId() == geometry_a) {
                proto_index = i;
            }
        }

        REQUIRE(proto_index >= 0);
        mapper->SetActiveProtoIndex(proto_index);

        size_t items_before {map->GetItems().size()};
        int32_t cur_mode_before {mapper->CurMode};
        mdir place_dir_before {mapper->PlaceItemDir};
        mapper->GeometryLayers = 0x07;

        string text {};

        for (int32_t frame {0}; frame < 2; frame++) {
            text = draw_text([&] { mapper->DrawWorkspaceWindowImGui(); });
        }

        INFO(text);

        for (string_view angle_label : {"Angle 30", "Angle 90", "Angle 150"}) {
            CHECK(text.find(angle_label) != string::npos);
        }

        CHECK(map->GetItems().size() == items_before);
        CHECK(mapper->CurMode == cur_mode_before);
        CHECK(mapper->PlaceItemDir == place_dir_before);
        CHECK_FALSE(mapper->CanUndo());

        // A picture without geometry shows no angle preview
        mapper->GeometryLayers = 0;
        hstring tile_a {mapper->Hashes.to_hashed_string(TILE_A)};

        for (int32_t i {0}; i < numeric_cast<int32_t>(mapper->ActiveItemProtos->size()); i++) {
            if ((*mapper->ActiveItemProtos)[numeric_cast<size_t>(i)]->GetProtoId() == tile_a) {
                mapper->SetActiveProtoIndex(i);
            }
        }

        text = draw_text([&] { mapper->DrawWorkspaceWindowImGui(); });
        CHECK(text.find("Angle 30") == string::npos);
    }

    // A control inside a table lives in the id scope of the table instance, which the window id alone does not give
    auto activate_table_item {[](nptr<ImGuiWindow> window, string_view table_label, string_view item_label) {
        REQUIRE(window);

        string table {table_label};
        string item {item_label};
        ImGui::ClearActiveID();
        ImGui::ActivateItemByID(ImHashStr(item.c_str(), 0, window->GetID(table.c_str())));
    }};

    SECTION("TheWindowsMenuOpensTheGeometryViewer")
    {
        auto draw_menu {[&] { mapper->DrawMainPanelImGui(); }};
        REQUIRE_FALSE(mapper->GeoViewer->IsVisible());

        draw_text(draw_menu);

        auto menu_bar {ImGuiTestHarness::FindWindow("##MainMenuBar")};
        REQUIRE(menu_bar);

        ImGui::NewFrame();
        ImGui::OpenPopupEx(ImHashStr("Windows", 0, ImHashStr("##MenuBar", 0, menu_bar->ID)), ImGuiPopupFlags_None);
        REQUIRE_NOTHROW(draw_menu());
        ImGui::Render();
        draw_text(draw_menu);

        auto menu_window {ImGuiTestHarness::FindWindow("Windows###Menu_00")};
        REQUIRE(menu_window);
        ImGui::ClearActiveID();
        ImGui::ActivateItemByID(ImGuiTestHarness::GetItemId(menu_window, "Geometry viewer"));
        draw_text(draw_menu);

        CHECK(mapper->GeoViewer->IsVisible());
    }

    SECTION("ThePaletteButtonOpensTheViewerAtTheActivePrototype")
    {
        mapper->SetActivePanelMode(MapperEngine::INT_MODE_ITEM);
        REQUIRE(mapper->ActiveItemProtos);
        REQUIRE_FALSE(mapper->GeoViewer->IsVisible());

        auto select_proto {[&](string_view proto_name) {
            hstring proto_id {mapper->Hashes.to_hashed_string(proto_name)};

            for (int32_t i {0}; i < numeric_cast<int32_t>(mapper->ActiveItemProtos->size()); i++) {
                if ((*mapper->ActiveItemProtos)[numeric_cast<size_t>(i)]->GetProtoId() == proto_id) {
                    mapper->SetActiveProtoIndex(i);
                    return true;
                }
            }

            return false;
        }};

        auto press_open_button {[&] {
            for (int32_t frame {0}; frame < 2; frame++) {
                draw_text([&] { mapper->DrawWorkspaceWindowImGui(); });
            }

            activate_table_item(ImGuiTestHarness::FindWindow("Workspace"), "##WorkspaceTable", "Open in Geometry Viewer");
            draw_text([&] { mapper->DrawWorkspaceWindowImGui(); });
        }};

        // A prototype is shown at the direction it would be placed at
        REQUIRE(select_proto(GEOMETRY_A));
        mapper->PlaceItemDir = mdir {150};
        press_open_button();

        CHECK(mapper->GeoViewer->IsVisible());
        CHECK(mapper->GeoViewer->GetTab() == GeometryViewerTab::Prototypes);
        CHECK(mapper->GeoViewer->GetSelectedProto() == mapper->Hashes.to_hashed_string(GEOMETRY_A));
        CHECK(mapper->GeoViewer->GetSelectedDir() == mdir {150});

        // The palette and the map are not touched by the hand-over
        CHECK(mapper->PlaceItemDir == mdir {150});
        CHECK(map->GetItems().size() == 6);
        CHECK_FALSE(mapper->CanUndo());

        // The viewer draws the handed-over selection
        for (int32_t frame {0}; frame < 2; frame++) {
            ImGui::NewFrame();
            REQUIRE_NOTHROW(mapper->DrawMapperFrame());
            ImGui::Render();
        }

        // A tile is placed at its own direction, not at the palette direction
        mapper->GeoViewer->SetVisible(false);
        REQUIRE(select_proto(GEOMETRY_BENCH_TILE));
        mapper->PlaceItemDir = mdir {150};
        press_open_button();

        auto tile_proto {mapper->GetProtoItem(mapper->Hashes.to_hashed_string(GEOMETRY_BENCH_TILE))};
        REQUIRE(tile_proto);
        REQUIRE(tile_proto->GetIsTile());
        CHECK(mapper->GeoViewer->IsVisible());
        CHECK(mapper->GeoViewer->GetSelectedProto() == tile_proto->GetProtoId());
        CHECK(mapper->GeoViewer->GetSelectedDir() == tile_proto->GetDir());

        // A prototype without geometry offers no button
        mapper->GeoViewer->SetVisible(false);
        REQUIRE(select_proto(TILE_A));

        string text {};

        for (int32_t frame {0}; frame < 2; frame++) {
            text = draw_text([&] { mapper->DrawWorkspaceWindowImGui(); });
        }

        CHECK(text.find("Open in Geometry Viewer") == string::npos);
        CHECK_FALSE(mapper->GeoViewer->IsVisible());
    }

    SECTION("TheInspectorButtonOpensTheViewerForTheSelectedItem")
    {
        auto press_open_button = [&](ptr<ItemHexView> item) {
            mapper->SelectAdd(item);
            REQUIRE(mapper->GetInspectorEntity() == item.as_ptr());

            for (int32_t frame {0}; frame < 2; frame++) {
                draw_text([&] { mapper->DrawInspectorImGui(); });
            }

            activate_table_item(ImGuiTestHarness::FindChildWindow("Inspector", {"##InspectorProps"}), "##InspectorGrid", "Open in Geometry Viewer");
            draw_text([&] { mapper->DrawInspectorImGui(); });
        };

        REQUIRE_FALSE(mapper->GeoViewer->IsVisible());
        press_open_button(bench);

        CHECK(mapper->GeoViewer->IsVisible());
        CHECK(mapper->GeoViewer->GetTab() == GeometryViewerTab::Prototypes);
        CHECK(mapper->GeoViewer->GetSelectedProto() == bench->GetProtoId());
        CHECK(mapper->GeoViewer->GetSelectedPicture() == bench->GetPicMap());
        CHECK(mapper->GeoViewer->GetSelectedDir() == bench->GetDir());
        CHECK(mapper->GeoViewer->GetSelectedDir() == mdir {60});

        // Another selected item replaces the selection of the viewer
        mapper->SelectClear();
        ptr<ItemHexView> other {map->GetItem(ident_t {11}).as_ptr()};
        press_open_button(other);

        CHECK(mapper->GeoViewer->GetSelectedProto() == other->GetProtoId());
        CHECK(mapper->GeoViewer->GetSelectedDir() == mdir {90});
    }

    SECTION("AnItemWithItsOwnPictureKeepsTheRulesOfItsPrototype")
    {
        hstring angle_picture {mapper->Hashes.to_hashed_string(BakerTests::ANGLE_SPRITE_PATH)};

        // The override prototype claims two hexes through its MultihexLines, whatever picture an item of it carries
        ptr<ItemHexView> override_item {map->GetItem(ident_t {15}).as_ptr()};
        auto override_proto {mapper->GetProtoItem(override_item->GetProtoId())};
        REQUIRE(override_proto);
        REQUIRE(override_proto->GetPicMap() != angle_picture);
        override_item->SetPicMap(angle_picture);

        mapper->OpenInGeometryViewer(override_item);

        CHECK(mapper->GeoViewer->IsVisible());
        CHECK(mapper->GeoViewer->GetTab() == GeometryViewerTab::Prototypes);
        CHECK(mapper->GeoViewer->GetSelectedProto() == override_item->GetProtoId());
        CHECK(mapper->GeoViewer->GetSelectedPicture() == angle_picture);
        CHECK(mapper->GeoViewer->GetSelectedDir() == mdir {90});
        CHECK(mapper->GeoViewer->IsFootprintOverridden());

        for (size_t count : mapper->GeoViewer->GetAngleHexCounts()) {
            CHECK(count == 2);
        }

        // A flattened prototype is not cut into strips, whatever picture an item of it carries
        mapper->GeoViewer->SetVisible(false);

        ptr<ItemHexView> flat_item {map->GetItem(ident_t {14}).as_ptr()};
        flat_item->SetPicMap(angle_picture);

        mapper->OpenInGeometryViewer(flat_item);

        CHECK(mapper->GeoViewer->IsVisible());
        CHECK(mapper->GeoViewer->GetSelectedProto() == flat_item->GetProtoId());
        CHECK(mapper->GeoViewer->GetSelectedPicture() == angle_picture);
        CHECK_FALSE(mapper->GeoViewer->IsFootprintOverridden());

        bool has_flat_rule {false};

        for (const auto& [row_label, row_value] : mapper->GeoViewer->GetInfoRows()) {
            has_flat_rule = has_flat_rule || (row_label == "Strips" && row_value == "Whole (flattened)");
        }

        CHECK(has_flat_rule);

        // The nearest angle of the picture to the item Dir is the one in view
        CHECK(mapper->GeoViewer->GetAngleIndex() == SpriteGeometryHelper::ResolveAngleIndex(*mapper->GetSpriteGeometry(angle_picture), flat_item->GetDir()));
    }

    SECTION("TheInspectorOffersNoViewerButtonForAnItemWithoutGeometry")
    {
        ptr<ItemHexView> tile {map->GetItem(ident_t {13}).as_ptr()};
        mapper->SelectAdd(tile);
        REQUIRE(mapper->GetInspectorEntity() == tile.as_ptr());

        string text {};

        for (int32_t frame {0}; frame < 2; frame++) {
            text = draw_text([&] { mapper->DrawInspectorImGui(); });
        }

        CHECK(text.find("Open in Geometry Viewer") == string::npos);
    }

    SECTION("AFrameWithEveryLayerDrawsForTheSelectionAndForTheWholeMap")
    {
        mapper->GeometryLayers = 0x0F;

        // Nothing selected: every visible item with geometry gets its layers
        for (int32_t frame {0}; frame < 2; frame++) {
            ImGui::NewFrame();
            REQUIRE_NOTHROW(mapper->DrawMapperFrame());
            ImGui::Render();
        }

        // A selection limits the layers to the selected items and adds the exploded strips
        mapper->SelectAdd(bench);

        for (int32_t frame {0}; frame < 2; frame++) {
            ImGui::NewFrame();
            REQUIRE_NOTHROW(mapper->DrawMapperFrame());
            ImGui::Render();
        }
    }

    SECTION("TheLabelsAreDrawnThroughImGuiWithoutAGameFont")
    {
        mapper->SelectAdd(bench);

        mapper->GeometryLayers = 0;
        ImGui::NewFrame();
        REQUIRE_NOTHROW(mapper->DrawMapperFrame());
        CHECK(ImGui::GetBackgroundDrawList()->VtxBuffer.Size == 0);
        ImGui::Render();

        mapper->GeometryLayers = static_cast<uint8_t>(SpriteGeometryLayer::Footprint);
        ImGui::NewFrame();
        REQUIRE_NOTHROW(mapper->DrawMapperFrame());
        CHECK(ImGui::GetBackgroundDrawList()->VtxBuffer.Size > 0);
        ImGui::Render();
    }
}

TEST_CASE("MapperGeometryWarningsSummarizeBulkSelection")
{
    auto settings {MakeMapperTestSettings()};
    auto mapper {safe_alloc::make_refcounted<MapperEngine>(&settings, MakeMapperTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&mapper]() noexcept { safe_call([&mapper] { mapper->Shutdown(); }); })};

    mapper->InitIface();

    string body {MakeItemBlock(10, GEOMETRY_OVERSIZED, 8, 8, "Dir = 30") + MakeItemBlock(11, GEOMETRY_OVERSIZED, 12, 8, "Dir = 30") + MakeItemBlock(12, GEOMETRY_BENCH, 16, 8, "Dir = 0")};
    auto map {mapper->LoadMapFromText("BulkMap", "BulkMap.fomap", MakeMapText(body))};
    REQUIRE(map);
    mapper->ShowMap(map);

    ptr<ItemHexView> first {map->GetItem(ident_t {10}).as_ptr()};
    ptr<ItemHexView> second {map->GetItem(ident_t {11}).as_ptr()};
    ptr<ItemHexView> bench {map->GetItem(ident_t {12}).as_ptr()};

    auto count_messages {[&](string_view text) {
        int32_t count {0};

        for (const auto& message : mapper->MessBox) {
            if (message.Mess.find(text) != string::npos) {
                count++;
            }
        }

        return count;
    }};

    SECTION("ASingleSelectionKeepsItsOwnLine")
    {
        mapper->SelectAdd(first);

        CHECK(count_messages("horizontally") == 1);
        CHECK(count_messages("selected items have geometry warnings") == 0);

        mapper->SelectAdd(second);

        CHECK(count_messages("horizontally") == 2);
    }

    SECTION("SelectAllPrintsOneSummary")
    {
        mapper->SelectItemsEnabled = true;
        mapper->SelectAll();

        REQUIRE(mapper->SelectedEntities.size() >= 3);
        CHECK(count_messages("horizontally") == 0);
        REQUIRE(count_messages("2 selected items have geometry warnings; first: ") == 1);
        CHECK(count_messages(GEOMETRY_OVERSIZED) == 1);
    }

    SECTION("AnExplicitBatchPrintsTheSummaryWhenItEnds")
    {
        mapper->BeginSelectionBatch();
        mapper->SelectAdd(first);
        mapper->SelectAdd(second);
        mapper->SelectAdd(bench);

        CHECK(mapper->MessBox.empty());

        mapper->EndSelectionBatch();

        CHECK(count_messages("2 selected items have geometry warnings") == 1);
        CHECK(count_messages("horizontally") == 0);
    }

    SECTION("ABatchWithOneWarnedItemKeepsItsLine")
    {
        mapper->BeginSelectionBatch();
        mapper->SelectAdd(first);
        mapper->SelectAdd(bench);
        mapper->EndSelectionBatch();

        CHECK(count_messages("horizontally") == 1);
        CHECK(count_messages("selected items have geometry warnings") == 0);
    }

    SECTION("AFailingBatchBodyLeavesNoPendingState")
    {
        auto failing_body {[&] {
            mapper->SelectAdd(first);
            mapper->SelectAdd(second);

            throw GenericException("Selection batch body failed");
        }};

        REQUIRE_THROWS_AS(mapper->RunSelectionBatch(failing_body), GenericException);

        // The failed batch reports nothing
        CHECK(mapper->MessBox.empty());

        // The depth is back to zero, so the next single selection reports at once
        mapper->SelectClear();
        mapper->SelectAdd(first);

        CHECK(count_messages("horizontally") == 1);
        CHECK(count_messages("selected items have geometry warnings") == 0);

        // The warnings the failed batch collected are gone, so a later batch counts only its own items
        mapper->SelectClear();
        mapper->RunSelectionBatch([&] {
            mapper->SelectAdd(first);
            mapper->SelectAdd(second);
        });

        CHECK(count_messages("2 selected items have geometry warnings") == 1);
        CHECK(count_messages("4 selected items have geometry warnings") == 0);
    }

    SECTION("ASuccessfulBatchSummarizesOnceAndNestedBatchesWaitForTheOutermost")
    {
        mapper->RunSelectionBatch([&] {
            mapper->RunSelectionBatch([&] {
                mapper->SelectAdd(first);
                mapper->SelectAdd(second);
            });

            CHECK(mapper->MessBox.empty());
        });

        CHECK(count_messages("2 selected items have geometry warnings") == 1);
        CHECK(count_messages("horizontally") == 0);
    }

    SECTION("NestedBatchesFlushWhenTheOutermostEnds")
    {
        mapper->BeginSelectionBatch();
        mapper->BeginSelectionBatch();
        mapper->SelectAdd(first);
        mapper->SelectAdd(second);
        mapper->EndSelectionBatch();

        CHECK(mapper->MessBox.empty());

        mapper->EndSelectionBatch();

        CHECK(count_messages("2 selected items have geometry warnings") == 1);
    }
}

FO_END_NAMESPACE
