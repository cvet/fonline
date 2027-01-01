// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "Application.h"
#include "Test_BakerHelpers.h"
#include "TextureAtlas.h"

FO_BEGIN_NAMESPACE

TEST_CASE("AtlasPlaceCopiesTileThePlaceAndItsPadding")
{
    // The model frame is copied at 2x, so one sprite texel takes two frame texels on each axis
    ipos32 place {10, 20};
    frect32 frame {16.0f, 32.0f, 16.0f, 12.0f};
    array<TextureCopy, 9> copies {MakeAtlasPlaceCopies(place, {8, 6}, frame)};

    CHECK(copies[0].From == frame);
    CHECK(copies[0].To == irect32 {10, 20, 8, 6});
    CHECK(copies[1].From == frect32 {16.0f, 32.0f, 16.0f, 2.0f});
    CHECK(copies[1].To == irect32 {10, 19, 8, 1});
    CHECK(copies[2].From == frect32 {16.0f, 42.0f, 16.0f, 2.0f});
    CHECK(copies[2].To == irect32 {10, 26, 8, 1});
    CHECK(copies[3].From == frect32 {16.0f, 32.0f, 2.0f, 12.0f});
    CHECK(copies[3].To == irect32 {9, 20, 1, 6});
    CHECK(copies[4].From == frect32 {30.0f, 32.0f, 2.0f, 12.0f});
    CHECK(copies[4].To == irect32 {18, 20, 1, 6});
    CHECK(copies[5].From == frect32 {16.0f, 32.0f, 2.0f, 2.0f});
    CHECK(copies[5].To == irect32 {9, 19, 1, 1});
    CHECK(copies[6].From == frect32 {30.0f, 32.0f, 2.0f, 2.0f});
    CHECK(copies[6].To == irect32 {18, 19, 1, 1});
    CHECK(copies[7].From == frect32 {16.0f, 42.0f, 2.0f, 2.0f});
    CHECK(copies[7].To == irect32 {9, 26, 1, 1});
    CHECK(copies[8].From == frect32 {30.0f, 42.0f, 2.0f, 2.0f});
    CHECK(copies[8].To == irect32 {18, 26, 1, 1});

    // Every texel of the place, padding included, is written exactly once
    isize32 place_with_padding {8 + ATLAS_SPRITES_PADDING * 2, 6 + ATLAS_SPRITES_PADDING * 2};
    ipos32 place_corner {place.x - ATLAS_SPRITES_PADDING, place.y - ATLAS_SPRITES_PADDING};
    vector<int32_t> writes {vector<int32_t>(numeric_cast<size_t>(place_with_padding.width * place_with_padding.height), 0)};

    for (const TextureCopy& copy : copies) {
        CHECK(copy.From.x >= frame.x);
        CHECK(copy.From.y >= frame.y);
        CHECK(copy.From.x + copy.From.width <= frame.x + frame.width);
        CHECK(copy.From.y + copy.From.height <= frame.y + frame.height);
        REQUIRE(copy.To.x >= place_corner.x);
        REQUIRE(copy.To.y >= place_corner.y);
        REQUIRE(copy.To.x + copy.To.width <= place_corner.x + place_with_padding.width);
        REQUIRE(copy.To.y + copy.To.height <= place_corner.y + place_with_padding.height);

        for (int32_t y {copy.To.y}; y < copy.To.y + copy.To.height; y++) {
            for (int32_t x {copy.To.x}; x < copy.To.x + copy.To.width; x++) {
                writes[numeric_cast<size_t>((y - place_corner.y) * place_with_padding.width + (x - place_corner.x))]++;
            }
        }
    }

    for (int32_t write : writes) {
        CHECK(write == 1);
    }

    // A particle frame is copied one to one, so its edge is a single frame texel
    array<TextureCopy, 9> one_to_one {MakeAtlasPlaceCopies({1, 1}, {8, 6}, {0.0f, 0.0f, 8.0f, 6.0f})};
    CHECK(one_to_one[2].From == frect32 {0.0f, 5.0f, 8.0f, 1.0f});
    CHECK(one_to_one[2].To == irect32 {1, 7, 8, 1});
    CHECK(one_to_one[8].From == frect32 {7.0f, 5.0f, 1.0f, 1.0f});
    CHECK(one_to_one[8].To == irect32 {9, 7, 1, 1});

    CHECK_THROWS(MakeAtlasPlaceCopies({1, 1}, {0, 6}, {}));
}

