// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "Application.h"
#include "Client.h"
#include "CritterHexView.h"
#include "ItemFootprint.h"
#include "MapLightCalculation.h"
#include "MapView.h"
#include "Test_BakerHelpers.h"

FO_BEGIN_NAMESPACE

auto Client_Item_GetSpriteOffset(ptr<ItemView> self) -> ipos32;
auto Client_Item_GetSpriteMapAnchor(ptr<ItemView> self, mpos hex, ipos32 localOffset, ipos32& mapOffset, float32_t& depthOffset) -> bool;
auto Client_Map_GetItems(ptr<MapView> self) -> vector<ptr<ItemView>>;
auto Client_Map_GetItem(ptr<MapView> self, ident_t item_id) -> nptr<ItemView>;
auto Client_Map_GetVisibleItemOnHex(ptr<MapView> self, ident_t item_id, mpos hex) -> nptr<ItemView>;
auto Client_Map_GetItemsOnHex(ptr<MapView> self, mpos hex) -> vector<ptr<ItemView>>;
auto Client_Map_GetCritterAtScreenPos(ptr<MapView> self, ipos32 pos, int32_t extraRange) -> nptr<CritterView>;
auto Client_Map_GetCrittersAtScreenPos(ptr<MapView> self, ipos32 pos, int32_t extraRange) -> vector<ptr<CritterView>>;
void Client_Game_SetEffect(ptr<ClientEngine> client, EffectType effectType, int64_t effectSubtype, string_view effectPath);

namespace
{
    auto MakeMapViewHitTestResources() -> FileSystem
    {
        auto metadata {BakerTests::MakeEmptyMetadataBlob()};
        auto compiler_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("MapViewHitTestCompiler")};
        compiler_source->AddFile("Metadata.fometa-client", metadata);
        FileSystem compiler_resources {};
        compiler_resources.AddCustomSource(std::move(compiler_source));
        BakerClientEngine proto_engine {compiler_resources};
        auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("MapViewHitTestRuntime")};
        source->AddFile("Metadata.fometa-client", metadata);
#if FO_ANGELSCRIPT_SCRIPTING
        source->AddFile("MapViewHitTest.fos-bin-client", BakerTests::CompileInlineScripts(&proto_engine, "MapViewHitTestScripts", {{"Scripts/MapViewHitTest.fos", "void HitTestFixtureEntry() {}"}}, [](string_view message) { FAIL(message); }));
#endif
        vector<pair<string, function<void(ProtoMap&)>>> maps {};
        maps.emplace_back("HitTestMap", [](ProtoMap& proto) { proto.SetSize(msize {20, 20}); });
        source->AddFile("HitTestMap.fopro-bin-client", BakerTests::MakeMultiProtoResourceBlob<ProtoMap>(proto_engine, proto_engine.Hashes.to_hashed_string("Map"), maps));
        vector<pair<string, function<void(ProtoCritter&)>>> critters {};
        critters.emplace_back("HitTestCritter", [](ProtoCritter&) { });
        critters.emplace_back("HitTestBigCritter", [](ProtoCritter& proto) { proto.SetMultihex(1); });
        source->AddFile("HitTestCritter.fopro-bin-client", BakerTests::MakeMultiProtoResourceBlob<ProtoCritter>(proto_engine, proto_engine.Hashes.to_hashed_string("Critter"), critters));
        vector<pair<string, function<void(ProtoItem&)>>> items {};
        items.emplace_back("HitTestWall", [&proto_engine](ProtoItem& proto) {
            proto.SetIsWall(true);
            proto.SetPicMap(proto_engine.Hashes.to_hashed_string("HitTest.png"));
        });
        items.emplace_back("HitTestMeshWall", [&proto_engine](ProtoItem& proto) {
            proto.SetIsWall(true);
            proto.SetPicMap(proto_engine.Hashes.to_hashed_string("HitTest.png"));
            proto.SetMultihexMesh(vector<mpos> {{8, 8}, {10, 8}, {10, 10}});
            proto.SetDrawMultihexMesh(true);
        });
        items.emplace_back("HitTestPhysicalMeshWall", [&proto_engine](ProtoItem& proto) {
            proto.SetIsWall(true);
            proto.SetPicMap(proto_engine.Hashes.to_hashed_string("HitTest.png"));
            proto.SetMultihexMesh(vector<mpos> {{8, 8}, {10, 8}, {10, 10}});
            proto.SetDrawMultihexMesh(false);
        });
        items.emplace_back("HitTestFloor", [&proto_engine](ProtoItem& proto) {
            proto.SetIsTile(true);
            proto.SetPicMap(proto_engine.Hashes.to_hashed_string("HitTest.png"));
        });
        items.emplace_back("HitTestRoof", [&proto_engine](ProtoItem& proto) {
            proto.SetIsTile(true);
            proto.SetIsRoofTile(true);
            proto.SetNoBlock(true);
            proto.SetPicMap(proto_engine.Hashes.to_hashed_string("HitTest.png"));
        });
        items.emplace_back("HitTestFlatStatic", [&proto_engine](ProtoItem& proto) {
            proto.SetDrawFlatten(true);
            proto.SetPicMap(proto_engine.Hashes.to_hashed_string("HitTest.png"));
        });
        items.emplace_back("HitTestStanding", [&proto_engine](ProtoItem& proto) { proto.SetPicMap(proto_engine.Hashes.to_hashed_string("HitTest.png")); });
        items.emplace_back("HitTestAngleItem", [&proto_engine](ProtoItem& proto) {
            proto.SetPicMap(proto_engine.Hashes.to_hashed_string(BakerTests::ANGLE_SPRITE_PATH));
            proto.SetDir(mdir {150});
            proto.SetOffset(ipos16 {3, 5});
        });
        items.emplace_back("HitTestAngleMover", [&proto_engine](ProtoItem& proto) {
            proto.SetPicMap(proto_engine.Hashes.to_hashed_string(BakerTests::ANGLE_SPRITE_PATH));
            proto.SetDir(mdir {150});
        });
        items.emplace_back("HitTestStripBench", [&proto_engine](ProtoItem& proto) { proto.SetPicMap(proto_engine.Hashes.to_hashed_string(BakerTests::STRIP_SPRITE_PATH)); });
        items.emplace_back("HitTestStripWideBench", [&proto_engine](ProtoItem& proto) { proto.SetPicMap(proto_engine.Hashes.to_hashed_string(BakerTests::WIDE_STRIP_SPRITE_PATH)); });
        items.emplace_back("HitTestStripBenchSouthEast", [&proto_engine](ProtoItem& proto) {
            proto.SetPicMap(proto_engine.Hashes.to_hashed_string(BakerTests::STRIP_SPRITE_PATH));
            proto.SetDir(mdir {60});
        });
        source->AddFile("HitTestItems.fopro-bin-client", BakerTests::MakeMultiProtoResourceBlob<ProtoItem>(proto_engine, proto_engine.Hashes.to_hashed_string("Item"), items));
        source->AddFile("HitTest.png", BakerTests::MakeMinimalBakedSprite(32, 16));
        source->AddFile("HitTestWide.png", BakerTests::MakeMinimalBakedSprite(96, 16));
        source->AddDefaultFont();

        for (auto& [path, data] : BakerTests::MakeAngleSpriteResources()) {
            source->AddFile(path, std::move(data));
        }

        for (auto& [path, data] : BakerTests::MakeStripSpriteResources()) {
            source->AddFile(path, std::move(data));
        }

        for (string_view name : {"ImGui_Default", "2D_Default", "2D_NoDepth", "Primitive_Default", "Primitive_Light", "Primitive_Fog", "Flush_RenderTarget", "Flush_Primitive", "Flush_Map", "Flush_Light", "Flush_Fog", "3D_Skinned", "ModelShadow_Blur", "Test_ItemEffect"}) {
            source->AddFile(strex("Effects/{}.fofx", name).str(), "[Effect]\nPasses = 1\n");
            source->AddFile(strex("Effects/{}.fofx-1-info", name).str(), "[EffectInfo]\n");
        }

        FileSystem resources {};
        resources.AddCustomSource(std::move(source));
        return resources;
    }
}

