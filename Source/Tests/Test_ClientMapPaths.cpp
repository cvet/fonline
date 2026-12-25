// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "Application.h"
#include "Client.h"
#include "CritterHexView.h"
#include "ItemHexView.h"
#include "MapView.h"
#include "ScriptSystem.h"
#include "Test_BakerHelpers.h"

FO_BEGIN_NAMESPACE

FO_SCRIPT_API vector<mdir> Client_Map_GetPath(ptr<MapView> self, ptr<CritterView> cr, mpos toHex, int32_t cut);
FO_SCRIPT_API vector<mdir> Client_Map_GetPath(ptr<MapView> self, mpos fromHex, mpos toHex, int32_t cut);
FO_SCRIPT_API vector<mdir> Client_Map_GetPath(ptr<MapView> self, mpos fromHex, mpos toHex, int32_t cut, ScriptFunc<bool, ptr<ItemView>> gagCallback);
FO_SCRIPT_API int32_t Client_Map_GetPathLength(ptr<MapView> self, ptr<CritterView> cr, mpos toHex, int32_t cut);

static auto MakeClientMapPathResources() -> FileSystem
{
    auto metadata {BakerTests::MakeEmptyMetadataBlob()};
    auto compiler_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("ClientMapPathCompiler")};
    compiler_source->AddFile("Metadata.fometa-client", metadata);
    FileSystem compiler_resources {};
    compiler_resources.AddCustomSource(std::move(compiler_source));
    BakerClientEngine compiler {compiler_resources};
    auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("ClientMapPathRuntime")};
    source->AddFile("Metadata.fometa-client", metadata);
    source->AddDefaultFont();
#if FO_ANGELSCRIPT_SCRIPTING
    source->AddFile("ClientMapPath.fos-bin-client", BakerTests::CompileInlineScripts(&compiler, "ClientMapPathScripts", {{"Scripts/Path.fos", "void PathFixtureEntry() {}"}}, [](string_view message) { FAIL(message); }));
#endif
    vector<pair<string, function<void(ProtoMap&)>>> maps {};
    maps.emplace_back("PathMap", [](ProtoMap& proto) { proto.SetSize(msize {40, 40}); });
    source->AddFile("PathMap.fopro-bin-client", BakerTests::MakeMultiProtoResourceBlob<ProtoMap>(compiler, compiler.Hashes.to_hashed_string("Map"), maps));
    vector<pair<string, function<void(ProtoItem&)>>> items {};
    items.emplace_back("PathWall", [&compiler](ProtoItem& proto) {
        proto.SetIsWall(true);
        proto.SetPicMap(compiler.Hashes.to_hashed_string("Path.png"));
    });
    items.emplace_back("PathGag", [&compiler](ProtoItem& proto) {
        proto.SetIsGag(true);
        proto.SetNoBlock(false);
        proto.SetShootThru(true);
        proto.SetPicMap(compiler.Hashes.to_hashed_string("Path.png"));
    });
    source->AddFile("PathWall.fopro-bin-client", BakerTests::MakeMultiProtoResourceBlob<ProtoItem>(compiler, compiler.Hashes.to_hashed_string("Item"), items));
    vector<pair<string, function<void(ProtoCritter&)>>> critters {};
    critters.emplace_back("PathCritter", [](ProtoCritter& proto) { proto.SetPathfindingObstacle(true); });
    critters.emplace_back("PathGroupCritter", [](ProtoCritter& proto) {
        proto.SetPathfindingObstacle(true);
        proto.SetMovementGroup(ident_t {77});
    });
    critters.emplace_back("PathDeadCritter", nullptr);
    source->AddFile("PathCritter.fopro-bin-client", BakerTests::MakeMultiProtoResourceBlob<ProtoCritter>(compiler, compiler.Hashes.to_hashed_string("Critter"), critters));
    source->AddFile("Path.png", BakerTests::MakeMinimalBakedSprite(2, 2));
    FileSystem resources {};
    resources.AddCustomSource(std::move(source));
    return resources;
}