TEST_CASE("TextureAtlasManagerKeepsMeshAndParticleTexturesOnSeparatePages")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});

    RenderTargetManager targets {GetApp()->MainWindow.GetRender(), [] { }};
    TextureAtlasManager manager {&settings, &targets};
    isize32 mesh_page_size {std::min(AppRender::MAX_ATLAS_WIDTH.load(), 4096), std::min(AppRender::MAX_ATLAS_HEIGHT.load(), 4096)};

    // A quarter of the mesh page with its padding, so four of them fill the page exactly
    isize32 quarter {mesh_page_size.width / 2 - ATLAS_SPRITES_PADDING * 2, mesh_page_size.height / 2 - ATLAS_SPRITES_PADDING * 2};
    auto [mesh_page, mesh_slot, mesh_pos] {manager.FindAtlasPlace(AtlasType::MeshTextures, quarter)};
    ignore_unused(mesh_slot, mesh_pos);
    CHECK(mesh_page->GetSize() == mesh_page_size);

    // Particles leave the free space of the mesh page to other models
    auto [particle_page, particle_slot, particle_pos] {manager.FindAtlasPlace(AtlasType::ParticleTextures, {256, 256})};
    ignore_unused(particle_slot, particle_pos);
    CHECK(particle_page != mesh_page);
    CHECK(particle_page->GetSize() == isize32 {1024, 2048});

    vector<unique_del_ptr<TextureAtlasLayout::Allocation>> slots {};

    for (int32_t i {0}; i < 3; i++) {
        auto [page, slot, pos] {manager.FindAtlasPlace(AtlasType::MeshTextures, quarter)};
        ignore_unused(pos);
        CHECK(page == mesh_page);
        slots.emplace_back(std::move(slot));
    }

    auto [next_page, next_slot, next_pos] {manager.FindAtlasPlace(AtlasType::MeshTextures, {1, 1})};
    ignore_unused(next_slot, next_pos);
    CHECK(next_page != mesh_page);
    CHECK(next_page->GetSize() == mesh_page_size);
}

TEST_CASE("TextureAtlasLayoutPacksOverlappingMaximalFreeRectangles")
{
    TextureAtlasLayout layout {{10, 10}};

    auto square {layout.Allocate({6, 6})};
    auto tall {layout.Allocate({4, 10})};

    REQUIRE(square);
    REQUIRE(tall);
    CHECK(square->GetPosition() == ipos32 {0, 0});
    CHECK(tall->GetPosition() == ipos32 {6, 0});
    CHECK(layout.GetUsedArea() == 76);
    CHECK_FALSE(layout.IsEmpty());
}

TEST_CASE("TextureAtlasLayoutRestoresReleasedCrossingSpace")
{
    TextureAtlasLayout layout {{10, 10}};
    auto square {layout.Allocate({6, 6})};
    auto tall {layout.Allocate({4, 10})};

    REQUIRE(square);
    REQUIRE(tall);
    ipos32 stable_square_position {square->GetPosition()};
    tall.reset();

    auto bottom {layout.Allocate({10, 4})};

    REQUIRE(bottom);
    CHECK(bottom->GetPosition() == ipos32 {0, 6});
    CHECK(square->GetPosition() == stable_square_position);
    CHECK(layout.GetUsedArea() == 76);
}

TEST_CASE("TextureAtlasLayoutReusesInteriorSpaceAfterChurn")
{
    TextureAtlasLayout layout {{6, 6}};
    vector<unique_del_nptr<TextureAtlasLayout::Allocation>> allocations {};

    for (size_t i {0}; i < 9; i++) {
        auto allocation {layout.Allocate({2, 2})};
        REQUIRE(allocation);
        allocations.emplace_back(std::move(allocation));
    }

    auto center_it {std::find_if(allocations.begin(), allocations.end(), [](const auto& allocation) noexcept { return allocation->GetPosition() == ipos32 {2, 2}; })};
    REQUIRE(center_it != allocations.end());
    SpriteMeshData mesh {};
    (*center_it)->SetSpriteMesh(&mesh);
    nptr<TextureAtlasLayout::Allocation> released_record {center_it->as_nptr()};
    center_it->reset();

    auto replacement {layout.Allocate({2, 2})};

    REQUIRE(replacement);
    CHECK(replacement.as_nptr() == released_record);
    CHECK(replacement->GetPosition() == ipos32 {2, 2});
    CHECK_FALSE(replacement->GetSpriteMesh());
}