TEST_CASE("ItemSpriteEffectFollowsThePropertyAndEntityEffectsAreRefused")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedClientSettings(settings);
    BakerTests::OverrideSetting(settings.Common.Packaged, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
    auto client {safe_alloc::make_refcounted<ClientEngine>(&settings, MakeMapViewHitTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("HitTestMap")), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    map->EnableMapperMode();
    ptr<ItemHexView> item {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestStanding"), mpos {8, 8}, nullptr)};
    map->InstantScrollTo(mpos {8, 8});
    map->RebuildMap();
    REQUIRE(item->IsMapSpriteVisible());
    CHECK_FALSE(item->GetDrawEffectOverride());
    CHECK_FALSE(item->GetMapSprite()->GetDrawEffectOverride());

    hstring effect_path {client->Hashes.to_hashed_string("Effects/Test_ItemEffect.fofx")};
    auto expected {client->EffectMngr.LoadEffect(EffectUsage::QuadSprite, effect_path.as_str())};
    REQUIRE(expected);

    SECTION("ChangingThePropertyRebindsTheLiveMapSprite")
    {
        item->SetSpriteEffect(effect_path);
        CHECK(item->GetDrawEffectOverride() == expected);
        CHECK(item->GetMapSprite()->GetDrawEffectOverride() == expected);
        CHECK(item->GetResolvedDrawEffect() == expected);

        item->SetSpriteEffect(hstring {});
        CHECK_FALSE(item->GetDrawEffectOverride());
        CHECK_FALSE(item->GetMapSprite()->GetDrawEffectOverride());
    }

    SECTION("OnlyTheSharedSlotCanBeRebound")
    {
        CHECK_THROWS_AS(Client_Game_SetEffect(client, EffectType::GenericSprite, 5, ""), ScriptException);
        CHECK_THROWS_AS(Client_Game_SetEffect(client, EffectType::CritterSprite, 5, "Effects/Test_ItemEffect.fofx"), ScriptException);
        CHECK_NOTHROW(Client_Game_SetEffect(client, EffectType::GenericSprite, 0, ""));
        CHECK_FALSE(item->GetDrawEffectOverride());
    }
}

TEST_CASE("MapViewItemHitTestingCanSelectTransparentEggOccluders")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedClientSettings(settings);
    BakerTests::OverrideSetting(settings.Common.Packaged, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
    auto client {safe_alloc::make_refcounted<ClientEngine>(&settings, MakeMapViewHitTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("HitTestMap")), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    map->EnableMapperMode();
    ptr<ItemHexView> floor {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestFloor"), mpos {8, 8}, nullptr)};
    ptr<ItemHexView> wall {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestWall"), mpos {8, 8}, nullptr)};
    map->InstantScrollTo(mpos {8, 8});
    map->RebuildMap();
    REQUIRE(wall->IsMapSpriteVisible());
    REQUIRE(floor->IsMapSpriteVisible());

    ptr<MapSprite> wall_sprite {wall->GetMapSprite()};
    wall_sprite->SetEggAppearence(EggAppearenceType::Always);
    wall_sprite->SetEggStructure(true);
    irect32 rect {wall_sprite->GetDrawRect()};
    ipos32 pixel {map->MapToScreenPos({rect.x + rect.width / 2, rect.y + rect.height / 2})};
    bool item_egg {false};
    CHECK(map->GetItemAtScreen(pixel, item_egg, 0, true).first == wall);

    map->SetTransparentEgg(TransparentEggSlot::Secondary, mpos {8, 8}, ipos32 {0, 0}, isize32 {128, 128}, TransparentEggTarget::Structure, false);
    CHECK(map->GetItemAtScreen(pixel, item_egg, 0, true).first == floor);
    CHECK_FALSE(item_egg);
    CHECK(map->GetEntityAtScreen(pixel, 0, true).first == floor);
    CHECK(map->GetItemAtScreen(pixel, item_egg, 0, true, true).first == wall);
    CHECK_FALSE(item_egg);
    CHECK(map->GetEntityAtScreen(pixel, 0, true, true).first == wall);
    CHECK_FALSE(map->GetEntityAtScreen(ipos32 {-10000, -10000}, 0, true, true).first);
    map->ClearTransparentEgg(TransparentEggSlot::Secondary);
    CHECK(map->GetEntityAtScreen(pixel, 0, true).first == wall);

    SECTION("TransparentItemRemainsAvailableToEffectsButNotHitTesting")
    {
        BakerTests::OverrideSetting(settings.View.FadingDuration, 0);
        wall->SetTargetAlpha(0);
        wall->RefreshSprite();

        CHECK_FALSE(wall->GetMapSprite()->IsHidden());
        CHECK_FALSE(wall->IsMapSpriteVisible());
        CHECK_FALSE(wall->IsMapSpriteVisibleAtHex(wall_sprite->GetHex()));
        CHECK(map->GetEntityAtScreen(pixel, 0, true).first == floor);

        wall->SetTargetAlpha(255);
        CHECK(wall->IsMapSpriteVisible());
        CHECK(wall->IsMapSpriteVisibleAtHex(wall_sprite->GetHex()));
        CHECK(map->GetEntityAtScreen(pixel, 0, true).first == wall);
    }

    SECTION("BoundedViewFiltersStaticItemsAndScreenQueries")
    {
        ipos32 edge {8, 8};
        GeometryHelper::MoveHexByDirUnsafe(edge, hdir::East);
        GeometryHelper::MoveHexByDirUnsafe(edge, hdir::East);
        mpos edge_hex {map->GetSize().from_raw_pos(edge)};
        GeometryHelper::MoveHexByDirUnsafe(edge, hdir::East);
        mpos outside_hex {map->GetSize().from_raw_pos(edge)};
        ptr<ItemHexView> outside {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestFloor"), outside_hex, nullptr)};
        map->SetViewArea(mpos {8, 8}, 2);
        CHECK(map->IsHexInViewArea(edge_hex));
        CHECK_FALSE(map->IsHexInViewArea(outside_hex));
        CHECK(Client_Map_GetItems(map).size() == 2);
        CHECK_FALSE(Client_Map_GetItem(map, outside->GetId()));
        CHECK(Client_Map_GetItemsOnHex(map, outside_hex).empty());
        map->RebuildMap();
        auto outside_sprite {outside->GetMapSprite()};
        irect32 outside_rect {outside_sprite->GetDrawRect()};
        ipos32 outside_pixel {map->MapToScreenPos({outside_rect.x + outside_rect.width / 2, outside_rect.y + outside_rect.height / 2})};
        CHECK_FALSE(map->GetEntityAtScreen(outside_pixel, 0, false).first);
        mpos hit_hex {};
        CHECK_FALSE(map->GetHexAtScreen(outside_pixel, hit_hex, nullptr));
        map->SetScreenSize(isize32 {1024, 768});
        CHECK_FALSE(map->IsHexInViewArea(outside_hex));
        CHECK(Client_Map_GetItems(map).size() == 2);
        map->SetViewArea(mpos {8, 8}, 0);
        CHECK(Client_Map_GetItems(map).size() == 3);
        CHECK(Client_Map_GetItem(map, outside->GetId()) == outside);
    }

    SECTION("BoundedViewRespectsAuthoredScrollArea")
    {
        constexpr int32_t scroll_area_height = (240 + GameSettings::MAP_HEX_LINE_HEIGHT - 1) / GameSettings::MAP_HEX_LINE_HEIGHT;
        CHECK(scroll_area_height * GameSettings::MAP_HEX_LINE_HEIGHT >= 240);

        map->SetScrollAxialArea(irect32 {0, 0, 38, scroll_area_height});
        map->SetScrollCheck(true);
        auto check_viewport {[&map](isize32 size) {
            fpos32 viewport_origin {fpos32(GeometryHelper::GetHexPos(map->GetScreenRawHex())) + map->GetScrollOffset()};
            fpos32 viewport_end {viewport_origin + fpos32(numeric_cast<float32_t>(size.width), numeric_cast<float32_t>(size.height)) / map->GetSpritesZoom()};
            CHECK(viewport_origin.x >= GameSettings::MAP_HEX_WIDTH - 0.01f);
            CHECK(viewport_origin.y >= GameSettings::MAP_HEX_LINE_HEIGHT - 0.01f);
            CHECK(viewport_end.x <= 20 * GameSettings::MAP_HEX_WIDTH + 0.01f);
            CHECK(viewport_end.y <= 21 * GameSettings::MAP_HEX_LINE_HEIGHT + 0.01f);
        }};

        for (mpos focus : {mpos {1, 1}, mpos {18, 18}}) {
            CAPTURE(focus);
            map->SetViewArea(focus, 0);
            map->SetScreenSize(isize32 {320, 200});
            map->InstantZoom(1.0f, {0.5f, 0.5f});
            map->InstantScrollTo(focus);
            ipos32 ordinary_focus_pixel {map->MapToScreenPos(map->GetHexMapPos(focus))};
            check_viewport({320, 200});
            map->SetViewArea(focus, 2);
            CHECK(map->MapToScreenPos(map->GetHexMapPos(focus)) == ordinary_focus_pixel);
            check_viewport({320, 200});
            map->InstantScrollTo(focus);
            check_viewport({320, 200});
            map->InstantScroll(fpos32 {-1000.0f, -1000.0f});
            check_viewport({320, 200});
            map->InstantScroll(fpos32 {1000.0f, 1000.0f});
            check_viewport({320, 200});
            map->SetScreenSize(isize32 {480, 220});
            check_viewport({480, 220});
            map->InstantZoom(2.0f, {0.5f, 0.5f});
            map->InstantScrollTo(focus);
            check_viewport({480, 220});
            map->InstantZoom(1.0f, {0.5f, 0.5f});
            map->InstantScrollTo(focus);
            check_viewport({480, 220});
            CHECK(map->IsHexInViewArea(focus));
            CHECK_FALSE(map->IsHexInViewArea(mpos {8, 8}));
            CHECK(map->IsScrollCheck());
        }
    }

    SECTION("BoundedViewCanScrollWithoutMovingVisibility")
    {
        map->SetScrollAxialArea(irect32 {-38, 0, 76, 40});
        map->SetScrollCheck(true);
        map->SetViewArea(mpos {8, 8}, 2);
        auto camera_position {[&map]() { return fpos32(GeometryHelper::GetHexPos(map->GetScreenRawHex())) + map->GetScrollOffset(); }};
        fpos32 initial_position {camera_position()};
        map->ScrollToHex(mpos {12, 12}, {}, 10000, true);
        CHECK(map->IsAutoScrolling());
        map->SetManualScroll(ScrollDirection::Right);

        for (int32_t frame {0}; frame < 10; frame++) {
            coarse_sleep(std::chrono::milliseconds {10});
            client->GameTime.FrameAdvance(false);
            map->Process();
        }

        CHECK_FALSE(map->IsAutoScrolling());
        fpos32 scrolled_position {camera_position()};
        CHECK(scrolled_position.x > initial_position.x);
        map->SetManualScroll(ScrollDirection::None);

        for (int32_t frame {0}; frame < 10; frame++) {
            coarse_sleep(std::chrono::milliseconds {10});
            client->GameTime.FrameAdvance(false);
            map->Process();
        }

        CHECK(camera_position() == scrolled_position);
        CHECK(map->GetManualScrollSpeed() == client->Settings->Hex.ScrollSpeed);

        map->SetManualScrollSpeed(0);
        map->SetManualScroll(ScrollDirection::Right);

        for (int32_t frame {0}; frame < 10; frame++) {
            coarse_sleep(std::chrono::milliseconds {10});
            client->GameTime.FrameAdvance(false);
            map->Process();
        }

        CHECK(camera_position() == scrolled_position);
        map->SetManualScroll(ScrollDirection::None);
        map->SetManualScrollSpeed(client->Settings->Hex.ScrollSpeed);
        map->SetScreenSize(isize32 {480, 220});
        CHECK(camera_position() == scrolled_position);
        CHECK(map->IsHexInViewArea(mpos {8, 8}));
        CHECK_FALSE(map->IsHexInViewArea(mpos {12, 12}));
    }

    SECTION("AxialPixelScrollPreservesRequestedCameraTranslation")
    {
        map->SetScrollCheck(false);
        map->InstantZoom(1.0f, {0.5f, 0.5f});
        map->InstantScrollTo(mpos {8, 8});

        auto camera_position = [&map]() { return fpos32(GeometryHelper::GetHexPos(map->GetScreenRawHex())) + map->GetScrollOffset(); };
        constexpr int32_t horizontal_step = GameSettings::MAP_HEX_WIDTH;
        constexpr int32_t vertical_step = 2 * GameSettings::MAP_HEX_LINE_HEIGHT;
        constexpr array<ipos32, 5> displacements {{{0, 0}, {-horizontal_step, 0}, {horizontal_step, 0}, {0, -vertical_step}, {0, vertical_step}}};

        for (ipos32 delta : displacements) {
            fpos32 before = camera_position();

            map->InstantScroll(fpos32(delta));

            fpos32 after = camera_position();
            CAPTURE(delta.x, delta.y, before.x, before.y, after.x, after.y);
            CHECK(after.x == Catch::Approx(before.x + numeric_cast<float32_t>(delta.x)).margin(0.01f));
            CHECK(after.y == Catch::Approx(before.y + numeric_cast<float32_t>(delta.y)).margin(0.01f));
        }
    }
}

TEST_CASE("MapViewCameraMovesByWholeSteps")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedClientSettings(settings);
    BakerTests::OverrideSetting(settings.Common.Packaged, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
    BakerTests::OverrideSetting(settings.View.MapZoomEnabled, true);
    auto client {safe_alloc::make_refcounted<ClientEngine>(&settings, MakeMapViewHitTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("HitTestMap")), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    map->EnableMapperMode();
    auto camera_position {[&map]() { return fpos32(GeometryHelper::GetHexPos(map->GetScreenRawHex())) + map->GetScrollOffset(); }};
    map->InstantScrollTo(mpos {8, 8});
    fpos32 centered_position {camera_position()};

    SECTION("InstantScrollIgnoresTheRestOfThePreviousOne")
    {
        map->InstantScroll({13.0f, 7.0f});
        REQUIRE(camera_position() != centered_position);
        map->InstantScrollTo(mpos {8, 8});
        CHECK(camera_position() == centered_position);
    }

    SECTION("InstantScrollKeepsTheExtraOffset")
    {
        map->SetExtraScrollOffset({13.0f, 7.0f});
        fpos32 shifted_position {camera_position()};
        map->InstantScrollTo(mpos {8, 8});
        CHECK(camera_position() == shifted_position);
        map->SetExtraScrollOffset({});
        CHECK(camera_position() == centered_position);
    }

    SECTION("EveryScrollCentersOnTheHexVisualCenter")
    {
        constexpr mpos focus {10, 9};
        constexpr ipos32 hex_center {GameSettings::MAP_HEX_WIDTH / 2, GameSettings::MAP_HEX_HEIGHT / 2};

        for (isize32 screen_size : {isize32 {320, 200}, isize32 {333, 211}, isize32 {346, 218}, isize32 {350, 206}}) {
            for (float32_t zoom : {1.0f, 1.5f}) {
                CAPTURE(screen_size.width, screen_size.height, zoom);
                map->SetScreenSize(screen_size);
                map->ChangeZoom(zoom, {0.5f, 0.5f});
                map->InstantZoom(zoom, {0.5f, 0.5f});
                map->InstantScrollTo(mpos {8, 8});
                ipos32 screen_center {screen_size.width / 2, screen_size.height / 2};
                auto distance_to_center {[&](ipos32 hex_offset) {
                    ipos32 screen_pos {map->MapToScreenPos(map->GetHexMapPos(focus) + hex_center + hex_offset)};
                    return std::max(std::abs(screen_pos.x - screen_center.x), std::abs(screen_pos.y - screen_center.y));
                }};
                mpos center_hex {};

                map->InstantScrollTo(focus);
                CHECK(distance_to_center({}) <= 2);
                REQUIRE(map->GetHexAtScreen(screen_center, center_hex, nullptr));
                CHECK(center_hex == focus);

                map->InstantScrollTo(mpos {8, 8});
                map->ScrollToHex(focus, ipos16 {9, -5}, 10000, true);

                for (int32_t frame {0}; frame < 100 && map->IsAutoScrolling(); frame++) {
                    coarse_sleep(std::chrono::milliseconds {10});
                    client->GameTime.FrameAdvance(false);
                    map->Process();
                }

                CHECK_FALSE(map->IsAutoScrolling());
                CHECK(distance_to_center({9, -5}) <= 2);
            }
        }
    }

    SECTION("InstantScrollEndsTheAutomaticOne")
    {
        map->ScrollToHex(mpos {12, 12}, {}, 20, true);
        REQUIRE(map->IsAutoScrolling());
        map->InstantScrollTo(mpos {8, 8});
        CHECK_FALSE(map->IsAutoScrolling());
    }

    SECTION("LongFrameTakesEveryStepItCovers")
    {
        auto process_long_frame {[&]() {
            client->GameTime.FrameAdvance(false);
            coarse_sleep(std::chrono::milliseconds {110});
            client->GameTime.FrameAdvance(false);
            map->Process();
        }};

        // A frame takes at most ten 10 ms steps, and this one covers more of them on any machine
        map->SetManualScrollSpeed(1000);
        map->SetManualScroll(ScrollDirection::Right);
        process_long_frame();
        CHECK(std::abs(camera_position().x - centered_position.x - 100.0f) < 0.1f);
        map->SetManualScroll(ScrollDirection::None);

        // Easing covers a tenth of the rest at every step, so ten steps leave 0.9 to the tenth power of the way
        constexpr float32_t eased_share {0.6513f};
        map->InstantScrollTo(mpos {8, 8});
        map->ApplyScrollOffset({200, 0}, 100, true);
        process_long_frame();
        CHECK(map->IsAutoScrolling());
        CHECK(std::abs(camera_position().x - centered_position.x - 200.0f * eased_share) < 0.1f);

        map->ChangeZoom(2.0f, {0.5f, 0.5f});
        process_long_frame();
        CHECK(std::abs(map->GetSpritesZoom() - 1.0f - eased_share) < 0.001f);
    }
}

TEST_CASE("MapViewItemHitTestingHonoursTheHorizontalClip")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedClientSettings(settings);
    BakerTests::OverrideSetting(settings.Common.Packaged, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
    auto client {safe_alloc::make_refcounted<ClientEngine>(&settings, MakeMapViewHitTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("HitTestMap")), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    map->EnableMapperMode();
    ptr<ItemHexView> wall {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestWall"), mpos {8, 8}, nullptr)};
    map->InstantScrollTo(mpos {8, 8});
    map->RebuildMap();
    REQUIRE(wall->IsMapSpriteVisible());

    ptr<MapSprite> wall_sprite {wall->GetMapSprite()};
    irect32 rect {wall_sprite->GetDrawRect()};
    int32_t center_x {wall_sprite->GetHexOffset().x + wall_sprite->GetPHexOffset()->x};
    int32_t row_y {rect.y + rect.height / 2};
    ipos32 left_pixel {map->MapToScreenPos({center_x - 4, row_y})};
    ipos32 right_pixel {map->MapToScreenPos({center_x + 4, row_y})};
    ipos32 edge_pixel {map->MapToScreenPos({center_x, row_y})};
    bool item_egg {false};

    for (bool check_transparent : {false, true}) {
        CAPTURE(check_transparent);
        CHECK(map->GetItemAtScreen(left_pixel, item_egg, 0, check_transparent).first == wall);
        CHECK(map->GetItemAtScreen(right_pixel, item_egg, 0, check_transparent).first == wall);
    }

    wall_sprite->SetClipX(0, std::numeric_limits<int32_t>::max());

    for (bool check_transparent : {false, true}) {
        CAPTURE(check_transparent);
        CHECK_FALSE(map->GetItemAtScreen(left_pixel, item_egg, 0, check_transparent).first);
        CHECK(map->GetItemAtScreen(edge_pixel, item_egg, 0, check_transparent).first == wall);
        CHECK(map->GetItemAtScreen(right_pixel, item_egg, 0, check_transparent).first == wall);
    }

    wall_sprite->SetClipX(std::numeric_limits<int32_t>::min(), 0);

    for (bool check_transparent : {false, true}) {
        CAPTURE(check_transparent);
        CHECK(map->GetItemAtScreen(left_pixel, item_egg, 0, check_transparent).first == wall);
        CHECK_FALSE(map->GetItemAtScreen(edge_pixel, item_egg, 0, check_transparent).first);
        CHECK_FALSE(map->GetItemAtScreen(right_pixel, item_egg, 0, check_transparent).first);
    }

    // The click tolerance widens the full sprite rectangle only, never the strip
    CHECK_FALSE(map->GetItemAtScreen(right_pixel, item_egg, 8, true).first);
    CHECK_FALSE(map->GetItemAtScreen(right_pixel, item_egg, 8, false).first);
    CHECK(map->GetItemAtScreen(left_pixel, item_egg, 8, true).first == wall);

    wall_sprite->ResetClipX();
    CHECK(map->GetItemAtScreen(right_pixel, item_egg, 0, true).first == wall);
}

TEST_CASE("MapViewGeometryItemShiftsOnlyItsSpriteOffset")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedClientSettings(settings);
    BakerTests::OverrideSetting(settings.Common.Packaged, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
    auto client {safe_alloc::make_refcounted<ClientEngine>(&settings, MakeMapViewHitTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("HitTestMap")), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    map->EnableMapperMode();

    // The authored shift of angle 150 is {-4, 6}
    constexpr ipos32 screen_shift {-4, 6};

    SECTION("StaticItemShiftsTheSpriteButNotTheDepthRoot")
    {
        ptr<ItemHexView> item {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestAngleItem"), mpos {8, 8}, nullptr)};
        map->InstantScrollTo(mpos {8, 8});
        map->RebuildMap();
        REQUIRE(item->IsMapSpriteVisible());

        CHECK(item->GetSpriteOffset() == ipos32 {3 + screen_shift.x, 5 + screen_shift.y});
        CHECK(item->GetMapSprite()->GetRootOffset() == ipos32 {3, 5});
    }

    SECTION("MovingItemAppliesTheShiftOnceAndEndsLikeALegacyItem")
    {
        ptr<ItemHexView> moving {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestAngleMover"), mpos {8, 8}, nullptr)};
        ptr<ItemHexView> legacy {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestStanding"), mpos {8, 8}, nullptr)};
        map->InstantScrollTo(mpos {8, 8});
        map->RebuildMap();
        REQUIRE(moving->GetSpriteOffset() == screen_shift);
        REQUIRE(legacy->GetSpriteOffset() == ipos32 {});

        moving->MoveToHex(mpos {10, 8}, 100000.0f);
        legacy->MoveToHex(mpos {10, 8}, 100000.0f);
        REQUIRE(moving->IsMoving());
        REQUIRE(legacy->IsMoving());
        moving->RefreshOffs();
        CHECK(moving->GetSpriteOffset() == screen_shift);

        // One frame covers the whole path, so both items take the ordinary end-of-move path on the same final step
        coarse_sleep(std::chrono::milliseconds {1});
        client->GameTime.FrameAdvance(false);
        moving->Process();
        legacy->Process();

        REQUIRE_FALSE(moving->IsMoving());
        REQUIRE_FALSE(legacy->IsMoving());
        REQUIRE(moving->GetHex() == mpos {10, 8});
        REQUIRE(legacy->GetHex() == mpos {10, 8});

        ptr<ItemHexView> fresh {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestAngleMover"), mpos {10, 8}, nullptr)};
        ptr<ItemHexView> fresh_legacy {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestStanding"), mpos {10, 8}, nullptr)};
        CHECK(legacy->GetSpriteOffset() == fresh_legacy->GetSpriteOffset());
        CHECK(moving->GetSpriteOffset() == fresh->GetSpriteOffset());
        CHECK(moving->GetSpriteOffset().x - legacy->GetSpriteOffset().x == screen_shift.x);
        CHECK(moving->GetSpriteOffset().y - legacy->GetSpriteOffset().y == screen_shift.y);
    }
}

TEST_CASE("MapViewGeometryItemDrawsStrips")
{
    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        constexpr int32_t half_width {GameSettings::MAP_HEX_WIDTH / 2};

        GlobalSettings settings {false};
        settings.SetupDefaultSettings();
        settings.ApplyAutoSettings({});
        BakerTests::ApplySelfContainedClientSettings(settings);
        BakerTests::OverrideSetting(settings.Common.Packaged, false);
        BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
        auto client {safe_alloc::make_refcounted<ClientEngine>(&settings, MakeMapViewHitTestResources(), &GetApp()->MainWindow)};
        auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
        auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("HitTestMap")), isize32 {320, 200})};
        auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
        map->EnableMapperMode();

        mpos origin {8, 8};
        mpos east {origin};
        mpos south_east {origin};
        REQUIRE(GeometryHelper::MoveHexByDir(east, mdir(hdir::East), map->GetSize()));
        REQUIRE(GeometryHelper::MoveHexByDir(south_east, mdir(hdir::SouthEast), map->GetSize()));

        // The strip sprites of an item: the primary one first, then the extra ones in creation order
        auto get_strips {[](ptr<ItemHexView> item) {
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
        }};

        // A screen pixel inside the given strip on the sprite row middle, four pixels inside its left cut (before the right cut for the open first strip)
        auto get_strip_pixel {[&map](const vector<ptr<const MapSprite>>& sprites, size_t index) {
            irect32 rect {sprites[0]->GetDrawRect()};
            int32_t center_x {sprites[0]->GetHexOffset().x + sprites[0]->GetPHexOffset()->x};
            pair<int32_t, int32_t> clip {*sprites[index]->GetClipX()};
            int32_t x {center_x + (clip.first == std::numeric_limits<int32_t>::min() ? clip.second - 4 : clip.first + 4)};

            return map->MapToScreenPos({x, rect.y + rect.height / 2});
        }};

        SECTION("EveryStripIsPlacedAtTheOriginAndOrderedByItsOwnHex")
        {
            ptr<ItemHexView> item {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestStripBenchSouthEast"), origin, nullptr)};
            map->InstantScrollTo(origin);
            map->RebuildMap();
            REQUIRE(item->IsMapSpriteVisible());

            auto sprites {get_strips(item)};
            REQUIRE(sprites.size() == 2);
            CHECK(sprites[0]->GetHex() == origin);
            CHECK(sprites[1]->GetHex() == south_east);
            CHECK(sprites[0]->GetPHexOffset() == sprites[1]->GetPHexOffset());
            CHECK(sprites[0]->GetHexOffset() == sprites[1]->GetHexOffset());
            CHECK(*sprites[0]->GetPHexOffset() == map->GetField(origin).Offset);
            CHECK(sprites[0]->GetSortValue() < sprites[1]->GetSortValue());
            CHECK(sprites[0]->GetItemOwner() == item);
            CHECK(sprites[1]->GetItemOwner() == item);

            for (ptr<const MapSprite> sprite : sprites) {
                CHECK_FALSE(sprite->IsHidden());
                CHECK(sprite->GetDrawOrder() == DrawOrderType::Item);
                REQUIRE(sprite->GetLight());
                CHECK(sprite->GetLight() == &map->GetField(sprite->GetHex()).Light);
            }

            REQUIRE(sprites[0]->GetClipX().has_value());
            REQUIRE(sprites[1]->GetClipX().has_value());
            CHECK(sprites[0]->GetClipX()->first == std::numeric_limits<int32_t>::min());
            CHECK(sprites[0]->GetClipX()->second == 0);
            CHECK(sprites[1]->GetClipX()->first == 0);
            CHECK(sprites[1]->GetClipX()->second == std::numeric_limits<int32_t>::max());
        }

        SECTION("ClickInTheSecondStripReturnsTheItemAndItsSprite")
        {
            ptr<ItemHexView> item {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestStripBench"), origin, nullptr)};
            map->InstantScrollTo(origin);
            map->RebuildMap();
            REQUIRE(item->IsMapSpriteVisible());

            auto sprites {get_strips(item)};
            REQUIRE(sprites.size() == 2);
            CHECK(sprites[0]->GetHex() == origin);
            CHECK(sprites[1]->GetHex() == east);

            irect32 rect {sprites[0]->GetDrawRect()};
            int32_t center_x {sprites[0]->GetHexOffset().x + sprites[0]->GetPHexOffset()->x};
            int32_t row_y {rect.y + rect.height / 2};
            int32_t left_x {center_x - 4};
            int32_t right_x {center_x + half_width + 4};
            REQUIRE(left_x >= rect.x);
            REQUIRE(right_x < rect.x + rect.width);

            bool item_egg {false};
            auto first_hit {map->GetItemAtScreen(map->MapToScreenPos({left_x, row_y}), item_egg, 0, true)};
            auto second_hit {map->GetItemAtScreen(map->MapToScreenPos({right_x, row_y}), item_egg, 0, true)};

            CHECK(first_hit.first == item);
            CHECK(first_hit.second == sprites[0]);
            REQUIRE(second_hit.first == item);
            CHECK(second_hit.second == sprites[1]);
            CHECK(second_hit.second->GetHex() == east);
        }

        SECTION("ItemWithoutGeometryKeepsOneSprite")
        {
            ptr<ItemHexView> item {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestStanding"), origin, nullptr)};
            map->InstantScrollTo(origin);
            map->RebuildMap();
            REQUIRE(item->IsMapSpriteVisible());

            auto sprites {get_strips(item)};
            REQUIRE(sprites.size() == 1);
            CHECK(sprites[0]->GetHex() == origin);
            CHECK_FALSE(sprites[0]->GetClipX().has_value());
            CHECK_FALSE(item->HasExtraMapSprites());
        }

        SECTION("HidingTheSpriteHidesEveryStrip")
        {
            ptr<ItemHexView> item {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestStripBench"), origin, nullptr)};
            map->InstantScrollTo(origin);
            map->RebuildMap();
            REQUIRE(get_strips(item).size() == 2);

            ipos32 second_pixel {get_strip_pixel(get_strips(item), 1)};
            bool item_egg {false};
            REQUIRE(map->GetItemAtScreen(second_pixel, item_egg, 0, true).first == item);

            item->SetHideSprite(true);

            for (ptr<const MapSprite> sprite : get_strips(item)) {
                CHECK(sprite->IsHidden());
            }

            // Strips follow the primary sprite policy, so a hidden item is not hit through any of them
            CHECK_FALSE(map->GetItemAtScreen(second_pixel, item_egg, 0, true).first);
            CHECK_FALSE(map->GetItemAtScreen(second_pixel, item_egg, 0, false).first);

            item->SetHideSprite(false);

            for (ptr<const MapSprite> sprite : get_strips(item)) {
                CHECK_FALSE(sprite->IsHidden());
            }

            CHECK(map->GetItemAtScreen(second_pixel, item_egg, 0, true).first == item);
        }

        SECTION("StripHexesReportTheirVisibleSprite")
        {
            ptr<ItemHexView> item {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestStripBench"), origin, nullptr)};
            map->InstantScrollTo(origin);
            map->RebuildMap();

            auto sprites {get_strips(item)};
            REQUIRE(sprites.size() == 2);
            CHECK(item->IsMapSpriteVisibleAtHex(origin));
            CHECK(item->IsMapSpriteVisibleAtHex(east));
            CHECK(item->GetVisibleMapSpriteAtHex(origin) == sprites[0]);
            CHECK(item->GetVisibleMapSpriteAtHex(east) == sprites[1]);
            CHECK_FALSE(item->IsMapSpriteVisibleAtHex(south_east));

            item->SetHideSprite(true);
            CHECK_FALSE(item->IsMapSpriteVisibleAtHex(east));
        }

        SECTION("StripsAreCreatedAgainWhenTheOriginReturnsToView")
        {
            ptr<ItemHexView> item {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestStripBench"), origin, nullptr)};
            map->InstantScrollTo(origin);
            map->RebuildMap();

            auto before {get_strips(item)};
            REQUIRE(before.size() == 2);
            vector<mpos> hexes {before[0]->GetHex(), before[1]->GetHex()};
            vector<pair<int32_t, int32_t>> clips {*before[0]->GetClipX(), *before[1]->GetClipX()};

            map->InstantScrollTo(mpos {18, 18});
            map->RebuildMap();
            REQUIRE_FALSE(map->IsHexToDraw(origin));
            CHECK(get_strips(item).empty());

            map->InstantScrollTo(origin);
            map->RebuildMap();
            REQUIRE(map->IsHexToDraw(origin));

            auto after {get_strips(item)};
            REQUIRE(after.size() == 2);

            for (size_t i {0}; i < 2; i++) {
                CHECK(after[i]->GetHex() == hexes[i]);
                REQUIRE(after[i]->GetClipX().has_value());
                CHECK(*after[i]->GetClipX() == clips[i]);
                CHECK(*after[i]->GetPHexOffset() == map->GetField(origin).Offset);
            }
        }

        SECTION("FirstStripOfAWideBenchIsNotTheOrigin")
        {
            ptr<ItemHexView> item {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestStripWideBench"), origin, nullptr)};
            map->InstantScrollTo(origin);
            map->RebuildMap();
            REQUIRE(item->IsMapSpriteVisible());

            vector<ItemStrip> expected {ItemFootprint::GetStrips(*client, item->GetPicMap(), origin, item->GetDir(), map->GetSize())};
            REQUIRE(expected.size() >= 3);
            REQUIRE(expected.front().Hex != origin);

            auto sprites {get_strips(item)};
            REQUIRE(sprites.size() == expected.size());
            CHECK(sprites[0] == item->GetMapSprite());

            for (size_t i {0}; i < sprites.size(); i++) {
                CAPTURE(i);
                CHECK(sprites[i]->GetHex() == expected[i].Hex);
                REQUIRE(sprites[i]->GetClipX().has_value());
                CHECK(sprites[i]->GetClipX()->first == expected[i].Left);
                CHECK(sprites[i]->GetClipX()->second == expected[i].Right);
                CHECK(*sprites[i]->GetPHexOffset() == map->GetField(origin).Offset);
                CHECK(sprites[i]->GetItemOwner() == item);
            }

            // The strips tile the whole sprite without a gap or an overlap
            CHECK(sprites.front()->GetClipX()->first == std::numeric_limits<int32_t>::min());
            CHECK(sprites.back()->GetClipX()->second == std::numeric_limits<int32_t>::max());

            for (size_t i {0}; i + 1 < sprites.size(); i++) {
                CHECK(sprites[i]->GetClipX()->second == sprites[i + 1]->GetClipX()->first);
            }

            // A click left of the first cut lands in the first strip, whose hex is not the origin
            bool item_egg {false};
            auto hit {map->GetItemAtScreen(get_strip_pixel(sprites, 0), item_egg, 0, true)};
            REQUIRE(hit.first == item);
            CHECK(hit.second == sprites[0]);
            CHECK(hit.second->GetHex() == expected.front().Hex);
        }

        SECTION("ChangingToASpriteWithoutGeometryRemovesTheStrips")
        {
            ptr<ItemHexView> item {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestStripBench"), origin, nullptr)};
            map->InstantScrollTo(origin);
            map->RebuildMap();
            REQUIRE(get_strips(item).size() == 2);

            // The property callback alone refreshes the item, without any map rebuild
            item->SetPicMap(client->Hashes.to_hashed_string("HitTest.png"));

            auto sprites {get_strips(item)};
            REQUIRE(sprites.size() == 1);
            CHECK_FALSE(sprites[0]->GetClipX().has_value());
            CHECK_FALSE(item->HasExtraMapSprites());

            item->SetPicMap(client->Hashes.to_hashed_string(BakerTests::STRIP_SPRITE_PATH));
            sprites = get_strips(item);
            REQUIRE(sprites.size() == 2);
            CHECK(sprites[0]->GetClipX().has_value());
            CHECK(sprites[1]->GetHex() == east);
        }
    }
}

TEST_CASE("MapViewMultihexSpriteVisibilityFixture")
{
    GlobalSettings settings(false);
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedClientSettings(settings);
    BakerTests::OverrideSetting(settings.Common.Packaged, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
    auto client {safe_alloc::make_refcounted<ClientEngine>(&settings, MakeMapViewHitTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("HitTestMap")), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    map->EnableMapperMode();
    ptr<ItemHexView> wall {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestMeshWall"), mpos {8, 8}, nullptr)};
    map->InstantScrollTo(mpos {8, 8});
    map->RebuildMap();
    REQUIRE(wall->IsMapSpriteVisible());
    REQUIRE(wall->HasExtraMapSprites());

    mpos contact {10, 8};
    mpos other_contact {10, 10};
    auto extra_sprites {wall->GetExtraMapSprites()};
    REQUIRE(extra_sprites);
    nptr<MapSprite> contact_sprite {};
    nptr<MapSprite> other_sprite {};

    for (auto&& [sprite, valid] : *extra_sprites) {
        REQUIRE(valid);
        REQUIRE(sprite);

        if (sprite->GetHex() == contact) {
            contact_sprite = sprite;
        }

        if (sprite->GetHex() == other_contact) {
            other_sprite = sprite;
        }
    }

    REQUIRE(contact_sprite);
    REQUIRE(other_sprite);
    ipos32 local_anchor {5, -20};
    CHECK_FALSE(contact_sprite->IsHidden());
    CHECK_FALSE(other_sprite->IsHidden());
    CHECK(wall->IsMapSpriteVisibleAtHex(mpos {8, 8}));
    CHECK(wall->IsMapSpriteVisibleAtHex(contact));
    CHECK(wall->IsMapSpriteVisibleAtHex(other_contact));
    CHECK_FALSE(wall->IsMapSpriteVisibleAtHex(mpos {9, 9}));

    CHECK(Client_Map_GetVisibleItemOnHex(map, wall->GetId(), mpos {8, 8}) == wall);
    CHECK(Client_Map_GetVisibleItemOnHex(map, wall->GetId(), contact) == wall);
    CHECK_FALSE(Client_Map_GetVisibleItemOnHex(map, wall->GetId(), mpos {9, 9}));
    CHECK(std::ranges::find(map->GetItemsOnHex(contact), wall) != map->GetItemsOnHex(contact).end());
    CHECK(Client_Map_GetItem(map, wall->GetId()) == wall);

    ipos32 anchor_offset {1234, -5678};
    float32_t anchor_depth {64.0f};
    CHECK(Client_Item_GetSpriteMapAnchor(wall, contact, local_anchor, anchor_offset, anchor_depth));
    optional<pair<ipos32, float32_t>> expected_anchor {client->SprMngr.GetMapSpritePointAnchor(contact_sprite, local_anchor)};
    REQUIRE(expected_anchor.has_value());
    CHECK(anchor_offset == expected_anchor->first);
    CHECK(is_float_equal(anchor_depth, expected_anchor->second));

    wall->GetMapSprite()->SetHidden(true);
    CHECK_FALSE(wall->IsMapSpriteVisible());
    CHECK_FALSE(wall->IsMapSpriteVisibleAtHex(mpos {8, 8}));
    CHECK(wall->IsMapSpriteVisibleAtHex(contact));
    CHECK_FALSE(contact_sprite->IsHidden());
    other_sprite->SetHidden(true);
    CHECK(other_sprite->IsHidden());
    CHECK_FALSE(wall->IsMapSpriteVisibleAtHex(other_contact));
    CHECK(wall->IsMapSpriteVisibleAtHex(contact));
    CHECK_FALSE(contact_sprite->IsHidden());

    anchor_offset = {1234, -5678};
    anchor_depth = 64.0f;
    CHECK_FALSE(Client_Item_GetSpriteMapAnchor(wall, other_contact, local_anchor, anchor_offset, anchor_depth));
    CHECK(anchor_offset == ipos32 {});
    CHECK(anchor_depth == 0.0f);

    anchor_offset = {1234, -5678};
    anchor_depth = 64.0f;
    CHECK_FALSE(Client_Item_GetSpriteMapAnchor(wall, mpos {9, 9}, local_anchor, anchor_offset, anchor_depth));
    CHECK(anchor_offset == ipos32 {});
    CHECK(anchor_depth == 0.0f);

    CHECK_FALSE(Client_Map_GetVisibleItemOnHex(map, wall->GetId(), other_contact));

    map->SetViewArea(contact, 1);
    CHECK(map->IsHexInViewArea(contact));
    CHECK_FALSE(map->IsHexInViewArea(wall->GetHex()));
    CHECK_FALSE(Client_Map_GetItem(map, wall->GetId()));
    CHECK(Client_Map_GetVisibleItemOnHex(map, wall->GetId(), contact) == wall);
    CHECK(Client_Map_GetItemsOnHex(map, contact).empty());
    CHECK(std::ranges::find(map->GetItemsOnHex(contact), wall) != map->GetItemsOnHex(contact).end());
    CHECK(Client_Item_GetSpriteMapAnchor(wall, contact, local_anchor, anchor_offset, anchor_depth));
    CHECK(anchor_offset == expected_anchor->first);
    CHECK(is_float_equal(anchor_depth, expected_anchor->second));

    map->SetViewArea(wall->GetHex(), 1);
    CHECK(map->IsHexInViewArea(wall->GetHex()));
    CHECK_FALSE(map->IsHexInViewArea(contact));
    CHECK(Client_Map_GetItem(map, wall->GetId()) == wall);
    CHECK_FALSE(Client_Map_GetVisibleItemOnHex(map, wall->GetId(), contact));
    CHECK_FALSE(Client_Map_GetVisibleItemOnHex(map, wall->GetId(), wall->GetHex()));
    CHECK(Client_Map_GetItemsOnHex(map, contact).size() == 1);

    anchor_offset = {1234, -5678};
    anchor_depth = 64.0f;
    CHECK_FALSE(Client_Item_GetSpriteMapAnchor(wall, contact, local_anchor, anchor_offset, anchor_depth));
    CHECK(anchor_offset == ipos32 {});
    CHECK(anchor_depth == 0.0f);

    map->SetViewArea(contact, 0);
    CHECK_THROWS(Client_Map_GetItem(map, ident_t {}));
    CHECK_THROWS(Client_Map_GetItemsOnHex(map, mpos {20, 0}));
    CHECK_FALSE(Client_Map_GetItem(map, ident_t {999999}));
    CHECK_THROWS(Client_Map_GetVisibleItemOnHex(map, ident_t {}, contact));
    CHECK_THROWS(Client_Map_GetVisibleItemOnHex(map, wall->GetId(), mpos {20, 0}));
    CHECK_FALSE(Client_Map_GetVisibleItemOnHex(map, ident_t {999999}, contact));
    CHECK_FALSE(Client_Map_GetVisibleItemOnHex(map, wall->GetId(), mpos {9, 9}));

    ipos32 rejected_offset {7777, -8888};
    float32_t rejected_depth {-55.5f};
    CHECK_THROWS(Client_Item_GetSpriteMapAnchor(wall, mpos {20, 0}, local_anchor, rejected_offset, rejected_depth));
    CHECK(rejected_offset == ipos32 {7777, -8888});
    CHECK(rejected_depth == -55.5f);

    ptr<ItemHexView> physical {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestPhysicalMeshWall"), mpos {8, 8}, nullptr)};
    wall->RefreshSprite();
    REQUIRE(wall->IsMapSpriteVisible());
    REQUIRE(physical->IsMapSpriteVisible());
    CHECK_FALSE(physical->HasExtraMapSprites());
    CHECK(physical->IsMapSpriteVisibleAtHex(mpos {8, 8}));
    CHECK_FALSE(physical->IsMapSpriteVisibleAtHex(contact));

    CHECK(Client_Map_GetVisibleItemOnHex(map, physical->GetId(), mpos {8, 8}) == physical);
    CHECK_FALSE(Client_Map_GetVisibleItemOnHex(map, physical->GetId(), contact));
    CHECK(std::ranges::find(map->GetItemsOnHex(contact), physical) != map->GetItemsOnHex(contact).end());

    anchor_offset = {1234, -5678};
    anchor_depth = 64.0f;
    CHECK_FALSE(Client_Item_GetSpriteMapAnchor(physical, contact, local_anchor, anchor_offset, anchor_depth));
    CHECK(anchor_offset == ipos32 {});
    CHECK(anchor_depth == 0.0f);

    wall->GetMapSprite()->Invalidate();
    CHECK_FALSE(wall->IsMapSpriteValid());
    CHECK_FALSE(wall->IsMapSpriteVisibleAtHex(mpos {8, 8}));
    CHECK(wall->IsMapSpriteVisibleAtHex(contact));
    CHECK(wall->IsMapSpriteVisibleAtHex(other_contact));
    CHECK(Client_Item_GetSpriteMapAnchor(wall, contact, local_anchor, anchor_offset, anchor_depth));
    CHECK(anchor_offset == expected_anchor->first);
    CHECK(is_float_equal(anchor_depth, expected_anchor->second));
    auto current_extras {wall->GetExtraMapSprites()};
    REQUIRE(current_extras);
    auto contact_entry {std::ranges::find_if(*current_extras, [contact](auto&& entry) { return entry.second && entry.first->GetHex() == contact; })};
    REQUIRE(contact_entry != current_extras->end());
    nptr<MapSprite> current_contact_sprite {contact_entry->first};
    REQUIRE(current_contact_sprite);
    REQUIRE_FALSE(current_contact_sprite->IsHidden());
    INFO("VISIBLE_HEX_FIXTURE|primary_visible=" << (wall->IsMapSpriteVisible() ? 1 : 0) << "|contact_visible=" << (!current_contact_sprite->IsHidden() ? 1 : 0));

    current_contact_sprite->Invalidate();
    CHECK_FALSE(contact_entry->second);
    CHECK(contact_entry->first);
    CHECK_FALSE(wall->IsMapSpriteVisibleAtHex(contact));
    CHECK(wall->IsMapSpriteVisibleAtHex(other_contact));

    anchor_offset = {1234, -5678};
    anchor_depth = 64.0f;
    CHECK_FALSE(Client_Item_GetSpriteMapAnchor(wall, contact, local_anchor, anchor_offset, anchor_depth));
    CHECK(anchor_offset == ipos32 {});
    CHECK(anchor_depth == 0.0f);

    CHECK_FALSE(Client_Map_GetVisibleItemOnHex(map, wall->GetId(), contact));
    CHECK(Client_Map_GetVisibleItemOnHex(map, wall->GetId(), other_contact) == wall);

    {
        auto off_map {wall->CreateRefClone()};
        auto destroy_off_map {scope_exit([&off_map]() noexcept { safe_call([&off_map] { off_map->DestroySelf(); }); })};
        bool clone_has_hex {!!off_map.dyn_cast<ItemHexView>()};
        bool original_has_hex {!!ptr<ItemView>(wall).dyn_cast<ItemHexView>()};
        CHECK_FALSE(clone_has_hex);
        CHECK(original_has_hex);
        CHECK_THROWS(Client_Item_GetSpriteOffset(off_map));

        ipos32 off_map_offset {7777, -8888};
        float32_t off_map_depth {-55.5f};
        CHECK_THROWS(Client_Item_GetSpriteMapAnchor(off_map, mpos {8, 8}, local_anchor, off_map_offset, off_map_depth));
        CHECK(off_map_offset == ipos32 {7777, -8888});
        CHECK(off_map_depth == -55.5f);
    }

    CHECK(map->GetItem(wall->GetId()) == wall);

    ident_t physical_id {physical->GetId()};
    map->DestroyItem(physical);
    CHECK_FALSE(map->GetItem(physical_id));
    CHECK_FALSE(Client_Map_GetVisibleItemOnHex(map, physical_id, mpos {8, 8}));
    CHECK_FALSE(Client_Map_GetVisibleItemOnHex(map, physical_id, contact));
}

TEST_CASE("MapViewPreLightSpritesTakeNoVertexLight")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedClientSettings(settings);
    BakerTests::OverrideSetting(settings.Common.Packaged, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
    auto client {safe_alloc::make_refcounted<ClientEngine>(&settings, MakeMapViewHitTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("HitTestMap")), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    map->EnableMapperMode();

    ptr<ItemHexView> flat {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestFlatStatic"), mpos {8, 8}, nullptr)};
    ptr<ItemHexView> standing {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestStanding"), mpos {9, 8}, nullptr)};
    ptr<ItemHexView> flat_after_light {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestFlatStatic"), mpos {10, 8}, nullptr)};
    flat->SetStatic(true);
    flat_after_light->SetStatic(false);
    map->InstantScrollTo(mpos {8, 8});
    map->RebuildMap();
    REQUIRE(flat->IsMapSpriteVisible());
    REQUIRE(standing->IsMapSpriteVisible());
    REQUIRE(flat_after_light->IsMapSpriteVisible());

    // A sprite composited under the light pass is already lit by the light target, so vertex light would count twice
    CHECK(flat->GetMapSprite()->GetDrawOrder() == DrawOrderType::FlatItemPreLight);
    CHECK_FALSE(flat->GetMapSprite()->GetLight());
    CHECK(standing->GetMapSprite()->GetLight());
    CHECK(flat_after_light->GetMapSprite()->GetDrawOrder() == DrawOrderType::GroundItem);
    CHECK(flat_after_light->GetMapSprite()->GetLight());
}

TEST_CASE("MapViewFlatDynamicItemIsDrawnAsGroundBands")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedClientSettings(settings);
    BakerTests::OverrideSetting(settings.Common.Packaged, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
    auto client {safe_alloc::make_refcounted<ClientEngine>(&settings, MakeMapViewHitTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("HitTestMap")), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    map->EnableMapperMode();

    ptr<ItemHexView> decal {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestFlatStatic"), mpos {8, 8}, nullptr)};
    ptr<ItemHexView> loot {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestFlatStatic"), mpos {10, 8}, nullptr)};
    decal->SetStatic(true);
    loot->SetStatic(false);
    map->InstantScrollTo(mpos {8, 8});
    map->RebuildMap();
    REQUIRE(decal->IsMapSpriteVisible());
    REQUIRE(loot->IsMapSpriteVisible());

    // A static decal is drawn under the light pass and stays whole
    CHECK(decal->GetMapSprite()->GetDrawOrder() == DrawOrderType::FlatItemPreLight);
    CHECK_FALSE(decal->GetMapSprite()->GetClipY().has_value());
    CHECK_FALSE(decal->HasExtraMapSprites());

    // The 16 pixels tall picture standing on the hex center reaches one row up, so the loot gets two bands
    ptr<const MapSprite> origin {loot->GetMapSprite()};
    REQUIRE(loot->GetExtraMapSprites());
    REQUIRE(loot->GetExtraMapSprites()->size() == 1);
    ptr<const MapSprite> upper {loot->GetExtraMapSprites()->front().first.as_ptr()};

    for (ptr<const MapSprite> band : {origin, upper}) {
        CHECK(band->GetDrawOrder() == DrawOrderType::GroundItem);
        CHECK(band->GetHex() == mpos {10, 8});
        CHECK(band->GetLight() == origin->GetLight());
        CHECK(band->GetItemOwner() == loot);
        REQUIRE(band->GetClipMapY().has_value());
    }

    CHECK(origin->IsClipYOrigin());
    CHECK_FALSE(upper->IsClipYOrigin());
    CHECK(upper->GetClipMapY()->first == std::numeric_limits<int32_t>::min());
    CHECK(upper->GetClipMapY()->second == origin->GetClipMapY()->first);
    CHECK(origin->GetClipMapY()->second == std::numeric_limits<int32_t>::max());

    // A click resolves to the band drawn under the pointer
    irect32 rect {origin->GetDrawRect()};
    int32_t center_x {rect.x + rect.width / 2};
    int32_t boundary {origin->GetClipMapY()->first};
    bool item_egg {false};
    auto upper_hit {map->GetItemAtScreen(map->MapToScreenPos({center_x, boundary - 1}), item_egg, 0, false)};
    auto origin_hit {map->GetItemAtScreen(map->MapToScreenPos({center_x, boundary}), item_egg, 0, false)};
    CHECK(upper_hit.first == loot);
    CHECK(upper_hit.second == upper);
    CHECK(origin_hit.first == loot);
    CHECK(origin_hit.second == origin);

    // Hiding the item hides every band, and the bands are created again with the map
    loot->SetSpriteVisiblity(false);
    CHECK(origin->IsHidden());
    CHECK(upper->IsHidden());
    CHECK_FALSE(map->GetItemAtScreen(map->MapToScreenPos({center_x, boundary - 1}), item_egg, 0, false).first);
    loot->SetSpriteVisiblity(true);

    map->RebuildMap();
    REQUIRE(loot->GetExtraMapSprites());
    CHECK(loot->GetExtraMapSprites()->size() == 1);
    CHECK(loot->GetMapSprite()->GetClipY().has_value());
}

TEST_CASE("MapViewCritterFlatteningUsesProjectProperty")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedClientSettings(settings);
    BakerTests::OverrideSetting(settings.Common.Packaged, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
    auto client {safe_alloc::make_refcounted<ClientEngine>(&settings, MakeMapViewHitTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("HitTestMap")), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    map->EnableMapperMode();
    auto cr {map->AddMapperCritter(client->Hashes.to_hashed_string("HitTestCritter"), mpos {8, 8}, mdir {0}, nullptr)};
    map->InstantScrollTo(mpos {8, 8});
    map->RebuildMap();
    REQUIRE(cr->IsMapSpriteValid());
    cr->SetDrawFlatten(true);
    CHECK(cr->GetMapSprite()->GetDrawOrder() == DrawOrderType::GroundCritter);
    CHECK(cr->GetMapSprite()->GetClipY().has_value());
    CHECK(cr->GetMapSprite()->IsClipYOrigin());
    cr->SetDrawFlatten(false);
    CHECK(cr->GetMapSprite()->GetDrawOrder() == DrawOrderType::Critter);
    CHECK_FALSE(cr->GetMapSprite()->GetClipY().has_value());
    CHECK_FALSE(cr->HasExtraMapSprites());
}

TEST_CASE("MapViewMultihexCritterIsDrawnAsBodyStrips")
{
    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        constexpr int32_t hex_width {GameSettings::MAP_HEX_WIDTH};
        constexpr int32_t open_left {std::numeric_limits<int32_t>::min()};
        constexpr int32_t open_right {std::numeric_limits<int32_t>::max()};

        GlobalSettings settings {false};
        settings.SetupDefaultSettings();
        settings.ApplyAutoSettings({});
        BakerTests::ApplySelfContainedClientSettings(settings);
        BakerTests::OverrideSetting(settings.Common.Packaged, false);
        BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
        // Model-less critters draw the stub, which three hex widths wide reaches every column of a one-hex-radius body
        BakerTests::OverrideSetting(settings.Render.CritterStubSpriteName, string {"HitTestWide.png"});
        auto client {safe_alloc::make_refcounted<ClientEngine>(&settings, MakeMapViewHitTestResources(), &GetApp()->MainWindow)};
        auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
        auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("HitTestMap")), isize32 {320, 200})};
        auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
        map->EnableMapperMode();

        mpos body_hex {8, 8};
        mpos west {body_hex};
        mpos south_west {body_hex};
        mpos south_east {body_hex};
        mpos east {body_hex};
        REQUIRE(GeometryHelper::MoveHexByDir(west, mdir(hdir::West), map->GetSize()));
        REQUIRE(GeometryHelper::MoveHexByDir(south_west, mdir(hdir::SouthWest), map->GetSize()));
        REQUIRE(GeometryHelper::MoveHexByDir(south_east, mdir(hdir::SouthEast), map->GetSize()));
        REQUIRE(GeometryHelper::MoveHexByDir(east, mdir(hdir::East), map->GetSize()));

        // The outer columns front on hexes of the body row, the inner ones on the nearer row of the front hexes
        int32_t body_row {GeometryHelper::GetHexScreenRow(body_hex)};
        REQUIRE(GeometryHelper::GetHexScreenRow(west) == body_row);
        REQUIRE(GeometryHelper::GetHexScreenRow(east) == body_row);
        REQUIRE(GeometryHelper::GetHexScreenRow(south_west) == body_row + 1);
        REQUIRE(GeometryHelper::GetHexScreenRow(south_east) == body_row + 1);

        // A single-hex critter on the body row stands west of the body and overlaps its western column
        mpos small_hex {10, 7};
        REQUIRE(GeometryHelper::GetHexScreenRow(small_hex) == body_row);

        ptr<CritterHexView> big {map->AddMapperCritter(client->Hashes.to_hashed_string("HitTestBigCritter"), body_hex, mdir {0}, nullptr)};
        ptr<CritterHexView> small {map->AddMapperCritter(client->Hashes.to_hashed_string("HitTestCritter"), small_hex, mdir {0}, nullptr)};
        ptr<ItemHexView> front_item {map->AddMapperItem(client->Hashes.to_hashed_string("HitTestStanding"), south_west, nullptr)};
        map->InstantScrollTo(body_hex);
        map->RebuildMap();

        // Drawing rebuilds the map and sorts its sprites
        REQUIRE_NOTHROW(map->DrawMap());
        REQUIRE(big->IsMapSpriteVisible());
        REQUIRE(small->IsMapSpriteVisible());
        REQUIRE(front_item->IsMapSpriteVisible());

        // The parts of a critter picture from the screen left
        auto get_parts {[](ptr<CritterHexView> cr) {
            vector<ptr<const MapSprite>> parts {cr->GetMapSprite()};

            if (auto extras {cr->GetExtraMapSprites()}) {
                for (auto&& [part, valid] : *extras) {
                    if (valid) {
                        parts.emplace_back(part);
                    }
                }
            }

            std::ranges::sort(parts, std::ranges::less {}, [](ptr<const MapSprite> part) { return part->GetClipX().value_or(pair<int32_t, int32_t> {}).first; });
            return parts;
        }};

        auto parts {get_parts(big)};
        REQUIRE(parts.size() == 4);

        irect32 body_rect {big->GetMapSprite()->GetDrawRect()};
        int32_t root_x {big->GetMapSprite()->GetDrawRootPos().x};
        int32_t middle_y {body_rect.y + body_rect.height / 2};
        ipos32 west_point {map->MapToScreenPos({root_x - hex_width - 8, middle_y})};
        ipos32 south_west_point {map->MapToScreenPos({root_x - 8, middle_y})};
        ipos32 south_east_point {map->MapToScreenPos({root_x + 8, middle_y})};

        SECTION("EveryColumnSortsWithTheRowOfItsFrontHex")
        {
            vector<pair<int32_t, int32_t>> ranges {{open_left, -hex_width}, {-hex_width, 0}, {0, hex_width}, {hex_width, open_right}};

            for (size_t i {0}; i < parts.size(); i++) {
                CAPTURE(i);
                REQUIRE(parts[i]->GetClipX().has_value());
                CHECK(*parts[i]->GetClipX() == ranges[i]);
                CHECK(parts[i]->IsBodyStrip());
                CHECK(parts[i]->GetHex() == body_hex);
                CHECK(parts[i]->GetDrawOrder() == DrawOrderType::Critter);
                CHECK(parts[i]->GetLight() == big->GetMapSprite()->GetLight());
                CHECK(parts[i]->GetPSprOffset() == big->GetMapSprite()->GetPSprOffset());
                CHECK_FALSE(parts[i]->IsHidden());
            }

            // The sprite root stands in the south-eastern column, which the critter sprite itself draws
            CHECK(parts[2] == big->GetMapSprite());

            uint32_t front_sort {front_item->GetMapSprite()->GetSortValue()};
            CHECK(parts[0]->GetSortValue() < front_sort);
            CHECK(parts[3]->GetSortValue() < front_sort);
            CHECK(front_sort < parts[1]->GetSortValue());
            CHECK(front_sort < parts[2]->GetSortValue());
        }

        SECTION("PickingFollowsThePartDrawnUnderThePoint")
        {
            // The western column sorts on the body row before the critter standing farther along it
            CHECK(parts[0]->GetSortValue() < small->GetMapSprite()->GetSortValue());
            CHECK(small->GetMapSprite()->GetSortValue() < big->GetMapSprite()->GetSortValue());

            auto west_hit {map->GetCritterAtScreen(west_point, false, 0, false)};
            CHECK(west_hit.first == small);

            auto south_west_hit {map->GetCritterAtScreen(south_west_point, false, 0, false)};
            CHECK(south_west_hit.first == big);
            CHECK(south_west_hit.second == parts[1]);

            auto south_east_hit {map->GetCritterAtScreen(south_east_point, false, 0, false)};
            CHECK(south_east_hit.first == big);
            CHECK(south_east_hit.second == parts[2]);

            // The list of hits is ordered as the single pick resolves the point
            auto west_hits {map->GetCrittersAtScreen(west_point, 0)};
            REQUIRE(west_hits.size() == 2);
            CHECK(west_hits[0] == small);
            CHECK(west_hits[1] == big);
        }

        SECTION("HidingTheCritterHidesEveryStrip")
        {
            big->SetSpriteVisiblity(false);

            for (ptr<const MapSprite> part : parts) {
                CHECK(part->IsHidden());
            }

            CHECK_FALSE(map->GetCritterAtScreen(south_east_point, false, 0, false).first);

            big->SetSpriteVisiblity(true);

            for (ptr<const MapSprite> part : parts) {
                CHECK_FALSE(part->IsHidden());
            }
        }

        SECTION("SingleHexCritterStaysWhole")
        {
            CHECK_FALSE(small->GetMapSprite()->GetClipX().has_value());
            CHECK_FALSE(small->GetMapSprite()->IsBodyStrip());
            CHECK_FALSE(small->HasExtraMapSprites());
        }

        SECTION("FlattenedBodyIsCutIntoGroundBandsInstead")
        {
            big->SetDrawFlatten(true);
            CHECK(big->GetMapSprite()->GetDrawOrder() == DrawOrderType::GroundCritter);
            CHECK(big->GetMapSprite()->GetClipY().has_value());

            for (ptr<const MapSprite> part : get_parts(big)) {
                CHECK_FALSE(part->GetClipX().has_value());
                CHECK_FALSE(part->IsBodyStrip());
                CHECK(part->GetDrawOrder() == DrawOrderType::GroundCritter);
            }

            big->SetDrawFlatten(false);
            auto standing_parts {get_parts(big)};
            REQUIRE(standing_parts.size() == 4);

            for (ptr<const MapSprite> part : standing_parts) {
                CHECK(part->IsBodyStrip());
                CHECK_FALSE(part->GetClipY().has_value());
            }
        }
    }
}

TEST_CASE("MapViewPathfindingUsesProjectObstacleProperty")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedClientSettings(settings);
    BakerTests::OverrideSetting(settings.Common.Packaged, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
    auto client {safe_alloc::make_refcounted<ClientEngine>(&settings, MakeMapViewHitTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("HitTestMap")), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    map->EnableMapperMode();
    auto cr {map->AddMapperCritter(client->Hashes.to_hashed_string("HitTestCritter"), mpos {8, 8}, mdir {0}, nullptr)};
    auto from_hex {cr->GetHex()};
    auto to_hex {cr->GetHex()};

    for (int32_t i {0}; i < 2; i++) {
        REQUIRE(GeometryHelper::MoveHexByDir(from_hex, mdir {0}.reverse(), map->GetSize()));
        REQUIRE(GeometryHelper::MoveHexByDir(to_hex, mdir {0}, map->GetSize()));
    }

    auto check_path {[&](bool should_cross) {
        auto target_hex {to_hex};
        auto path {map->FindPath(nullptr, from_hex, target_hex, 0)};
        REQUIRE(path);

        auto hex {from_hex};
        bool crossed {false};

        for (auto dir : path->DirSteps) {
            REQUIRE(GeometryHelper::MoveHexByDir(hex, dir, map->GetSize()));
            crossed = crossed || hex == cr->GetHex();
        }

        CHECK(crossed == should_cross);
    }};

    cr->SetPathfindingObstacle(false);
    check_path(true);

    cr->SetPathfindingObstacle(true);
    check_path(false);

    cr->SetPathfindingObstacle(false);
    check_path(true);
}

static auto LightFixtureDigest(const MapLightCalculationResult& result) -> uint64_t
{
    vector<ucolor> colors(400);
    vector<uint8_t> marked(400);

    for (const auto& mark : result.Marks) {
        size_t index = numeric_cast<size_t>(mark.Hex.y * 20 + mark.Hex.x);
        auto& color = colors[index];

        if (!marked[index] || mark.Color.comp.r > color.comp.r || mark.Color.comp.g > color.comp.g || mark.Color.comp.b > color.comp.b) {
            color = mark.Color;
        }

        marked[index] = 1;
    }

    uint64_t digest = 14695981039346656037ULL;
    auto add = [&digest](uint64_t value) { digest = (digest ^ value) * 1099511628211ULL; };
    auto add_color = [&add](ucolor color) {
        add(color.comp.r);
        add(color.comp.g);
        add(color.comp.b);
        add(color.comp.a);
    };
    add(numeric_cast<uint64_t>(result.Capacity));
    add_color(result.CenterColor);

    for (size_t i = 0; i < colors.size(); i++) {
        add(marked[i]);
        add_color(colors[i]);
    }

    add(result.FanHexes.size());

    for (const auto& [hex, alpha, offset] : result.FanHexes) {
        add(numeric_cast<uint64_t>(hex.x));
        add(numeric_cast<uint64_t>(hex.y));
        add(alpha);
        add(offset ? 1 : 0);
    }

    return digest;
}

TEST_CASE("MapLightCalculationDirtyConsumerSubmitsBatch")
{
    int32_t mode = GENERATE(0, 1, 2, 3);
    int32_t source_count = mode == 3 ? 2 : 16;
    GlobalSettings settings(false);
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedClientSettings(settings);
    BakerTests::OverrideSetting(settings.Common.Packaged, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
    BakerTests::OverrideSetting(settings.Client.Multithreading, mode != 0);
    BakerTests::OverrideSetting(settings.Client.MultithreadingMaxWorkers, mode == 1 ? int32_t {0} : int32_t {2});
    BakerTests::OverrideSetting(settings.Client.MultithreadingHeadroomMinCores, int32_t {0});
    auto client = safe_alloc::make_refcounted<ClientEngine>(&settings, MakeMapViewHitTestResources(), &GetApp()->MainWindow);
    auto shutdown = scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); });

    if (mode >= 2 && !client->WorkSched.IsParallel()) {
        SKIP("Client workers are unavailable on this platform");
    }

    auto map = safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("HitTestMap")), isize32 {320, 200});
    auto destroy_map = scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); });
    map->InstantScrollTo(mpos {8, 8});

    for (int32_t i = 0; i < source_count; i++) {
        auto item = map->AddReceivedItem(ident_t {numeric_cast<uint32_t>(2000 + i)}, client->Hashes.to_hashed_string("HitTestFloor"), {8, 8}, mdir {}, {}, false);
        item->SetLightSource(true);
        item->SetLightDistance(int16_t {6});
        item->SetLightIntensity(int8_t {-100});
        item->SetLightColor(ucolor {255, 128, 64, 255});
        map->UpdateItemLightSource(item);
    }

    map->DrawMap();
    REQUIRE(map->GetField({8, 8}).LightSources.size() == numeric_cast<size_t>(source_count));

    for (auto ls : map->GetField({8, 8}).LightSources | std::views::keys) {
        ls->CurIntensity = 100;
        ls->NeedReapply = true;
    }

    auto before = client->WorkSched.GetDiagnostics();
    map->DrawMap();
    auto after = client->WorkSched.GetDiagnostics();

    if (mode == 2) {
        CHECK(after.ParallelBatches > before.ParallelBatches);
        CHECK(after.ParallelItems >= before.ParallelItems + 16);
    }
    else {
        CHECK(after.ParallelBatches == before.ParallelBatches);
    }

    CHECK(map->GetField({8, 8}).Light == ucolor {200, 100, 50, 0});
    auto source = map->GetField({8, 8}).LightSources.begin()->first;
    MapLightCalculationResult published;
    published.Capacity = source->Capacity;
    published.CenterColor = source->CenterColor;
    published.FanHexes = source->FanHexes;

    for (mpos hex : source->MarkedHexes) {
        published.Marks.emplace_back(hex, map->GetField(hex).LightSources.at(source));
    }

    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        CHECK(LightFixtureDigest(published) == 10345537968031720356ULL);
    }

    if (mode == 2) {
        auto old_fan = source->FanHexes;
        auto old_marks = source->MarkedHexes;
        source->Hex = {-1, 8};

        for (auto ls : map->GetField({8, 8}).LightSources | std::views::keys) {
            ls->NeedReapply = true;
        }

        CHECK_THROWS(map->DrawMap());
        CHECK(source->FanHexes == old_fan);
        CHECK(source->MarkedHexes == old_marks);
        CHECK(source->NeedReapply);
        CHECK(map->GetField({8, 8}).Light == ucolor {200, 100, 50, 0});
        source->Hex = {8, 8};
        REQUIRE_NOTHROW(map->DrawMap());
        CHECK_FALSE(source->NeedReapply);
        CHECK(source->FanHexes == old_fan);
    }

    before = client->WorkSched.GetDiagnostics();

    for (int16_t y = 6; y <= 10; y++) {
        auto wall = map->AddReceivedItem(ident_t {numeric_cast<uint32_t>(3000 + y)}, client->Hashes.to_hashed_string("HitTestWall"), {10, y}, mdir {}, {}, false);
        wall->SetCorner(CornerType::NorthSouth);
        map->RefreshItem(wall);
    }

    after = client->WorkSched.GetDiagnostics();
    CHECK((after.ParallelBatches > before.ParallelBatches) == (mode == 2));
    auto published_digest = [&] {
        MapLightCalculationResult value;
        value.Capacity = source->Capacity;
        value.CenterColor = source->CenterColor;
        value.FanHexes = source->FanHexes;

        for (mpos hex : source->MarkedHexes) {
            value.Marks.emplace_back(hex, map->GetField(hex).LightSources.at(source));
        }

        return LightFixtureDigest(value);
    };

    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        CHECK(published_digest() == 17851280554621582950ULL);
    }

    before = client->WorkSched.GetDiagnostics();

    for (int16_t y = 6; y <= 10; y++) {
        map->DestroyItem(map->GetItem(ident_t {numeric_cast<uint32_t>(3000 + y)}));
    }

    // The closed fan need not mark the removed wall cells; explicitly invalidate a still-marked cell
    map->UpdateHexLightSources({8, 8});
    after = client->WorkSched.GetDiagnostics();
    CHECK((after.ParallelBatches > before.ParallelBatches) == (mode == 2));

    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        CHECK(published_digest() == 10345537968031720356ULL);
    }

    CHECK(map->GetField({8, 8}).LightSources.size() == numeric_cast<size_t>(source_count));
    CHECK(map->GetField({8, 8}).Light == ucolor {200, 100, 50, 0});
}

TEST_CASE("FogDirtyConsumerSubmitsSectors")
{
    GlobalSettings settings(false);
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedClientSettings(settings);
    BakerTests::OverrideSetting(settings.Common.Packaged, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
    BakerTests::OverrideSetting(settings.Client.Multithreading, true);
    BakerTests::OverrideSetting(settings.View.DisableFog, false);
    BakerTests::OverrideSetting(settings.Client.MultithreadingMaxWorkers, int32_t {2});
    BakerTests::OverrideSetting(settings.Client.MultithreadingHeadroomMinCores, int32_t {0});
    auto client = safe_alloc::make_refcounted<ClientEngine>(&settings, MakeMapViewHitTestResources(), &GetApp()->MainWindow);
    auto shutdown = scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); });

    if (!client->WorkSched.IsParallel()) {
        SKIP("Client workers are unavailable on this platform");
    }

    auto map = safe_alloc::make_refcounted<MapView>(client, ident_t {1002}, client->GetProtoMap(client->Hashes.to_hashed_string("HitTestMap")), isize32 {320, 200});
    auto destroy_map = scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); });
    map->InstantScrollTo(mpos {8, 8});
    auto fog = map->AddFog(mpos {8, 8}, DrawOrderType::Light, nullptr).hold_ref();
    fog->Radius = 32;
    fog->Distance = 32;
    fog->Traced = true;
    fog->TransitionDuration = timespan::zero;
    auto before = client->WorkSched.GetDiagnostics();
    map->DrawMap();
    auto after = client->WorkSched.GetDiagnostics();
    CHECK_FALSE(fog->Shape.GetPoints().empty());
    CHECK(after.ParallelBatches > before.ParallelBatches);
    CHECK(after.ParallelItems >= before.ParallelItems + 4);
}

TEST_CASE("MapLightCalculationLegacyObstacleAndCapacityOracles")
{
    int32_t scenario = GENERATE(0, 1, 2, 3, 4, 5, 6, 7);
    GlobalSettings settings(false);
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedClientSettings(settings);
    BakerTests::OverrideSetting(settings.Common.Packaged, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
    auto client = safe_alloc::make_refcounted<ClientEngine>(&settings, MakeMapViewHitTestResources(), &GetApp()->MainWindow);
    auto shutdown = scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); });
    auto map = safe_alloc::make_refcounted<MapView>(client, ident_t {1003}, client->GetProtoMap(client->Hashes.to_hashed_string("HitTestMap")), isize32 {320, 200});
    auto destroy_map = scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); });
    mpos origin = scenario == 3 ? mpos {0, 0} : mpos {8, 8};
    map->InstantScrollTo(origin);
    map->SetMapDayLightCapacity(40);
    map->SetGlobalDayLightCapacity(70);

    if (scenario == 1 || scenario == 2) {
        for (int16_t y = 6; y <= 10; y++) {
            auto wall = map->AddReceivedItem(ident_t {numeric_cast<uint32_t>(3000 + y)}, client->Hashes.to_hashed_string("HitTestWall"), {10, y}, mdir {}, {}, false);
            wall->SetCorner(scenario == 1 ? CornerType::NorthSouth : CornerType::EastWest);
            wall->SetLightThru(scenario == 2);
            map->RefreshItem(wall);
        }
    }

    auto item = map->AddReceivedItem(ident_t {2000}, client->Hashes.to_hashed_string("HitTestFloor"), origin, mdir {}, {}, false);
    item->SetLightSource(true);
    item->SetLightDistance(int16_t {6});
    item->SetLightIntensity(scenario >= 4 ? int8_t {100} : int8_t {-100});
    item->SetLightColor(ucolor {255, 128, 64, 255});
    uint16_t flags = scenario == 4 ? 1 : scenario == 5 ? 3 : scenario == 6 ? 2 : scenario == 7 ? 0x54 : 0;
    item->SetLightFlags(flags);
    map->UpdateItemLightSource(item);
    REQUIRE(map->GetField(origin).LightSources.size() == 1);
    auto ls = map->GetField(origin).LightSources.begin()->first;
    ls->CurIntensity = 100;
    ls->NeedReapply = true;
    map->DrawMap();

    MapLightCalculationResult legacy;
    legacy.Capacity = ls->Capacity;
    legacy.CenterColor = ls->CenterColor;
    legacy.FanHexes = ls->FanHexes;

    for (mpos hex : ls->MarkedHexes) {
        legacy.Marks.emplace_back(hex, map->GetField(hex).LightSources.at(ls));
    }

    constexpr array<uint64_t, 8> expected_digests {10345537968031720356ULL, 17851280554621582950ULL, 17129175082388134180ULL, 15114296361840258567ULL, 12900247989952950485ULL, 1915102038800707930ULL, 14127552772866218458ULL, 2495788381354966728ULL};
    uint64_t legacy_digest = LightFixtureDigest(legacy);

    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        CHECK(legacy_digest == expected_digests[numeric_cast<size_t>(scenario)]);
    }

    vector<MapLightObstacle> obstacles(400);

    for (int16_t y = 0; y < 20; y++) {
        for (int16_t x = 0; x < 20; x++) {
            const auto& field = map->GetField({x, y});
            obstacles[numeric_cast<size_t>(y * 20 + x)] = {field.LightBlocked, field.HasWall, field.HasTransparentWall, field.Corner};
        }
    }

    MapLightCalculationInput input {.MapSize = {20, 20}, .Hex = origin, .Color = item->GetLightColor(), .Distance = 6, .Intensity = item->GetLightIntensity(), .CurIntensity = 100, .Global = (flags & 1) != 0, .Inverse = (flags & 2) != 0, .StopDirections = numeric_cast<uint16_t>(flags >> 2), .MapCapacity = 40, .GlobalCapacity = 70};
    auto calculated = CalculateMapLight(input, {{0, 0}, {20, 20}, obstacles});

    if constexpr (GameSettings::HEXAGONAL_GEOMETRY) {
        CHECK(LightFixtureDigest(calculated) == expected_digests[numeric_cast<size_t>(scenario)]);
    }
    else {
        CHECK(calculated.CenterColor == legacy.CenterColor);
        CHECK(calculated.FanHexes == legacy.FanHexes);
    }
}

TEST_CASE("MapLightCalculationOverlapRemovalAndDoorRecovery")
{
    GlobalSettings settings(false);
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedClientSettings(settings);
    BakerTests::OverrideSetting(settings.Common.Packaged, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
    auto client = safe_alloc::make_refcounted<ClientEngine>(&settings, MakeMapViewHitTestResources(), &GetApp()->MainWindow);
    auto shutdown = scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); });
    auto map = safe_alloc::make_refcounted<MapView>(client, ident_t {1004}, client->GetProtoMap(client->Hashes.to_hashed_string("HitTestMap")), isize32 {320, 200});
    auto destroy_map = scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); });
    map->InstantScrollTo({8, 8});

    for (uint32_t id : {2000U, 2001U}) {
        auto item = map->AddReceivedItem(ident_t {id}, client->Hashes.to_hashed_string("HitTestFloor"), {8, 8}, mdir {}, {}, false);
        item->SetLightSource(true);
        item->SetLightDistance(int16_t {6});
        item->SetLightIntensity(int8_t {-100});
        item->SetLightColor(id == 2000 ? ucolor {255, 0, 0, 255} : ucolor {0, 0, 255, 255});
        map->UpdateItemLightSource(item);
    }

    for (auto ls : map->GetField({8, 8}).LightSources | std::views::keys) {
        ls->CurIntensity = 100;
        ls->NeedReapply = true;
    }

    map->DrawMap();
    CHECK(map->GetField({8, 8}).Light == ucolor {200, 0, 200, 0});
    auto blue = map->GetItem(ident_t {2001});
    map->DestroyItem(blue);

    for (auto ls : map->GetField({8, 8}).LightSources | std::views::keys) {
        if (ls->Finishing) {
            ls->CurIntensity = 0;
        }
    }

    map->DrawMap();
    CHECK(map->GetField({8, 8}).LightSources.size() == 1);
    CHECK(map->GetField({8, 8}).Light == ucolor {200, 0, 0, 0});
    auto source = map->GetField({8, 8}).LightSources.begin()->first;
    auto before = source->FanHexes;
    auto door = map->AddReceivedItem(ident_t {3000}, client->Hashes.to_hashed_string("HitTestWall"), {10, 8}, mdir {}, {}, false);
    source->NeedReapply = true;
    map->DrawMap();
    CHECK(source->FanHexes != before);
    door->SetLightThru(true);
    door->SetIsWall(false);
    map->RefreshItem(door);
    source->NeedReapply = true;
    map->DrawMap();
    CHECK(source->FanHexes == before);
}

TEST_CASE("MapViewCritterScreenPicking")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedClientSettings(settings);
    BakerTests::OverrideSetting(settings.Common.Packaged, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
    // Model-less critters draw the stub sprite, so an opaque sized stub gives each of them a rectangle to aim at
    BakerTests::OverrideSetting(settings.Render.CritterStubSpriteName, string {"HitTest.png"});
    auto client {safe_alloc::make_refcounted<ClientEngine>(&settings, MakeMapViewHitTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("HitTestMap")), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    map->EnableMapperMode();

    hstring critter_pid {client->Hashes.to_hashed_string("HitTestCritter")};
    mpos stack_hex {8, 8};
    mpos distant_hex {stack_hex};
    REQUIRE(GeometryHelper::MoveHexByDir(distant_hex, mdir(hdir::East), map->GetSize()));
    REQUIRE(GeometryHelper::MoveHexByDir(distant_hex, mdir(hdir::East), map->GetSize()));

    ptr<CritterHexView> first {map->AddMapperCritter(critter_pid, stack_hex, mdir {0}, nullptr)};
    ptr<CritterHexView> second {map->AddMapperCritter(critter_pid, stack_hex, mdir {0}, nullptr)};
    ptr<CritterHexView> distant {map->AddMapperCritter(critter_pid, distant_hex, mdir {0}, nullptr)};
    map->InstantScrollTo(stack_hex);
    map->RebuildMap();
    REQUIRE(first->IsMapSpriteVisible());
    REQUIRE(second->IsMapSpriteVisible());
    REQUIRE(distant->IsMapSpriteVisible());

    // The stacked critter with the higher sort value is the topmost one, and it is made the chosen critter
    bool first_on_top {first->GetMapSprite()->GetSortValue() > second->GetMapSprite()->GetSortValue()};
    ptr<CritterHexView> top {first_on_top ? first : second};
    ptr<CritterHexView> bottom {first_on_top ? second : first};
    top->SetIsChosen(true);

    // One probe lies inside the shared stack rectangle, the other just right of it and within the extra range
    constexpr int32_t extra_range {8};
    irect32 draw_rect {top->GetMapSprite()->GetDrawRect()};
    irect32 view_rect {top->GetMapSprite()->GetViewRect()};
    REQUIRE(bottom->GetMapSprite()->GetViewRect() == view_rect);
    ipos32 inside {map->MapToScreenPos({draw_rect.x + draw_rect.width / 2, draw_rect.y + draw_rect.height / 2})};
    int32_t beside_x {std::max(draw_rect.x + draw_rect.width, view_rect.x + view_rect.width) + extra_range / 2};
    ipos32 beside {map->MapToScreenPos({beside_x, view_rect.y + view_rect.height / 2})};
    irect32 distant_rect {distant->GetMapSprite()->GetViewRect()};
    REQUIRE(distant_rect.x > beside_x + extra_range);

    SECTION("TheExpandedRetrySkipsOnlyTheChosenCritter")
    {
        // The exact pixel pass returns the topmost critter even when it is the chosen one
        CHECK(Client_Map_GetCritterAtScreenPos(map, inside, 0) == top);
        CHECK(Client_Map_GetCritterAtScreenPos(map, inside, extra_range) == top);

        // Beside the stack only the retry can hit, and it passes over the chosen critter to the one below
        CHECK_FALSE(Client_Map_GetCritterAtScreenPos(map, beside, 0));
        CHECK(Client_Map_GetCritterAtScreenPos(map, beside, extra_range) == bottom);
        CHECK(map->GetCritterAtScreen(beside, false, extra_range, false).first == top);
        CHECK(map->GetCritterAtScreen(beside, true, extra_range, false).first == bottom);

        top->SetIsChosen(false);
        CHECK(Client_Map_GetCritterAtScreenPos(map, beside, extra_range) == top);

        // With the chosen critter the only one left in range, the retry finds nothing
        top->SetIsChosen(true);
        bottom->SetSpriteVisiblity(false);
        REQUIRE_FALSE(bottom->IsMapSpriteVisible());
        CHECK_FALSE(Client_Map_GetCritterAtScreenPos(map, beside, extra_range));
    }

    SECTION("EveryVisibleHitIsListedTopmostFirst")
    {
        auto exact_hits {map->GetCrittersAtScreen(inside, 0)};
        REQUIRE(exact_hits.size() == 2);
        CHECK(exact_hits[0] == top);
        CHECK(exact_hits[1] == bottom);

        // The extra range widens every rectangle, while the distant critter stays out of reach
        CHECK(map->GetCrittersAtScreen(beside, 0).empty());

        auto widened_hits {Client_Map_GetCrittersAtScreenPos(map, beside, extra_range)};
        REQUIRE(widened_hits.size() == 2);
        CHECK(widened_hits[0] == top);
        CHECK(widened_hits[1] == bottom);
        CHECK_THROWS_AS(Client_Map_GetCrittersAtScreenPos(map, beside, -1), ScriptException);

        ipos32 distant_pixel {map->MapToScreenPos({distant_rect.x + distant_rect.width / 2, distant_rect.y + distant_rect.height / 2})};
        auto distant_hits {map->GetCrittersAtScreen(distant_pixel, 0)};
        REQUIRE(distant_hits.size() == 1);
        CHECK(distant_hits[0] == distant);

        bottom->SetSpriteVisiblity(false);
        REQUIRE_FALSE(bottom->IsMapSpriteVisible());

        auto visible_hits {map->GetCrittersAtScreen(beside, extra_range)};
        REQUIRE(visible_hits.size() == 1);
        CHECK(visible_hits[0] == top);
    }
}

TEST_CASE("MapViewDynamicRoofGroupsFollowCoverageChanges")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedClientSettings(settings);
    BakerTests::OverrideSetting(settings.Common.Packaged, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
    auto client {safe_alloc::make_refcounted<ClientEngine>(&settings, MakeMapViewHitTestResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("HitTestMap")), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    map->EnableMapperMode();
    hstring roof_pid {client->Hashes.to_hashed_string("HitTestRoof")};
    int16_t step {numeric_cast<int16_t>(settings.Geometry.MapTileStep)};

    for (int16_t parity {0}; parity < 2; parity++) {
        mpos left {static_cast<int16_t>(6 + parity), static_cast<int16_t>(6 + parity)};
        mpos middle {static_cast<int16_t>(left.x + step), left.y};
        mpos right {static_cast<int16_t>(middle.x + step), left.y};
        auto a {map->AddMapperItem(roof_pid, left, nullptr)};
        auto b {map->AddMapperItem(roof_pid, middle, nullptr)};
        auto c {map->AddMapperItem(roof_pid, right, nullptr)};
        map->SetHiddenRoof(left);
        REQUIRE(map->GetField(left).RoofNum != 0);
        CHECK(map->GetField(left).RoofNum == map->GetField(right).RoofNum);
        CHECK(map->GetHiddenRoofNum() == map->GetField(left).RoofNum);

        map->DestroyItem(b);
        map->EnsureRoofNums();
        CHECK(map->GetField(middle).RoofNum == 0);
        CHECK(map->GetField(left).RoofNum != map->GetField(right).RoofNum);
        CHECK(map->GetHiddenRoofNum() == map->GetField(left).RoofNum);

        b = map->AddMapperItem(roof_pid, middle, nullptr);
        map->EnsureRoofNums();
        CHECK(map->GetField(left).RoofNum == map->GetField(right).RoofNum);
        map->MoveItem(b, mpos {middle.x, static_cast<int16_t>(middle.y + 3 * step)});
        map->EnsureRoofNums();
        CHECK(map->GetField(middle).RoofNum == 0);
        CHECK(map->GetField(left).RoofNum != map->GetField(right).RoofNum);
        map->DestroyItem(a);
        CHECK(map->GetHiddenRoofNum() == 0);
        map->DestroyItem(b);
        map->DestroyItem(c);
        map->EnsureRoofNums();
        CHECK(map->GetField(right).RoofNum == 0);
    }
}

FO_END_NAMESPACE