TEST_CASE("ClientCritterPathsKeepExactCenterAndCutNearMultihexBody")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedClientSettings(settings);
    BakerTests::OverrideSetting(settings.Common.Packaged, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
    auto client {safe_alloc::make_refcounted<ClientEngine>(&settings, MakeClientMapPathResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, client->GetProtoMap(client->Hashes.to_hashed_string("PathMap")), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    ProtoCritter proto {client->Hashes.to_hashed_string("PathBody"), client->GetPropertyRegistrar("Critter")};
    proto.SetMultihex(2);
    auto cr {safe_alloc::make_refcounted<CritterHexView>(map, ident_t {1002}, &proto)};
    auto destroy_cr {scope_exit([&cr]() noexcept { safe_call([&cr] { cr->DestroySelf(); }); })};
    cr->SetHex(mpos {20, 20});

    SECTION("ExactTargetsInsideAndOutsideTheBodyRadius")
    {
        for (int32_t distance : {0, 1, 2, 3, 5}) {
            mpos target {cr->GetHex()};
            for (int32_t step = 0; step < distance; step++) {
                bool moved {GeometryHelper::MoveHexByDir(target, hdir::NorthEast, map->GetSize())};
                REQUIRE(moved);
            }
            auto path {Client_Map_GetPath(map, cr, target, 0)};
            CHECK(path.size() == numeric_cast<size_t>(distance));
            CHECK(Client_Map_GetPathLength(map, cr, target, 0) == distance);
            mpos endpoint {cr->GetHex()};

            for (mdir dir : path) {
                bool moved {GeometryHelper::MoveHexByDir(endpoint, dir, map->GetSize())};
                REQUIRE(moved);
            }

            CHECK(endpoint == target);
        }
    }

    SECTION("PositiveCutIsOnlyTheRequestedCenterDistance")
    {
        mpos target {cr->GetHex()};
        for (int32_t step = 0; step < 3; step++) {
            bool moved {GeometryHelper::MoveHexByDir(target, hdir::NorthEast, map->GetSize())};
            REQUIRE(moved);
        }
        auto path {Client_Map_GetPath(map, cr, target, 1)};
        CHECK(path.size() == 2);
        CHECK(Client_Map_GetPathLength(map, cr, target, 1) == 2);
        CHECK(Client_Map_GetPath(map, cr, target, 3).empty());
        CHECK(Client_Map_GetPathLength(map, cr, target, 3) == 0);
    }

    SECTION("NearbyBlockedTargetHasNoPathOrLength")
    {
        mpos target {cr->GetHex()};
        bool moved {GeometryHelper::MoveHexByDir(target, hdir::NorthEast, map->GetSize())};
        REQUIRE(moved);
        map->EnableMapperMode();
        map->AddMapperItem(client->Hashes.to_hashed_string("PathWall"), target, nullptr);
        CHECK(Client_Map_GetPath(map, cr, target, 0).empty());
        CHECK(Client_Map_GetPathLength(map, cr, target, 0) == 0);
    }
}

// The client foresees who holds a hex by the time the server gets the player's critter there
TEST_CASE("ClientForeseesCrittersInTheWay")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedClientSettings(settings);
    BakerTests::OverrideSetting(settings.Common.Packaged, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
    BakerTests::OverrideSetting(settings.Geometry.CritterBlockPass, true);
    auto client {safe_alloc::make_refcounted<ClientEngine>(&settings, MakeClientMapPathResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1005}, client->GetProtoMap(client->Hashes.to_hashed_string("PathMap")), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    map->EnableMapperMode();

    // Sixteen projected pixels to the first border and thirty-two to every next one at this speed
    constexpr uint16_t speed {320};
    timespan now {};
    auto in_ms {[](int32_t time_ms) -> timespan { return std::chrono::milliseconds {time_ms}; }};
    auto add {[&](string_view pid, mpos hex) { return map->AddMapperCritter(client->Hashes.to_hashed_string(pid), hex, mdir {}, nullptr); }};
    auto walk {[&](ptr<CritterHexView> cr, hdir dir, size_t steps) { cr->SetMoving(safe_alloc::make_refcounted<MovingContext>(map->GetSize(), speed, vector<mdir>(steps, mdir {dir}), vector<uint16_t> {numeric_cast<uint16_t>(steps)}, client->GameTime.GetFrameTime(), timespan::zero, cr->GetHex(), ipos16 {}, ipos16 {})); }};
    auto cr {add("PathCritter", mpos {10, 20})};
    // The hexes of a straight walk from this critter
    auto ahead {[&](int32_t steps) -> mpos {
        mpos hex {10, 20};

        for (int32_t i {0}; i < steps; i++) {
            REQUIRE(GeometryHelper::MoveHexByDir(hex, hdir::West, map->GetSize()));
        }

        return hex;
    }};
    mpos next_hex {ahead(1)};
    mpos far_hex {ahead(3)};

    SECTION("RestingCritterHoldsItsHex")
    {
        auto other {add("PathCritter", next_hex)};
        auto blocker {map->FindPassBlocker(cr, next_hex, 0, in_ms(500))};
        REQUIRE(blocker.has_value());
        CHECK(blocker->CritterId == other->GetId());
        CHECK(blocker->Resting);
        CHECK_FALSE(blocker->HeadOn);
        CHECK(map->FindStopBlocker(cr, next_hex, now).has_value());
        CHECK_FALSE(map->FindPassBlocker(cr, mpos {9, 20}, 0, now).has_value());

        // A wider body meets it a hex earlier
        CHECK(map->FindPassBlocker(cr, mpos {12, 20}, 1, now).has_value());

        cr->SetPassingCritterId(other->GetId());
        CHECK_FALSE(map->FindPassBlocker(cr, next_hex, 0, now).has_value());
    }

    SECTION("LeavingCritterFreesItsHexInTime")
    {
        auto other {add("PathCritter", next_hex)};
        walk(other, hdir::West, 8);

        auto blocker {map->FindPassBlocker(cr, next_hex, 0, in_ms(25))};
        REQUIRE(blocker.has_value());
        CHECK_FALSE(blocker->Resting);
        CHECK_FALSE(map->FindPassBlocker(cr, next_hex, 0, in_ms(100)).has_value());
        CHECK(map->FindPassBlocker(cr, far_hex, 0, in_ms(200)).has_value());
        CHECK_FALSE(map->FindStopBlocker(cr, far_hex, in_ms(200)).has_value());
    }

    SECTION("ComingCritterStandsInFrontOfTheOneItCannotPass")
    {
        auto other {add("PathCritter", ahead(4))};
        walk(other, hdir::East, 8);

        // However far ahead one looks, it has not walked through this critter
        for (int32_t steps : {3, 5, 20}) {
            auto blocker {map->FindPassBlocker(cr, next_hex, 0, in_ms(100 * steps))};
            REQUIRE(blocker.has_value());
            CHECK(blocker->HeadOn);
            CHECK_FALSE(blocker->Resting);
        }

        CHECK_FALSE(map->FindPassBlocker(cr, next_hex, 0, in_ms(100)).has_value());
    }

    SECTION("OneThatMayBePassedDoesNotHideAnother")
    {
        auto coming {add("PathGroupCritter", next_hex)};
        walk(coming, hdir::East, 4);
        auto blocker {map->FindPassBlocker(cr, next_hex, 0, now)};
        REQUIRE(blocker.has_value());
        CHECK(blocker->HeadOn);

        auto resting {add("PathGroupCritter", next_hex)};
        blocker = map->FindPassBlocker(cr, next_hex, 0, now);
        REQUIRE(blocker.has_value());
        CHECK(blocker->CritterId == resting->GetId());
        CHECK_FALSE(blocker->HeadOn);
    }

    SECTION("ArrivedCritterRestsWhereItsWayEnds")
    {
        auto other {add("PathCritter", mpos {13, 17})};
        vector<mdir> way {hdir::SouthEast, hdir::SouthEast, hdir::SouthEast};
        mpos end_hex {other->GetHex()};

        for (mdir dir : way) {
            REQUIRE(GeometryHelper::MoveHexByDir(end_hex, dir, map->GetSize()));
        }

        walk(other, hdir::SouthEast, way.size());
        CHECK_FALSE(map->FindStopBlocker(cr, end_hex, in_ms(100)).has_value());

        auto blocker {map->FindStopBlocker(cr, end_hex, in_ms(400))};
        REQUIRE(blocker.has_value());
        CHECK(blocker->Resting);
    }

    SECTION("DeadAndGroupedCrittersAreNoObstacle")
    {
        add("PathDeadCritter", next_hex);
        CHECK_FALSE(map->FindPassBlocker(cr, next_hex, 0, now).has_value());

        auto member {add("PathGroupCritter", mpos {20, 20})};
        add("PathGroupCritter", mpos {21, 20});
        CHECK_FALSE(map->FindPassBlocker(member, mpos {21, 20}, 0, now).has_value());
        CHECK_FALSE(map->FindStopBlocker(member, mpos {21, 20}, now).has_value());
        add("PathCritter", mpos {19, 20});
        CHECK(map->FindPassBlocker(member, mpos {19, 20}, 0, now).has_value());
    }

    SECTION("WayTakesItsFirstStepRoundTheOneInFront")
    {
        add("PathCritter", next_hex);
        mpos target {18, 20};
        MapView::CritterWay critter_way {.LookAhead = now};
        auto way {map->FindPath(cr, cr->GetHex(), target, 0, {}, {}, &critter_way)};
        REQUIRE(way.has_value());
        REQUIRE_FALSE(way->DirSteps.empty());
        CHECK(target == mpos {18, 20});

        mpos first_hex {cr->GetHex()};
        REQUIRE(GeometryHelper::MoveHexByDir(first_hex, way->DirSteps.front(), map->GetSize()));
        CHECK(first_hex != next_hex);
        CHECK(critter_way.MetBlockers.size() == 1);
    }

    SECTION("CritterMetBeforeStaysAWallWhileItRests")
    {
        // A passage of three hexes with one critter in each: only the first two are beside the one that asks
        for (int32_t y {0}; y < map->GetSize().height; y++) {
            if (y < 19 || y > 21) {
                map->AddMapperItem(client->Hashes.to_hashed_string("PathWall"), map->GetSize().from_raw_pos(12, y), nullptr);
            }
        }

        vector<ident_t> row {};

        for (int32_t y {19}; y <= 21; y++) {
            row.emplace_back(add("PathCritter", map->GetSize().from_raw_pos(12, y))->GetId());
        }

        mpos from {11, 20};
        map->DestroyCritter(cr);
        auto asking_cr {add("PathCritter", from)};
        mpos target {20, 20};
        MapView::CritterWay critter_way {.LookAhead = now};
        CHECK(map->FindPath(asking_cr, from, target, 0, {}, {}, &critter_way).has_value());
        CHECK_FALSE(critter_way.MetBlockers.empty());
        CHECK(critter_way.MetBlockers.size() < row.size());

        critter_way.MetBlockers = row;
        target = mpos {20, 20};
        CHECK_FALSE(map->FindPath(asking_cr, from, target, 0, {}, {}, &critter_way).has_value());

        // One that sets out gives its hex back
        walk(map->GetCritter(row[2]).as_ptr(), hdir::West, 8);
        target = mpos {20, 20};
        critter_way.LookAhead = in_ms(100);
        CHECK(map->FindPath(asking_cr, from, target, 0, {}, {}, &critter_way).has_value());
    }

    SECTION("WayToATakenHexEndsBesideIt")
    {
        add("PathCritter", mpos {18, 20});
        mpos target {18, 20};
        MapView::CritterWay critter_way {.LookAhead = now};
        auto way {map->FindPath(cr, cr->GetHex(), target, 0, {}, {}, &critter_way)};
        REQUIRE(way.has_value());
        CHECK(GeometryHelper::GetDistance(target, mpos {18, 20}) == 1);

        // Without a look-ahead critters close nothing
        mpos plain_target {18, 20};
        REQUIRE(map->FindPath(cr, cr->GetHex(), plain_target, 0).has_value());
        CHECK(plain_target == mpos {18, 20});
    }

    SECTION("WayToATakenHexBesideTheCritterIsOverAtOnce")
    {
        add("PathCritter", next_hex);
        mpos target {next_hex};
        MapView::CritterWay critter_way {.LookAhead = now};
        auto way {map->FindPath(cr, cr->GetHex(), target, 0, {}, {}, &critter_way)};
        REQUIRE(way.has_value());
        CHECK(way->DirSteps.empty());
        CHECK(target == cr->GetHex());
    }

    SECTION("StandingCritterStaysOnTheHexItWasSettledOn")
    {
        // The nearer centre is that of the taken hex, so the walker is settled on its own one
        ipos32 hex_offset {GeometryHelper::GetHexOffset(cr->GetHex(), next_hex)};
        ipos16 reaching_offset {numeric_cast<int16_t>(hex_offset.x * 2 / 3), numeric_cast<int16_t>(hex_offset.y * 2 / 3)};
        auto other {add("PathCritter", next_hex)};
        mpos own_hex {cr->GetHex()};
        walk(cr, hdir::West, 1);
        cr->SetHexOffset(reaching_offset);
        cr->StopMoving();
        REQUIRE(cr->GetHex() == own_hex);
        REQUIRE(cr->GetHexOffset() == reaching_offset);

        // What is left of the step is drawn from inside the hex once the critter rests, as the server keeps it
        cr->RefreshOffs();
        ipos32 drawn_offset {cr->GetSpriteOffset()};
        cr->PullOffsetIntoHex();
        ipos16 inner_offset {cr->GetHexOffset()};
        mpos inner_hex {own_hex};
        ipos16 inner_normalized_offset {inner_offset};
        REQUIRE(GeometryHelper::NormalizeHexOffset(inner_hex, inner_normalized_offset, map->GetSize()));
        CHECK(inner_hex == own_hex);
        CHECK(inner_offset != ipos16 {});
        CHECK(cr->GetSpriteOffset() == drawn_offset);
        cr->PullOffsetIntoHex();
        CHECK(cr->GetHexOffset() == inner_offset);
        cr->SetHexOffset(reaching_offset);

        // The server knows it there, so the freed hex does not take it over
        map->MoveCritter(other, far_hex, false);
        cr->StopMoving();
        CHECK(cr->GetHex() == own_hex);
        CHECK(cr->GetHexOffset() == reaching_offset);

        // One stopped on its way is settled anew
        walk(cr, hdir::West, 1);
        cr->SetHexOffset(reaching_offset);
        cr->StopMoving();
        CHECK(cr->GetHex() == next_hex);
    }

    SECTION("HeldDirectionStopsAtTheOneInFront")
    {
        add("PathCritter", next_hex);
        auto make_input {[&cr]() -> TraceDirectionInput {
            TraceDirectionInput input {};
            input.StartHex = cr->GetHex();
            input.RayHex = cr->GetHex();
            input.Dir = mdir {hdir::West};
            input.MaxSteps = 6;
            return input;
        }};

        CHECK(map->TraceMoveWay(make_input()).Steps.size() == 6);
        CHECK(map->TraceMoveWay(make_input(), cr, now).Steps.empty());
    }
}

static auto ClientMapPathAllowGag(ptr<ItemView> item) -> bool
{
    return item->GetIsGag();
}

static auto ClientMapPathRefuseGag(ptr<ItemView> item) -> bool
{
    ignore_unused(item);

    return false;
}

TEST_CASE("ClientGagPathWithCutUsesCallbackAcrossBlockedBarrier")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedClientSettings(settings);
    BakerTests::OverrideSetting(settings.Common.Packaged, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
    auto client {safe_alloc::make_refcounted<ClientEngine>(&settings, MakeClientMapPathResources(), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1003}, client->GetProtoMap(client->Hashes.to_hashed_string("PathMap")), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    map->EnableMapperMode();
    mpos from {10, 20};
    mpos to {30, 20};
    mpos gap {20, 20};
    int32_t direct_distance {GeometryHelper::GetDistance(from, to)};
    REQUIRE(direct_distance == 20);

    auto wall {map->AddMapperItem(client->Hashes.to_hashed_string("PathWall"), mpos {20, 0}, nullptr)};

    for (int32_t y = 1; y < 40; y++) {
        if (y == 20) {
            continue;
        }

        map->AddMapperItem(client->Hashes.to_hashed_string("PathWall"), map->GetSize().from_raw_pos(20, y), nullptr);
    }

    auto gag {map->AddMapperItem(client->Hashes.to_hashed_string("PathGag"), gap, nullptr)};
    ScriptFuncDesc callback_desc {};
    callback_desc.Call = NativeDataCaller::NativeCall<&ClientMapPathAllowGag>;
    ScriptFunc<bool, ptr<ItemView>> callback {&callback_desc};
    bool called {callback.Call(gag)};
    REQUIRE(called);
    CHECK(callback.GetResult());
    called = callback.Call(wall);
    REQUIRE(called);
    CHECK_FALSE(callback.GetResult());

    CHECK(Client_Map_GetPath(map, from, to, 0).empty());

    SECTION("TrueCallbackCutZeroReachesExactTarget")
    {
        auto exact {Client_Map_GetPath(map, from, to, 0, ScriptFunc<bool, ptr<ItemView>> {&callback_desc})};
        REQUIRE_FALSE(exact.empty());
        CHECK(exact.size() == numeric_cast<size_t>(direct_distance));
        mpos endpoint {from};

        for (mdir dir : exact) {
            bool moved {GeometryHelper::MoveHexByDir(endpoint, dir, map->GetSize())};
            REQUIRE(moved);
        }

        CHECK(endpoint == to);
    }

    SECTION("TrueCallbackCutOneStopsExactlyOneHexShort")
    {
        auto shortened {Client_Map_GetPath(map, from, to, 1, ScriptFunc<bool, ptr<ItemView>> {&callback_desc})};
        REQUIRE_FALSE(shortened.empty());
        CHECK(shortened.size() == numeric_cast<size_t>(direct_distance - 1));
        mpos endpoint {from};

        for (mdir dir : shortened) {
            bool moved {GeometryHelper::MoveHexByDir(endpoint, dir, map->GetSize())};
            REQUIRE(moved);
        }

        CHECK(GeometryHelper::GetDistance(endpoint, to) == 1);
    }

    SECTION("RefusingCallbackCannotCrossTheGagGap")
    {
        ScriptFuncDesc refuse_desc {};
        refuse_desc.Call = NativeDataCaller::NativeCall<&ClientMapPathRefuseGag>;
        ScriptFunc<bool, ptr<ItemView>> refuse {&refuse_desc};
        bool called_refuse {refuse.Call(gag)};
        REQUIRE(called_refuse);
        CHECK_FALSE(refuse.GetResult());

        CHECK(Client_Map_GetPath(map, from, to, 0, ScriptFunc<bool, ptr<ItemView>> {&refuse_desc}).empty());
        CHECK(Client_Map_GetPath(map, from, to, 1, ScriptFunc<bool, ptr<ItemView>> {&refuse_desc}).empty());
    }

    SECTION("SolidNonGagReplacementAtGapBlocksTrueCallback")
    {
        // DestroyItem drops the registry and field entry, so the borrowed gag is not used past this point
        map->DestroyItem(gag);
        CHECK(map->GetItemsOnHex(gap).empty());

        auto solid {map->AddMapperItem(client->Hashes.to_hashed_string("PathWall"), gap, nullptr)};
        CHECK(map->GetItemsOnHex(gap).size() == numeric_cast<size_t>(1));
        CHECK_FALSE(solid->GetIsGag());

        bool called_solid {callback.Call(solid)};
        REQUIRE(called_solid);
        CHECK_FALSE(callback.GetResult());

        CHECK(Client_Map_GetPath(map, from, to, 0, ScriptFunc<bool, ptr<ItemView>> {&callback_desc}).empty());
        CHECK(Client_Map_GetPath(map, from, to, 1, ScriptFunc<bool, ptr<ItemView>> {&callback_desc}).empty());
    }

    SECTION("CutCoveringTheWholeRouteReturnsEmpty")
    {
        CHECK(Client_Map_GetPath(map, from, to, direct_distance + 1, ScriptFunc<bool, ptr<ItemView>> {&callback_desc}).empty());
    }

    SECTION("NegativeCutNormalizesToExactTarget")
    {
        auto negative {Client_Map_GetPath(map, from, to, -1, ScriptFunc<bool, ptr<ItemView>> {&callback_desc})};
        REQUIRE_FALSE(negative.empty());
        CHECK(negative.size() == numeric_cast<size_t>(direct_distance));
        mpos endpoint {from};

        for (mdir dir : negative) {
            bool moved {GeometryHelper::MoveHexByDir(endpoint, dir, map->GetSize())};
            REQUIRE(moved);
        }

        CHECK(endpoint == to);
    }

    SECTION("InvalidEndpointsAndNullCallbackAreRejected")
    {
        CHECK_THROWS_AS(Client_Map_GetPath(map, mpos {-1, 20}, to, 0, ScriptFunc<bool, ptr<ItemView>> {&callback_desc}), ScriptException);
        CHECK_THROWS_AS(Client_Map_GetPath(map, from, mpos {30, 40}, 0, ScriptFunc<bool, ptr<ItemView>> {&callback_desc}), ScriptException);
        CHECK_THROWS_AS(Client_Map_GetPath(map, from, to, 0, ScriptFunc<bool, ptr<ItemView>> {}), ScriptException);
    }
}

FO_END_NAMESPACE