TEST_CASE("TextureAtlasLayoutReleaseOrderIsDeterministic")
{
    auto run {[](bool reverse_release) -> ipos32 {
        TextureAtlasLayout layout {{10, 10}};
        auto first {layout.Allocate({4, 4})};
        auto second {layout.Allocate({6, 4})};
        auto live {layout.Allocate({10, 6})};

        FO_STRONG_ASSERT(first && second && live, "Texture atlas determinism fixture must fit");

        if (reverse_release) {
            second.reset();
            first.reset();
        }
        else {
            first.reset();
            second.reset();
        }

        auto replacement {layout.Allocate({10, 4})};
        FO_STRONG_ASSERT(replacement, "Texture atlas determinism replacement must fit");
        return replacement->GetPosition();
    }};

    CHECK(run(false) == ipos32 {0, 0});
    CHECK(run(true) == ipos32 {0, 0});
}

TEST_CASE("TextureAtlasLayoutFullyRestoresReleasedAtlas")
{
    TextureAtlasLayout layout {{10, 10}};
    auto first {layout.Allocate({6, 6})};
    auto second {layout.Allocate({4, 10})};

    REQUIRE(first);
    REQUIRE(second);
    first.reset();
    second.reset();
    CHECK(layout.IsEmpty());
    CHECK(layout.GetUsedArea() == 0);

    auto full {layout.Allocate({10, 10})};

    REQUIRE(full);
    CHECK(full->GetPosition() == ipos32 {0, 0});
    CHECK(full->GetSize() == isize32 {10, 10});
}

TEST_CASE("TextureAtlasLayoutNeverOverlapsLiveAllocations")
{
    TextureAtlasLayout layout {{16, 16}};
    const isize32 sizes[] {{5, 7}, {4, 9}, {7, 3}, {3, 6}, {2, 8}, {5, 4}, {4, 4}, {2, 5}};
    vector<unique_del_nptr<TextureAtlasLayout::Allocation>> allocations {};
    nptr<TextureAtlasLayout::Allocation> first_observer {};
    ipos32 first_position {};

    auto validate {[&layout, &allocations] {
        vector<uint8_t> occupancy {vector<uint8_t>(16 * 16)};
        size_t live_area {0};

        for (const auto& allocation : allocations) {
            if (!allocation) {
                continue;
            }

            ipos32 pos {allocation->GetPosition()};
            isize32 size {allocation->GetSize()};
            REQUIRE(pos.x >= 0);
            REQUIRE(pos.y >= 0);
            REQUIRE(pos.x + size.width <= layout.GetSize().width);
            REQUIRE(pos.y + size.height <= layout.GetSize().height);
            live_area += numeric_cast<size_t>(size.width) * numeric_cast<size_t>(size.height);

            for (int32_t y {pos.y}; y < pos.y + size.height; y++) {
                for (int32_t x {pos.x}; x < pos.x + size.width; x++) {
                    size_t index {numeric_cast<size_t>(y) * numeric_cast<size_t>(layout.GetSize().width) + numeric_cast<size_t>(x)};
                    CHECK(occupancy[index] == 0);
                    occupancy[index] = 1;
                }
            }
        }

        CHECK(layout.GetUsedArea() == live_area);
    }};

    for (isize32 size : sizes) {
        auto allocation {layout.Allocate(size)};
        if (allocation) {
            allocations.emplace_back(std::move(allocation));

            if (!first_observer) {
                first_observer = allocations.back().as_nptr();
                first_position = first_observer->GetPosition();
            }

            validate();
            CHECK(first_observer == allocations.front().as_nptr());
            CHECK(first_observer->GetPosition() == first_position);
        }
    }

    REQUIRE(allocations.size() >= 5);
    allocations[1].reset();
    validate();
    allocations[3].reset();
    validate();

    if (auto replacement {layout.Allocate({4, 6})}) {
        allocations.emplace_back(std::move(replacement));
    }

    validate();
    CHECK(first_observer == allocations.front().as_nptr());
    CHECK(first_observer->GetPosition() == first_position);
}

TEST_CASE("TextureAtlasLayoutClearsReleasedMeshObserver")
{
    TextureAtlasLayout layout {{6, 6}};
    auto allocation {layout.Allocate({6, 6})};
    REQUIRE(allocation);
    nptr<TextureAtlasLayout::Allocation> observer {allocation.as_nptr()};
    SpriteMeshData mesh {};

    allocation->SetSpriteMesh(&mesh);
    REQUIRE(allocation->GetSpriteMesh());
    allocation.reset();

    CHECK_FALSE(observer->IsActive());
    CHECK_FALSE(observer->GetSpriteMesh());
}

TEST_CASE("TextureAtlasLayoutDumpOverlayDrawsMeshGeometry")
{
    isize32 atlas_size {6, 6};
    ucolor background {0, 0, 0, 255};
    vector<ucolor> pixels {vector<ucolor>(numeric_cast<size_t>(atlas_size.width) * numeric_cast<size_t>(atlas_size.height), background)};
    TextureAtlasLayout layout {atlas_size};
    auto allocation {layout.Allocate(atlas_size)};
    REQUIRE(allocation);
    SpriteMeshData mesh {
        .Vertices = {{0, 0}, {4, 0}, {0, 4}},
        .Indices = {0, 1, 2},
    };
    allocation->SetSpriteMesh(&mesh);

    layout.DrawDumpOverlay(pixels);

    auto pixel {[&pixels, atlas_size](int32_t x, int32_t y) -> ucolor { return pixels[numeric_cast<size_t>(y) * numeric_cast<size_t>(atlas_size.width) + numeric_cast<size_t>(x)]; }};
    CHECK(pixel(1, 1) == ucolor {0, 255, 255, 255});
    CHECK(pixel(5, 1) == ucolor {0, 255, 255, 255});
    CHECK(pixel(1, 5) == ucolor {0, 255, 255, 255});
    CHECK(pixel(3, 1) == ucolor {255, 0, 255, 255});
    CHECK(pixel(3, 3) == ucolor {255, 0, 255, 255});
    CHECK(pixel(2, 2) == background);
}

TEST_CASE("TextureAtlasLayoutDumpOverlayDistinguishesQuadAndEmptyGeometry")
{
    isize32 atlas_size {6, 6};
    ucolor background {0, 0, 0, 255};

    TextureAtlasLayout quad_layout {atlas_size};
    auto quad {quad_layout.Allocate(atlas_size)};
    REQUIRE(quad);
    vector<ucolor> quad_pixels {vector<ucolor>(numeric_cast<size_t>(atlas_size.width) * numeric_cast<size_t>(atlas_size.height), background)};
    quad_layout.DrawDumpOverlay(quad_pixels);
    CHECK(quad_pixels[numeric_cast<size_t>(1 * atlas_size.width + 3)] == ucolor {255, 255, 0, 255});
    CHECK(quad_pixels[numeric_cast<size_t>(3 * atlas_size.width + 3)] == background);

    TextureAtlasLayout empty_layout {atlas_size};
    auto empty {empty_layout.Allocate(atlas_size)};
    REQUIRE(empty);
    SpriteMeshData empty_mesh {};
    empty->SetSpriteMesh(&empty_mesh);
    vector<ucolor> empty_pixels {vector<ucolor>(numeric_cast<size_t>(atlas_size.width) * numeric_cast<size_t>(atlas_size.height), background)};
    empty_layout.DrawDumpOverlay(empty_pixels);
    CHECK(empty_pixels[numeric_cast<size_t>(3 * atlas_size.width + 3)] == ucolor {255, 0, 0, 255});
    CHECK(empty_pixels[numeric_cast<size_t>(1 * atlas_size.width + 3)] == background);
}

// Representative runtime sprite corpus, shared by the always-on packing efficiency gate and the hidden benchmark
static auto MakeAtlasCorpus() -> vector<isize32>
{
    vector<isize32> corpus {};
    corpus.reserve(768);
    uint32_t random_state {0x7A11A5u};

    for (size_t i {0}; i < 768; i++) {
        random_state = random_state * 1664525u + 1013904223u;
        int32_t width {24 + numeric_cast<int32_t>(random_state % 489u)};
        random_state = random_state * 1664525u + 1013904223u;
        int32_t height {24 + numeric_cast<int32_t>(random_state % 745u)};
        corpus.emplace_back(width + 2, height + 2);
    }

    return corpus;
}

// Packs the corpus the way the runtime atlas filler does and returns the resulting atlas page count
static auto RunAtlasCorpus(const vector<isize32>& corpus, bool churn) -> size_t
{
    constexpr isize32 atlas_size {2048, 8192};
    vector<unique_ptr<TextureAtlasLayout>> layouts {};
    vector<unique_del_nptr<TextureAtlasLayout::Allocation>> allocations {};

    auto allocate {[&layouts, &allocations, atlas_size](isize32 size) {
        nptr<TextureAtlasLayout> best_layout {};
        optional<TextureAtlasLayout::FitScore> best_fit {};

        for (auto& layout : layouts) {
            optional<TextureAtlasLayout::FitScore> fit {layout->FindBestFitScore(size)};
            if (!fit) {
                continue;
            }

            auto fit_key {std::tie(fit->ShortSideFit, fit->LongSideFit, fit->AreaWaste)};

            if (!best_fit) {
                best_layout = layout;
                best_fit = fit;
            }
            else {
                auto best_key {std::tie(best_fit->ShortSideFit, best_fit->LongSideFit, best_fit->AreaWaste)};
                if (fit_key < best_key) {
                    best_layout = layout;
                    best_fit = fit;
                }
            }
        }

        if (!best_layout) {
            layouts.emplace_back(safe_alloc::make_unique<TextureAtlasLayout>(atlas_size));
            best_layout = layouts.back();
        }

        auto allocation {best_layout->Allocate(size)};
        FO_STRONG_ASSERT(allocation, "Texture atlas corpus rectangle must fit a new page", size);
        allocations.emplace_back(std::move(allocation));
    }};

    for (isize32 size : corpus) {
        allocate(size);
    }

    if (churn) {
        for (size_t i {0}; i < allocations.size(); i += 3) {
            allocations[i].reset();
        }
        for (size_t i {0}; i < corpus.size() / 3; i++) {
            allocate({corpus[i].height, corpus[i].width});
        }
    }

    return layouts.size();
}

// The client's real load is ~1000 small frames on one page, each re-placed as its animation advances; free-list
// cost scales with the per-page working set, so a setting can win on the corpus above and lose here
static auto RunAtlasProductionChurn(size_t churn_allocations) -> size_t
{
    constexpr isize32 atlas_size {2048, 2048};
    constexpr size_t live_target {1000};

    auto layout {safe_alloc::make_unique<TextureAtlasLayout>(atlas_size)};
    vector<unique_del_nptr<TextureAtlasLayout::Allocation>> live {};
    uint32_t random_state {0x5EED17u};

    auto next_size {[&random_state]() -> isize32 {
        random_state = random_state * 1664525u + 1013904223u;
        int32_t width {32 + numeric_cast<int32_t>(random_state % 32u)};
        random_state = random_state * 1664525u + 1013904223u;
        int32_t height {32 + numeric_cast<int32_t>(random_state % 32u)};
        return {width, height};
    }};

    while (live.size() < live_target) {
        auto allocation {layout->Allocate(next_size())};

        if (!allocation) {
            break;
        }

        live.emplace_back(std::move(allocation));
    }

    FO_STRONG_ASSERT(live.size() == live_target, "Production churn fixture must reach its working set", live.size());

    for (size_t i {0}; i < churn_allocations; i++) {
        random_state = random_state * 1664525u + 1013904223u;
        size_t victim {random_state % live.size()};
        live[victim].reset();
        live[victim] = layout->Allocate(next_size());
        FO_STRONG_ASSERT(live[victim], "Production churn fixture must keep its working set placed", i);
    }

    return layout->GetPruneCount();
}

// Pins the prune rate, which is host-independent, rather than the time it takes; the bound separates regimes
// rather than tuning, so a failure reads as the trigger no longer making progress
TEST_CASE("TextureAtlasLayoutPruningStaysRareUnderProductionChurn", "[texture-atlas]")
{
    constexpr size_t churn_allocations {4000};

    size_t prune_count {RunAtlasProductionChurn(churn_allocations)};
    CAPTURE(prune_count);
    CHECK(prune_count * 2 < churn_allocations);
}

TEST_CASE("TextureAtlasLayoutPackingEfficiency", "[texture-atlas]")
{
    vector<isize32> corpus {MakeAtlasCorpus()};

    size_t packed_pages {RunAtlasCorpus(corpus, false)};
    CAPTURE(packed_pages);
    CHECK(packed_pages <= 6);

    // Churn must not cost a page: releases do not coalesce, so placements come from a list drifted off the exact
    // maximal set
    size_t churned_pages {RunAtlasCorpus(corpus, true)};
    CAPTURE(churned_pages);
    CHECK(churned_pages <= 6);
}

// The drift from non-coalescing releases must be self-limiting, since a placement miss rebuilds the exact set;
// the churn runs far past where a leak would show, pinning both page growth and space recovery
TEST_CASE("TextureAtlasLayoutSustainedChurnDoesNotDegrade", "[texture-atlas]")
{
    constexpr isize32 atlas_size {2048, 2048};
    constexpr size_t rounds {400};
    constexpr size_t live_target {96};

    auto layout {safe_alloc::make_unique<TextureAtlasLayout>(atlas_size)};
    vector<unique_del_nptr<TextureAtlasLayout::Allocation>> live {};
    uint32_t random_state {0xC0FFEEu};
    size_t rejected {0};

    auto next_size {[&random_state]() -> isize32 {
        random_state = random_state * 1664525u + 1013904223u;
        int32_t width {24 + numeric_cast<int32_t>(random_state % 200u)};
        random_state = random_state * 1664525u + 1013904223u;
        int32_t height {24 + numeric_cast<int32_t>(random_state % 200u)};
        return {width, height};
    }};

    // Fill to the working set, then churn: release a slot and allocate a differently sized replacement,
    // which is the pattern that fragments the free list without changing the live count
    while (live.size() < live_target) {
        auto allocation {layout->Allocate(next_size())};

        if (!allocation) {
            break;
        }

        live.emplace_back(std::move(allocation));
    }

    REQUIRE(live.size() == live_target);
    size_t live_after_fill {live.size()};

    for (size_t round {0}; round < rounds; round++) {
        random_state = random_state * 1664525u + 1013904223u;
        size_t victim {random_state % live.size()};
        live[victim].reset();

        auto replacement {layout->Allocate(next_size())};

        if (replacement) {
            live[victim] = std::move(replacement);
        }
        else {
            rejected++;
            live[victim] = layout->Allocate({24, 24});
        }
    }

    // A single page absorbed the whole run: fragmentation never made the atlas claim to be full, which
    // is what keeps same-type art on one page and therefore one draw call
    CAPTURE(rejected);
    CHECK(rejected == 0);

    size_t live_after_churn {0};

    for (const auto& allocation : live) {
        if (allocation) {
            live_after_churn++;
        }
    }

    CAPTURE(live_after_fill);
    CAPTURE(live_after_churn);
    CHECK(live_after_churn == live_after_fill);

    // Releasing everything must return the atlas to pristine: a full-page allocation has to succeed,
    // which only holds if the freed slots were genuinely reclaimed and coalesced rather than lost
    live.clear();

    auto whole_page {layout->Allocate(atlas_size)};
    CHECK(whole_page);
}

TEST_CASE("TextureAtlasLayoutPerformance", "[!benchmark][texture-atlas]")
{
    vector<isize32> corpus {MakeAtlasCorpus()};

    BENCHMARK("Pack representative runtime sprite corpus")
    {
        return RunAtlasCorpus(corpus, false);
    };

    BENCHMARK("Pack and refill after runtime churn")
    {
        return RunAtlasCorpus(corpus, true);
    };

    // Enough churn to cross the prune threshold several times, so the sample includes both the cheap
    // allocations and the periodic prune they pay for
    BENCHMARK("Sustained churn at a production working set")
    {
        return RunAtlasProductionChurn(4000);
    };
}

FO_END_NAMESPACE
