// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "EntitySync.h"
#include "Item.h"
#include "Location.h"
#include "MapScene.h"
#include "Movement.h"
#include "Test_ServerMapOperationsHelpers.h"
#include "WorkerPool.h"

FO_BEGIN_NAMESPACE

using namespace ServerMapOperationsTests;

auto Common_Game_GetProtoItem(ptr<BaseEngine> engine, hstring pid) -> ptr<ProtoItem>;
auto Server_Map_AddItem(ptr<Map> self, mpos hex, mdir dir, hstring protoId) -> ptr<Item>;
auto Server_Map_AddItem(ptr<Map> self, mpos hex, mdir dir, ptr<ProtoItem> proto) -> ptr<Item>;
auto Server_Game_MoveItem(ptr<ServerEngine> server, ptr<Item> item, ptr<Map> toMap, mpos toHex) -> nptr<Item>;
auto Server_Game_MoveItem(ptr<ServerEngine> server, ptr<Item> item, ptr<Map> toMap, mpos toHex, mdir toDir) -> nptr<Item>;
auto Server_Game_GetDistance(ptr<ServerEngine> server, ptr<Critter> cr1, ptr<Critter> cr2) -> int32_t;
auto Server_Game_GetDistance(ptr<ServerEngine> server, ptr<Item> item1, ptr<Item> item2) -> int32_t;
auto Server_Game_GetDistance(ptr<ServerEngine> server, ptr<Critter> cr, mpos hex) -> int32_t;
auto Server_Game_GetDistance(ptr<ServerEngine> server, mpos hex, ptr<Critter> cr) -> int32_t;
auto Server_Game_GetContactHexes(ptr<ServerEngine> server, ptr<Critter> cr1, ptr<Critter> cr2, mpos& hex1, mpos& hex2) -> int32_t;
auto Server_Game_GetContactHexes(ptr<ServerEngine> server, ptr<Item> item1, ptr<Item> item2, mpos& hex1, mpos& hex2) -> int32_t;
auto Server_Game_GetContactHexes(ptr<ServerEngine> server, ptr<Critter> cr, ptr<Item> item, mpos& crHex, mpos& itemHex) -> int32_t;
auto Server_Game_GetContactHexes(ptr<ServerEngine> server, ptr<Item> item, ptr<Critter> cr, mpos& itemHex, mpos& crHex) -> int32_t;
auto Server_Game_GetContactHexes(ptr<ServerEngine> server, ptr<Critter> cr, ptr<StaticItem> staticItem, mpos& crHex, mpos& itemHex) -> int32_t;
auto Server_Game_GetContactHexes(ptr<ServerEngine> server, ptr<StaticItem> staticItem, ptr<Critter> cr, mpos& itemHex, mpos& crHex) -> int32_t;
auto Server_Game_GetContactHexes(ptr<ServerEngine> server, ptr<Critter> cr, mpos hex, mpos& crHex, mpos& outHex) -> int32_t;
auto Server_Game_GetContactHexes(ptr<ServerEngine> server, mpos hex, ptr<Critter> cr, mpos& outHex, mpos& crHex) -> int32_t;
auto Server_Game_GetContactHexes(ptr<ServerEngine> server, ptr<Item> item, mpos hex, mpos& itemHex, mpos& outHex) -> int32_t;
auto Server_Game_GetContactHexes(ptr<ServerEngine> server, mpos hex, ptr<Item> item, mpos& outHex, mpos& itemHex) -> int32_t;
auto Server_Game_GetDistance(ptr<ServerEngine> server, ptr<Critter> cr, ptr<Item> item) -> int32_t;
auto Server_Game_GetDistance(ptr<ServerEngine> server, ptr<Item> item, ptr<Critter> cr) -> int32_t;
auto Server_Game_GetDistance(ptr<ServerEngine> server, ptr<Critter> cr, ptr<StaticItem> staticItem) -> int32_t;
auto Server_Game_GetDistance(ptr<ServerEngine> server, ptr<StaticItem> staticItem, ptr<Critter> cr) -> int32_t;
auto Server_Game_GetDistance(ptr<ServerEngine> server, ptr<Item> item, mpos hex) -> int32_t;
auto Server_Game_GetDistance(ptr<ServerEngine> server, mpos hex, ptr<Item> item) -> int32_t;
auto Server_Game_GetStaticItemsForProtoMap(ptr<ServerEngine> server, ptr<ProtoMap> proto) -> vector<ptr<StaticItem>>;
auto Server_Item_GetFootprintHexes(ptr<Item> self) -> vector<mpos>;
auto Server_Map_GetStaticItemFootprintHexes(ptr<Map> self, ptr<StaticItem> staticItem) -> vector<mpos>;
auto Server_Map_GetItemFootprintHexes(ptr<Map> self, ptr<ProtoItem> proto, mpos hex, mdir dir) -> vector<mpos>;
auto Common_Game_GetSpriteAngles(ptr<BaseEngine> engine, hstring picMap) -> vector<int16_t>;
auto Common_Game_ResolveSpriteAngle(ptr<BaseEngine> engine, hstring picMap, mdir dir) -> mdir;
auto Server_Map_IsMoveDestination(ptr<Map> self, mpos hex, CritterFindType findType, nptr<Critter> ignoreCr) -> bool;
auto Server_Critter_ReserveMoveDestination(ptr<Critter> self, mpos hex) -> void;
auto Server_Critter_ClearMoveDestinationReservation(ptr<Critter> self) -> void;

TEST_CASE("MapManagerLoadsStaticMapEntities")
{
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};
    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    hstring static_map_pid {server->Hashes.to_hashed_string("StaticMap")};
    hstring static_critter_pid {server->Hashes.to_hashed_string("TestStaticCritter")};
    hstring visible_item_pid {server->Hashes.to_hashed_string("TestStaticItem")};
    hstring hidden_item_pid {server->Hashes.to_hashed_string("TestStaticHiddenItem")};
    auto map_proto {server->GetProtoMap(static_map_pid)};
    REQUIRE(map_proto);

    auto static_map {server->MapMngr.GetStaticMap(map_proto)};

    const_span<StaticMap::CritterBillet> critter_billets {static_map->GetCritterBillets()};
    REQUIRE(critter_billets.size() == 1);
    CHECK(critter_billets.front().first == ident_t {11});
    CHECK(critter_billets.front().second->GetProtoId() == static_critter_pid);
    CHECK(critter_billets.front().second->GetHex() == mpos {10, 11});

    REQUIRE(static_map->GetOwnedItemBillets().size() == 2);
    REQUIRE(static_map->GetStaticItems().size() == 2);
    REQUIRE(static_map->HasStaticItem(ident_t {21}));
    REQUIRE(static_map->HasStaticItem(ident_t {22}));

    auto visible_item {static_map->GetStaticItem(ident_t {21})};
    auto hidden_item {static_map->GetStaticItem(ident_t {22})};
    REQUIRE(visible_item);
    REQUIRE(hidden_item);
    CHECK(visible_item->GetProtoId() == visible_item_pid);
    CHECK(hidden_item->GetProtoId() == hidden_item_pid);
    CHECK(visible_item->GetHex() == mpos {12, 13});
    CHECK(hidden_item->GetHex() == mpos {14, 15});

    const auto& visible_field {static_map->GetField(mpos {12, 13})};
    CHECK(std::ranges::find(visible_field.StaticItems, visible_item) != visible_field.StaticItems.end());
    CHECK(visible_field.MoveBlocked);
    CHECK(visible_field.ShootBlocked);

    const auto& hidden_field {static_map->GetField(mpos {14, 15})};
    CHECK(std::ranges::find(hidden_field.StaticItems, hidden_item) != hidden_field.StaticItems.end());
    CHECK(hidden_field.MoveBlocked);
    CHECK(hidden_field.ShootBlocked);
}

TEST_CASE("MapSceneRecordsCoveredBoundariesWithPublicEquipmentAndSelectedVisuals")
{
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    hstring location_pid {server->Hashes.to_hashed_string("TestLocation")};
    hstring map_pid {server->Hashes.to_hashed_string("TestMap")};
    hstring critter_pid {server->Hashes.to_hashed_string("TestCritter")};
    hstring item_pid {server->Hashes.to_hashed_string("TestItem")};
    auto location {server->MapMngr.CreateLocation(location_pid, vector<hstring> {map_pid})};
    ptr<Map> map {location->GetMaps().front()};
    auto cr {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, mpos {20, 20}, mdir {60})};
    auto item {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), true)};
    cr->SetScaleFactor(1100);

    MapSceneOptions options {};
    options.IncludeBoundaries = true;
    options.IncludePublicEquipment = true;
    auto scale {server->GetPropertyRegistrar(Critter::ENTITY_TYPE_NAME)->FindProperty("ScaleFactor")};
    REQUIRE(scale);
    options.CritterVisuals.emplace_back(scale.as_ptr());

    options.SelectCritterAppearance = [](ptr<const Critter> subject, const MapSceneCritter& actor) {
        MapSceneAppearance appearance {};

        if (!actor.Visuals.empty() && actor.Visuals.front() == subject->GetScaleFactor()) {
            appearance.Layers.emplace_back(actor.Visuals.front());
        }

        if (!actor.Equipment.empty()) {
            appearance.Style = actor.Equipment.front().Proto;
        }

        return appearance;
    };

    // A compact selection stays in the actor. Longer selections must still retain every value
    MapSceneOptions selection {};
    selection.CritterVisuals.assign(24, scale.as_ptr());
    MapSceneFrame compact {CaptureMapScene(map, selection)};
    REQUIRE(compact.Critters.size() == 1);
    CHECK(compact.Critters.front().Visuals.inlined());
    REQUIRE(compact.Critters.front().Visuals.size() == 24);
    CHECK(compact.Critters.front().Visuals.back() == 1100);
    CHECK(compact.CaptureToHandoff == timespan::zero);

    selection.CritterVisuals.emplace_back(scale.as_ptr());
    MapSceneFrame extended {CaptureMapScene(map, selection)};
    REQUIRE(extended.Critters.size() == 1);
    REQUIRE(extended.Critters.front().Visuals.size() == 25);
    CHECK(extended.Critters.front().Visuals.back() == 1100);

    vector<MapSceneFrame> frames {};
    MapSceneRecorder observer {std::move(options), [&frames](MapSceneFrame&& frame) {
        frames.emplace_back(std::move(frame));
        return frames.size() < 3;
    }};

    nanotime before_create {nanotime::now()};
    observer.RecordBoundary(map, MapSceneMoment::Create);
    constexpr CritterItemSlot public_slot {static_cast<CritterItemSlot>(1)};
    item->SetCritterSlot(public_slot);
    cr->SetScaleFactor(1200);
    observer.RecordBoundary(map, MapSceneMoment::Destroy);

    MapSceneFrame minimal {CaptureMapScene(map)};
    REQUIRE(minimal.Critters.size() == 1);
    CHECK(minimal.Critters.front().Equipment.empty());
    CHECK(minimal.Critters.front().Visuals.empty());
    CHECK(minimal.Critters.front().Appearance.Layers.empty());
    CHECK_FALSE(minimal.Critters.front().Appearance.Style);

    item->SetHidden(true);
    observer.RecordBoundary(map, MapSceneMoment::Final);
    observer.RecordBoundary(map, MapSceneMoment::Create);
    CHECK_FALSE(observer.IsActive());
    REQUIRE(frames.size() == 3);
    CHECK(frames[0].Moment == MapSceneMoment::Create);
    CHECK(frames[0].CaptureToHandoff >= timespan::zero);
    CHECK(frames[0].CaptureToHandoff <= frames[0].Time - before_create);
    CHECK(frames[1].Moment == MapSceneMoment::Destroy);
    CHECK(frames[2].Moment == MapSceneMoment::Final);
    CHECK(frames[0].Time <= frames[1].Time);
    CHECK(frames[1].Time <= frames[2].Time);

    for (const auto& frame : frames) {
        REQUIRE(frame.Critters.size() == 1);
        REQUIRE(frame.Critters.front().Visuals.size() == 1);
    }

    CHECK(frames[0].Critters.front().Visuals.front() == 1100);
    CHECK(frames[0].Critters.front().Equipment.empty());
    CHECK(frames[1].Critters.front().Visuals.front() == 1200);
    REQUIRE(frames[1].Critters.front().Equipment.size() == 1);
    CHECK(frames[1].Critters.front().Equipment.front().Slot == 1);
    CHECK(frames[1].Critters.front().Equipment.front().Proto == item_pid);
    CHECK(frames[2].Critters.front().Equipment.empty());

    // A selected style sees only the public slot. Later property and visibility changes cannot alter a stored appearance
    CHECK(frames[0].Critters.front().Appearance.Layers == vector<int32_t> {1100});
    CHECK_FALSE(frames[0].Critters.front().Appearance.Style);
    CHECK(frames[1].Critters.front().Appearance.Layers == vector<int32_t> {1200});
    CHECK(frames[1].Critters.front().Appearance.Style == item_pid);
    CHECK_FALSE(frames[2].Critters.front().Appearance.Style);
}

TEST_CASE("CritterAttachmentSurvivesThrowingIsAttachedPostSetter", "[server][entity][attachments]")
{
    bool attaching {GENERATE(true, false)};
    CAPTURE(attaching);

    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    hstring location_pid {server->Hashes.to_hashed_string("TestLocation")};
    hstring map_pid {server->Hashes.to_hashed_string("TestMap")};
    hstring critter_pid {server->Hashes.to_hashed_string("TestCritter")};
    auto location {server->MapMngr.CreateLocation(location_pid, vector<hstring> {map_pid})};
    ptr<Map> map {location->GetMaps().front()};
    auto master {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, mpos {20, 20}, mdir {60})};
    auto rider {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, mpos {23, 20}, mdir {60})};

    if (!attaching) {
        REQUIRE_NOTHROW(rider->AttachToCritter(master));
    }

    struct AttachmentState
    {
        bool IsAttached {};
        ident_t MasterId {};
        bool HasRiders {};
        bool Empty {};
        bool OnlyRider {};
    };

    auto observe {[master, rider]() -> AttachmentState {
        auto riders {master->GetAttachedCritters()};
        return {rider->GetIsAttached(), rider->GetAttachMaster(), master->HasAttachedCritters(), riders.empty(), riders.size() == 1 && riders.front() == rider};
    }};

    auto check_state {[master](string_view stage, const AttachmentState& state, bool attached) {
        CAPTURE(stage);
        CHECK(state.IsAttached == attached);
        CHECK(state.MasterId == (attached ? master->GetId() : ident_t {}));
        CHECK(state.HasRiders == attached);
        CHECK(state.Empty == !attached);
        CHECK(state.OnlyRider == attached);
    }};
    check_state("before", observe(), !attaching);

    struct AttachmentProbe
    {
        bool Active {true};
        int32_t Calls {};
        AttachmentState Observed {};
    };

    // The property registrar outlives the locked map and may dispatch again during shutdown
    auto probe {safe_alloc::make_shared<AttachmentProbe>()};
    auto disarm {scope_exit([probe]() mutable noexcept { probe->Active = false; })};
    rider->GetPropertyIsAttached()->AddPostSetter([probe, rider, observe](nptr<Entity> entity, ptr<const Property>) mutable FO_DEFERRED {
        if (probe->Active && entity == rider) {
            probe->Calls++;
            probe->Observed = observe();
            throw GenericException("IsAttached post-setter failed");
        }
    });

    if (attaching) {
        CHECK_THROWS_WITH(rider->AttachToCritter(master), Catch::Matchers::ContainsSubstring("IsAttached post-setter failed"));
    }
    else {
        CHECK_THROWS_WITH(rider->DetachFromCritter(), Catch::Matchers::ContainsSubstring("IsAttached post-setter failed"));
    }

    CHECK(probe->Calls == 1);
    check_state("post-setter", probe->Observed, attaching);
    check_state("after throw", observe(), attaching);
}

TEST_CASE("MapScenePassTimingSeparatesLateStartsFromBusyMaps")
{
    using std::chrono::milliseconds;

    nanotime start {timespan {milliseconds {500}}};
    MapSceneRecorder recorder {MapSceneOptions {}, [](MapSceneFrame&&) { return true; }};
    MapSceneSchedule schedule {milliseconds {150}};

    for (int32_t offset : {0, 750, 900}) {
        nanotime begin {start + milliseconds {offset}};
        nanotime end {begin + milliseconds {10}};
        CHECK_FALSE(schedule.BeginPass(begin));
        timespan delay {schedule.EndPass(end, false)};
        CHECK(delay == milliseconds {140});
        recorder.RecordPass(begin, begin, end, delay, false);
    }

    const auto& report {recorder.GetPassReport()};
    CHECK(report.Full == 3);
    CHECK(report.Retry == 0);
    CHECK(report.MaxFullLag == milliseconds {600});
    CHECK(report.MaxRetryLag == timespan::zero);
    CHECK(report.MaxScan == milliseconds {10});
    CHECK(report.Longest.Start == start);
    CHECK(report.Longest.Wall == milliseconds {750});
    CHECK(report.Longest.Active == milliseconds {750});
    CHECK(report.Longest.Delay == milliseconds {140});
    CHECK(report.Longest.FullLag == milliseconds {600});
    CHECK(recorder.GetMissedSampleCount() == 0);
}

TEST_CASE("MapScenePassTimingKeepsOnlyAggregateLagByDefault")
{
    using std::chrono::milliseconds;

    nanotime start {timespan {milliseconds {500}}};
    MapSceneRecorder recorder {MapSceneOptions {}, [](MapSceneFrame&&) { return true; }};
    recorder.RecordPass(start, start, start + milliseconds {1}, milliseconds {10}, false);
    recorder.RecordPass(start + milliseconds {15}, start + milliseconds {15}, start + milliseconds {16}, milliseconds {10}, true, milliseconds {3});
    recorder.RecordPass(start + milliseconds {32}, start + milliseconds {32}, start + milliseconds {33}, milliseconds {10}, false, milliseconds {5});

    const auto& report {recorder.GetPassReport()};
    CHECK_FALSE(recorder.TracesPassTimings());
    CHECK_FALSE(recorder.MeasuresDispatchLag());
    CHECK(recorder.GetSlowCycles().empty());
    CHECK(report.SlowCount == 0);
    CHECK(report.Stored == 0);
    CHECK(report.Overwritten == 0);
    CHECK(report.Longest.RetryLag == milliseconds {4});
    CHECK(report.Longest.FullLag == milliseconds {6});
    CHECK(report.Longest.RetryDispatchLag == timespan::zero);
    CHECK(report.Longest.FullDispatchLag == timespan::zero);
    CHECK_THROWS_AS((void)recorder.GetTraceCycle(0), VerificationException);
}

TEST_CASE("MapScenePassTimingKeepsHoldsAndRetriesInTheirOwnCycle")
{
    using std::chrono::milliseconds;

    nanotime start {timespan {milliseconds {500}}};
    MapSceneOptions options {};
    options.TracePassTimings = true;
    MapSceneRecorder recorder {std::move(options), [](MapSceneFrame&&) { return true; }};
    recorder.RecordPass(start, start, start + milliseconds {2}, milliseconds {148}, false, milliseconds {20});
    CHECK(recorder.GetPassReport().Stored == 0);
    CHECK(recorder.GetPassReport().Longest.Wall == timespan::zero);

    start += milliseconds {150};
    recorder.RecordPass(start, start, start + milliseconds {4}, milliseconds {10}, false);
    recorder.RecordPass(start + milliseconds {325}, start + milliseconds {25}, start + milliseconds {30}, milliseconds {15}, true, milliseconds {7});
    recorder.RecordPass(start + milliseconds {352}, start + milliseconds {52}, start + milliseconds {53}, milliseconds {97}, true, milliseconds {5});
    recorder.RecordPass(start + milliseconds {454}, start + milliseconds {154}, start + milliseconds {155}, milliseconds {149}, false, milliseconds {3});

    const auto& report {recorder.GetPassReport()};
    CHECK(report.Full == 3);
    CHECK(report.Retry == 2);
    CHECK(report.MaxFullLag == milliseconds {4});
    CHECK(report.MaxRetryLag == milliseconds {11});
    CHECK(report.MaxScan == milliseconds {5});

    const auto& cycle {report.Longest};
    CHECK(cycle.Start == start);
    CHECK(cycle.Wall == milliseconds {454});
    CHECK(cycle.Active == milliseconds {154});
    CHECK(cycle.Scan == milliseconds {10});
    CHECK(cycle.Delay == milliseconds {122});
    CHECK(cycle.FullLag == milliseconds {4});
    CHECK(cycle.RetryLag == milliseconds {18});
    CHECK(cycle.Retries == 2);
    CHECK(cycle.Wall - cycle.Active == milliseconds {300});
    CHECK(cycle.FullDispatchLag == milliseconds {3});
    CHECK(cycle.RetryDispatchLag == milliseconds {12});
    CHECK(cycle.FullLag - cycle.FullDispatchLag == milliseconds {1});
    CHECK(cycle.RetryLag - cycle.RetryDispatchLag == milliseconds {6});
    CHECK(cycle.Active == cycle.Scan + cycle.Delay + cycle.FullLag + cycle.RetryLag);

    REQUIRE(report.Stored == 2);
    CHECK(report.Overwritten == 0);
    CHECK(recorder.GetTraceCycle(0).FullDispatchLag == timespan::zero);
    CHECK(recorder.GetTraceCycle(0).RetryDispatchLag == timespan::zero);
    CHECK(recorder.GetTraceCycle(1).FullDispatchLag == cycle.FullDispatchLag);
    CHECK(recorder.GetTraceCycle(1).RetryDispatchLag == cycle.RetryDispatchLag);
}

TEST_CASE("MapScenePassTimingKeepsTheLatestCyclesInOrderAndTheFirstMaximum")
{
    using std::chrono::milliseconds;

    MapSceneOptions options {};
    options.TracePassTimings = true;
    MapSceneRecorder recorder {std::move(options), [](MapSceneFrame&&) { return true; }};
    nanotime start {timespan {milliseconds {500}}};
    nanotime current {start};
    auto full {[&](int32_t advance, int32_t dispatch) {
        current += milliseconds {advance};
        recorder.RecordPass(current, current, current + milliseconds {1}, milliseconds {5}, false, milliseconds {dispatch});
    }};

    full(0, 0);
    full(100, 50);
    full(100, 40);
    nanotime oldest {current};

    for (int32_t i {0}; i < 256; i++) {
        full(10, 2);
    }

    const auto& report {recorder.GetPassReport()};
    CHECK(report.Full == 259);
    REQUIRE(report.Stored == 256);
    CHECK(report.Overwritten == 2);
    CHECK(report.Longest.Start == start);
    CHECK(report.Longest.Wall == milliseconds {100});
    CHECK(report.Longest.FullDispatchLag == milliseconds {50});

    for (size_t i {0}; i < report.Stored; i++) {
        const auto& cycle {recorder.GetTraceCycle(i)};
        CHECK(cycle.Start == oldest + milliseconds {10 * numeric_cast<int32_t>(i)});
        CHECK(cycle.Wall == milliseconds {10});
        CHECK(cycle.FullDispatchLag == milliseconds {2});
    }

    CHECK_THROWS_AS((void)recorder.GetTraceCycle(report.Stored), VerificationException);
}

TEST_CASE("MapSceneSlowCyclesUseStrictWallThresholdAndKeepDispatchWithoutTrace")
{
    using std::chrono::milliseconds;

    MapSceneOptions options {};
    options.SlowCycleThreshold = milliseconds {450};
    MapSceneRecorder recorder {std::move(options), [](MapSceneFrame&&) { return true; }};
    CHECK_FALSE(recorder.TracesPassTimings());
    CHECK(recorder.MeasuresDispatchLag());
    CHECK(recorder.GetSlowCycleThreshold() == milliseconds {450});

    nanotime start {timespan {milliseconds {500}}};
    recorder.RecordPass(start, start, start + milliseconds {1}, milliseconds {10}, false);
    start += milliseconds {450};
    recorder.RecordPass(start, start, start + milliseconds {1}, milliseconds {10}, false, milliseconds {320});
    recorder.RecordPass(start + milliseconds {420}, start + milliseconds {20}, start + milliseconds {23}, milliseconds {5}, true, milliseconds {4});
    CHECK(recorder.GetSlowCycles().empty());

    recorder.RecordPass(start + milliseconds {451}, start + milliseconds {51}, start + milliseconds {52}, milliseconds {10}, false, milliseconds {13});

    const auto& report {recorder.GetPassReport()};
    CHECK(report.SlowCount == 1);
    CHECK(report.Stored == 0);
    CHECK(report.Overwritten == 0);
    CHECK_THROWS_AS((void)recorder.GetTraceCycle(0), VerificationException);

    auto slow {recorder.GetSlowCycles()};
    REQUIRE(slow.size() == 1);
    CHECK(slow[0].Start == start);
    CHECK(slow[0].Wall == milliseconds {451});
    CHECK(slow[0].Active == milliseconds {51});
    CHECK(slow[0].Scan == milliseconds {4});
    CHECK(slow[0].Delay == milliseconds {15});
    CHECK(slow[0].Retries == 1);
    CHECK(slow[0].RetryLag == milliseconds {9});
    CHECK(slow[0].RetryDispatchLag == milliseconds {4});
    CHECK(slow[0].FullLag == milliseconds {23});
    CHECK(slow[0].FullDispatchLag == milliseconds {13});
}

TEST_CASE("MapSceneSlowCyclesPreserveEarlyPeaksAndStableTiesAfterTraceWraps")
{
    using std::chrono::milliseconds;

    MapSceneOptions options {};
    options.TracePassTimings = true;
    options.SlowCycleThreshold = milliseconds {450};
    MapSceneRecorder recorder {std::move(options), [](MapSceneFrame&&) { return true; }};
    nanotime start {timespan {milliseconds {500}}};
    nanotime now {start};
    auto full {[&](int32_t advance) {
        now += milliseconds {advance};
        recorder.RecordPass(now, now, now + milliseconds {1}, milliseconds {5}, false, milliseconds {2});
    }};

    full(0);
    full(900);

    for (int32_t i {0}; i < 65; i++) {
        full(451);
    }

    nanotime peak {now};
    full(901);
    nanotime first_retained {now};

    for (int32_t i {0}; i < 256; i++) {
        full(100);
    }

    const auto& report {recorder.GetPassReport()};
    CHECK(report.SlowCount == 67);
    CHECK(report.Stored == 256);
    CHECK(report.Overwritten == 67);
    CHECK(recorder.GetTraceCycle(0).Start == first_retained);

    auto slow {recorder.GetSlowCycles()};
    REQUIRE(slow.size() == 64);
    CHECK(slow[0].Start == peak);
    CHECK(slow[0].Wall == milliseconds {901});
    CHECK(slow[1].Start == start);
    CHECK(slow[1].Wall == milliseconds {900});

    for (size_t i {2}; i < slow.size(); i++) {
        CHECK(slow[i].Start == start + milliseconds {900 + 451 * numeric_cast<int32_t>(i - 2)});
        CHECK(slow[i].Wall == milliseconds {451});
    }
}

TEST_CASE("MapSceneScheduleChargesPassAndDispatchTimeWithoutCatchUpBursts")
{
    using std::chrono::milliseconds;

    nanotime start {timespan {milliseconds {500}}};
    MapSceneSchedule schedule {milliseconds {350}};

    // A quick retry after copying for 12 ms preserves the regular slots at 50 and 100 ms
    CHECK_FALSE(schedule.BeginPass(start));
    CHECK(schedule.EndPass(start + milliseconds {12}, true) == milliseconds {10});
    CHECK_FALSE(schedule.BeginPass(start + milliseconds {22}));
    CHECK(schedule.EndPass(start + milliseconds {23}, true) == milliseconds {27});
    CHECK_FALSE(schedule.BeginPass(start + milliseconds {59}));
    CHECK(schedule.EndPass(start + milliseconds {68}, true) == milliseconds {32});

    // A worker stall consumed the next three slots. Skip to the first future slot
    CHECK_FALSE(schedule.BeginPass(start + milliseconds {260}));
    CHECK(schedule.EndPass(start + milliseconds {261}, true) == milliseconds {39});
    CHECK_FALSE(schedule.BeginPass(start + milliseconds {300}));
    CHECK(schedule.EndPass(start + milliseconds {301}, true) == milliseconds {10});
    CHECK(schedule.BeginPass(start + milliseconds {342}));
    CHECK(schedule.EndPass(start + milliseconds {360}, false) == milliseconds {10});

    // A fresh pass rebases even after an overrun. Repeated clock readings cannot add a second slot delay
    start += milliseconds {370};
    CHECK_FALSE(schedule.BeginPass(start));
    CHECK(schedule.EndPass(start, true) == milliseconds {10});
    CHECK_FALSE(schedule.BeginPass(start));
    CHECK(schedule.EndPass(start, true) == milliseconds {40});
    CHECK_FALSE(schedule.BeginPass(start));
    CHECK(schedule.EndPass(start, false) == milliseconds {300});

    CHECK_FALSE(schedule.BeginPass(start));
    CHECK(schedule.EndPass(start + milliseconds {26}, false) == milliseconds {324});
    CHECK_FALSE(schedule.BeginPass(start));
    CHECK(schedule.EndPass(start + milliseconds {800}, true) == milliseconds {10});
    CHECK(schedule.BeginPass(start + milliseconds {810}));
    CHECK(schedule.EndPass(start + milliseconds {811}, false) == milliseconds {10});
}

TEST_CASE("MapSceneScheduleChargesLongPassesAndSkipsExpiredRetrySlots")
{
    using std::chrono::milliseconds;

    nanotime start {timespan {milliseconds {500}}};
    MapSceneSchedule schedule {milliseconds {1000}};

    CHECK_FALSE(schedule.BeginPass(start));
    CHECK(schedule.EndPass(start + milliseconds {600}, false) == milliseconds {400});

    // Four regular slots have expired. The fifth falls at 5 * floor(1 s / 7) in nanoseconds
    start += milliseconds {1000};
    CHECK_FALSE(schedule.BeginPass(start));
    CHECK(schedule.EndPass(start + milliseconds {600}, true) == std::chrono::nanoseconds {114285710});
    CHECK(schedule.BeginPass(start + milliseconds {990}));
    CHECK(schedule.EndPass(start + milliseconds {1010}, false) == milliseconds {10});
}

TEST_CASE("MapSceneEarlyRetryUsesOnlyFreeTimeBeforeTheFirstRegularSlot")
{
    using std::chrono::milliseconds;

    nanotime start {timespan {milliseconds {500}}};
    MapSceneSchedule schedule {milliseconds {350}};

    // Exactly enough room for both waits. Success leaves the original cycle deadline intact
    CHECK_FALSE(schedule.BeginPass(start));
    CHECK(schedule.EndPass(start + milliseconds {30}, true) == milliseconds {10});
    CHECK_FALSE(schedule.BeginPass(start + milliseconds {40}));
    CHECK(schedule.EndPass(start + milliseconds {42}, false) == milliseconds {308});

    CHECK_FALSE(schedule.BeginPass(start));
    CHECK(schedule.EndPass(start + milliseconds {31}, true) == milliseconds {19});
    CHECK_FALSE(schedule.BeginPass(start + milliseconds {50}));
    CHECK(schedule.EndPass(start + milliseconds {50}, false) == milliseconds {300});

    // Dispatch stalled across two slots. Do not retry those slots or schedule another early pass
    CHECK_FALSE(schedule.BeginPass(start));
    CHECK(schedule.EndPass(start, true) == milliseconds {10});
    CHECK_FALSE(schedule.BeginPass(start + milliseconds {106}));
    CHECK(schedule.EndPass(start + milliseconds {107}, true) == milliseconds {43});
    CHECK(schedule.BeginPass(start + milliseconds {351}));
    CHECK(schedule.EndPass(start + milliseconds {352}, false) == milliseconds {10});
}

TEST_CASE("MapSceneScheduleBoundsAttemptsAtEveryInterval")
{
    using std::chrono::milliseconds;

    for (int32_t ms {1}; ms <= 1100; ms++) {
        MapSceneSchedule schedule {milliseconds {ms}};
        nanotime now {};
        int32_t attempts {};

        for (;;) {
            bool last {schedule.BeginPass(now)};
            attempts++;
            REQUIRE(attempts <= 12);

            timespan delay {schedule.EndPass(now, !last)};
            CHECK(delay >= milliseconds {std::min(ms, 10)});
            now += delay;

            if (last) {
                break;
            }
        }

        CHECK(now == nanotime {timespan {milliseconds {ms}}});
        int32_t scheduled {ms < 70 ? std::max(1, ms / 10) : std::min(11, 6 + ms / 70)};
        CHECK(attempts == scheduled + (ms >= 140 ? 1 : 0));
    }
}

TEST_CASE("MapSceneSamplesFreeMapsBeforeRetryingBusyInstances")
{
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    hstring location_pid {server->Hashes.to_hashed_string("TestLocation")};
    hstring map_pid {server->Hashes.to_hashed_string("TestMap")};
    auto location {server->MapMngr.CreateLocation(location_pid, vector<hstring> {map_pid})};
    auto other {server->MapMngr.CreateLocation(location_pid, vector<hstring> {map_pid})};
    auto busy {location->GetMaps().front().hold_ref()};
    ptr<Map> available {other->GetMaps().front()};
    ident_t busy_id {busy->GetId()};

    vector<ident_t> received {};
    vector<pair<ident_t, nanotime>> missed {};
    MapSceneOptions options {};
    options.OnMissedSample = [&missed](ident_t map_id, nanotime stamp) { missed.emplace_back(map_id, stamp); };

    MapSceneRecorder observer {std::move(options), [&received](MapSceneFrame&& frame) {
        received.emplace_back(frame.MapId);
        return true;
    }};

    // Creation covers both locations on this thread. Let the owner acquire the first map independently
    auto context {server->RequireCurrentSyncContext()};
    context->Release();

    {
        std::atomic_bool held {};
        std::jthread owner {[&](std::stop_token stop) {
            ScopedSyncContext sync {};
            sync.Sync(busy.as_ptr());
            held.store(true, std::memory_order_release);

            // A regression that parks the sampler should fail the assertion instead of hanging the suite
            nanotime deadline {nanotime::now() + timespan {std::chrono::seconds {10}}};

            while (!stop.stop_requested() && nanotime::now() < deadline) {
                std::this_thread::yield();
            }
        }};

        nanotime ready_by {nanotime::now() + timespan {std::chrono::seconds {5}}};

        while (!held.load(std::memory_order_acquire) && nanotime::now() < ready_by) {
            std::this_thread::yield();
        }

        REQUIRE(held.load(std::memory_order_acquire));
        REQUIRE_FALSE(observer.TrySample(busy.as_ptr(), false));
        CHECK_FALSE(observer.HasDeferredSamples());
        CHECK(observer.GetDeferredSampleCount() == 1);
        CHECK(observer.GetMissedSampleCount() == 0);
        REQUIRE(observer.TrySample(available, false));
        REQUIRE(received.size() == 1);
        CHECK(received.front() == available->GetId());
        CHECK(missed.empty());

        nanotime before {nanotime::now()};
        REQUIRE_FALSE(observer.TrySample(busy.as_ptr(), true));
        nanotime after {nanotime::now()};
        CHECK(observer.GetMissedSampleCount() == 1);
        REQUIRE(missed.size() == 1);
        CHECK(missed.front().first == busy_id);
        CHECK(missed.front().second >= before);
        CHECK(missed.front().second <= after);

        // A failing diagnostic must not escape the worker, retract the count or notify a stopped recorder
        std::atomic<int32_t> reports {};
        auto previous_callback {exceptions::get_callback()};
        exceptions::set_callback([&reports, previous_callback](string_view message, const stack_trace::catched_data& trace, bool fatal) {
            if (!fatal && message.find("Injected missed sample failure") != string_view::npos) {
                reports.fetch_add(1, std::memory_order_relaxed);
                return;
            }

            if (previous_callback) {
                previous_callback(message, trace, fatal);
            }
            else {
                logging::write_base(strex("{}\n", message), &trace);
            }
        });

        auto restore_callback {scope_exit([previous = std::move(previous_callback)]() mutable noexcept { exceptions::set_callback(std::move(previous)); })};

        int32_t calls {};
        int32_t failures {};
        MapSceneOptions failing_options {};
        failing_options.OnFailure = [&failures] { failures++; };
        failing_options.OnMissedSample = [&calls](ident_t, nanotime) {
            calls++;
            throw GenericException("Injected missed sample failure");
        };

        MapSceneRecorder failing {std::move(failing_options), [](MapSceneFrame&&) { return true; }};
        CHECK_FALSE(failing.TrySample(busy.as_ptr(), true));
        CHECK_FALSE(failing.IsActive());
        CHECK(failing.TrySample(busy.as_ptr(), true));
        CHECK(failing.GetMissedSampleCount() == 1);
        CHECK(calls == 1);
        CHECK(failures == 1);
        CHECK(reports.load(std::memory_order_relaxed) == 1);
    }

    REQUIRE(observer.TrySample(busy.as_ptr(), true));
    REQUIRE(received.size() == 2);
    CHECK(received.back() == busy->GetId());

    // The original instance may disappear between the pass and the retry
    context->SyncEntity(location);
    server->MapMngr.DestroyLocation(location);
    context->Release();

    REQUIRE(busy->IsDestroyed());
    CHECK(observer.TrySample(busy.as_ptr(), true));
    CHECK(observer.GetDeferredSampleCount() == 1);
    CHECK(observer.GetMissedSampleCount() == 1);
    CHECK(observer.IsActive());
    CHECK(received.size() == 2);
    REQUIRE(missed.size() == 1);
    CHECK(missed.front().first == busy_id);
}

static auto SampleMapOnWorker(WorkerPool& sampler, ptr<SyncContext> context, ptr<Map> map, MapSceneRecorder& recorder, bool last_attempt) -> bool
{
    optional<bool> result {};
    sampler.Submit(WorkerJobKey {WorkerJobType::MapScene, 0}, [&recorder, &result, map, last_attempt]() -> optional<timespan> {
        result = recorder.TrySample(map, last_attempt);
        return std::nullopt;
    });

    if (!sampler.WaitIdle(std::chrono::seconds {5})) {
        // Unblock a regressed sampler and drain its borrowed state before failing the test
        context->Release();
        sampler.WaitIdle();
        FAIL("Sampling waited for map cover");
    }

    return result.value();
}

TEST_CASE("MapSceneSkipsRegistrationUntilInitialBoundary")
{
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    hstring location_pid {server->Hashes.to_hashed_string("TestLocation")};
    hstring map_pid {server->Hashes.to_hashed_string("TestMap")};
    auto map_proto {server->GetProtoMap(map_pid)};
    REQUIRE(map_proto);
    auto static_map {server->MapMngr.GetStaticMap(map_proto)};
    auto context {server->RequireCurrentSyncContext()};
    std::atomic_bool stopping {};
    WorkerPool sampler {"SceneSampler", 1, &stopping};

    for (bool first_time : {true, false}) {
        CAPTURE(first_time);

        // Stop at the registration point where the sampler can already discover a map being populated
        auto location {server->MapMngr.CreateLocation(location_pid, vector<hstring> {})};
        auto map {safe_alloc::make_refcounted<Map>(server, ident_t {}, map_proto, location, static_map)};
        server->EntityMngr.RegisterMap(map);
        location->AddMap(map);
        ident_t map_id {map->GetId()};
        REQUIRE(server->EntityMngr.GetMap(map_id));
        REQUIRE(context->ValidateAccess(map));

        vector<MapSceneFrame> frames {};
        vector<ident_t> missed {};
        MapSceneOptions options {};
        options.IncludeBoundaries = true;
        options.OnMissedSample = [&missed](ident_t id, nanotime) { missed.emplace_back(id); };
        MapSceneRecorder observer {std::move(options), [&frames](MapSceneFrame&& frame) {
            frames.emplace_back(std::move(frame));
            return true;
        }};

        // Periodic-only observers do not receive the initial boundary and keep sampling from registration
        MapSceneRecorder periodic {MapSceneOptions {}, [](MapSceneFrame&&) { return true; }};
        REQUIRE_FALSE(SampleMapOnWorker(sampler, context, map, periodic, true));
        CHECK(periodic.GetMissedSampleCount() == 1);

        REQUIRE(SampleMapOnWorker(sampler, context, map, observer, false));
        REQUIRE(SampleMapOnWorker(sampler, context, map, observer, true));
        context->Release();
        REQUIRE(SampleMapOnWorker(sampler, context, map, observer, false));
        CHECK_FALSE(observer.HasDeferredSamples());
        CHECK(observer.GetDeferredSampleCount() == 0);
        CHECK(observer.GetMissedSampleCount() == 0);
        CHECK(observer.GetJobSampleCount() == 0);
        CHECK(missed.empty());
        CHECK(frames.empty());

        small_vector<ptr<ServerEntity>, 2> cover {location, map};
        context->SyncEntities(cover);
        server->EntityMngr.CallInit(map, first_time);
        REQUIRE(context->ValidateAccess(map));
        REQUIRE_FALSE(SampleMapOnWorker(sampler, context, map, observer, true));
        CHECK(observer.GetMissedSampleCount() == 1);
        CHECK(missed == vector<ident_t> {map_id});
        CHECK(frames.empty());

        context->Release();
        REQUIRE(SampleMapOnWorker(sampler, context, map, observer, false));
        REQUIRE(frames.size() == 1);
        CHECK(frames.front().MapId == map_id);
        CHECK(frames.front().MapProto == map_pid);
        CHECK(frames.front().Moment == MapSceneMoment::Sample);
        CHECK(observer.GetDeferredSampleCount() == 0);
        CHECK(observer.GetMissedSampleCount() == 1);
    }
}

TEST_CASE("MapSceneSupplementRequiresStaleExclusiveCoverAndNeverAcknowledgesTheSampler")
{
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    hstring location_pid {server->Hashes.to_hashed_string("TestLocation")};
    hstring map_pid {server->Hashes.to_hashed_string("TestMap")};
    hstring critter_pid {server->Hashes.to_hashed_string("TestCritter")};
    auto location {server->MapMngr.CreateLocation(location_pid, vector<hstring> {map_pid})};
    auto other {server->MapMngr.CreateLocation(location_pid, vector<hstring> {map_pid})};
    ptr<Map> map {location->GetMaps().front()};
    ptr<Map> sibling {other->GetMaps().front()};
    auto cr {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, mpos {20, 20}, mdir {60})};
    auto context {server->RequireCurrentSyncContext()};
    small_vector<ptr<ServerEntity>, 2> cover {map, sibling};
    context->SyncEntities(cover);
    REQUIRE(context->ValidateAccess(map));
    REQUIRE(context->ValidateAccess(sibling));

    MapSceneOptions fresh {};
    fresh.IncludeBoundaries = true;
    fresh.SupplementAfter = std::chrono::hours {1};
    MapSceneRecorder recent {std::move(fresh), [](MapSceneFrame&&) { return true; }};
    recent.RecordBoundary(map, MapSceneMoment::Create);
    CHECK_FALSE(recent.TryCopyStaleScene(map));

    vector<MapSceneFrame> arrivals {};
    auto accept {[&arrivals](MapSceneFrame&& frame) {
        arrivals.emplace_back(std::move(frame));
        return true;
    }};

    REQUIRE(recent.TrySubmitPopulationChange(map, accept));
    REQUIRE(arrivals.size() == 1);
    CHECK(arrivals.front().Critters.size() == 1);

    // Native placement reads the location as well as the map. Only retain the maps for the actual observation
    small_vector<ptr<ServerEntity>, 3> placement {location, map, sibling};
    context->SyncEntities(placement);
    REQUIRE(context->ValidateAccess(location));
    auto second_cr {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, mpos {21, 20}, mdir {60})};
    context->SyncEntities(cover);

    REQUIRE(recent.TrySubmitPopulationChange(map, accept));
    REQUIRE(arrivals.size() == 2);
    CHECK(arrivals.back().Critters.size() == 2);
    CHECK(arrivals.front().Critters.size() == 1);
    CHECK_FALSE(recent.TryCopyStaleScene(map));

    context->SyncEntities(placement);
    server->CrMngr.DestroyCritter(second_cr);
    context->SyncEntities(cover);

    MapSceneOptions disabled {};
    disabled.IncludeBoundaries = true;
    MapSceneRecorder no_supplements {std::move(disabled), [](MapSceneFrame&&) { return true; }};
    no_supplements.RecordBoundary(map, MapSceneMoment::Create);
    CHECK_FALSE(no_supplements.TrySubmitPopulationChange(map, accept));

    // Neither an exception nor a busy host queue may make the old scene look fresh
    MapSceneOptions timeout {};
    timeout.IncludeBoundaries = true;
    timeout.SupplementAfter = std::chrono::milliseconds {100};
    MapSceneRecorder stale {std::move(timeout), [](MapSceneFrame&&) { return true; }};
    stale.RecordBoundary(map, MapSceneMoment::Create);
    coarse_sleep(std::chrono::milliseconds {120});
    auto failure {[](MapSceneFrame&&) -> bool { throw GenericException("Delivery failed"); }};
    CHECK_THROWS_AS((void)stale.TrySubmitPopulationChange(map, failure), GenericException);

    bool attempted {};
    CHECK_FALSE(stale.TrySubmitPopulationChange(map, [&attempted](MapSceneFrame&&) {
        attempted = true;
        return false;
    }));
    REQUIRE(attempted);
    REQUIRE(stale.TryCopyStaleScene(map).has_value());
    CHECK(stale.IsActive());
    arrivals.clear();

    ident_t id {map->GetId()};
    std::atomic_bool delivering {};
    std::atomic_bool release {};
    std::atomic_bool exhausted {};
    vector<MapSceneFrame> scheduled {};
    vector<ident_t> missed {};
    MapSceneOptions options {};
    options.IncludeBoundaries = true;
    options.SupplementAfter = std::chrono::nanoseconds {1};
    options.SampleBeforeScriptRelease = true;
    options.AllowViewCritter = [](ptr<const Critter>) { return false; };
    options.AllowViewItem = [](ptr<const Item>) { return true; };
    options.OnMissedSample = [&missed](ident_t map_id, nanotime) { missed.emplace_back(map_id); };
    MapSceneRecorder observer {std::move(options), [&](MapSceneFrame&& frame) {
        if (frame.MapId == id) {
            scheduled.emplace_back(std::move(frame));
        }
        else {
            delivering = true;
            nanotime deadline {nanotime::now() + timespan {std::chrono::seconds {5}}};

            while (!release && nanotime::now() < deadline) {
                std::this_thread::yield();
            }

            exhausted = !release;
        }

        return true;
    }};

    REQUIRE_FALSE(observer.TryCopyStaleScene(map));
    CHECK_FALSE(observer.TrySubmitPopulationChange(map, accept));
    observer.RecordBoundary(map, MapSceneMoment::Create);
    REQUIRE(scheduled.size() == 1);
    context->Release();
    REQUIRE_FALSE(observer.TryCopyStaleScene(map));
    CHECK_FALSE(observer.TrySubmitPopulationChange(map, accept));
    context->SyncEntity(map);

    std::atomic_bool stopping {};
    WorkerPool sampler {"SceneSampler", 1, &stopping};
    REQUIRE_FALSE(SampleMapOnWorker(sampler, context, map, observer, false));

    // Keep the delivery lock busy on a different map. An accidental wait must fail without hanging the suite
    {
        std::jthread owner {[&] { (void)observer.TrySample(sibling, true); }};
        nanotime ready_by {nanotime::now() + timespan {std::chrono::seconds {3}}};

        while (!delivering && nanotime::now() < ready_by) {
            std::this_thread::yield();
        }

        REQUIRE(delivering.load());
        auto extra {observer.TryCopyStaleScene(map)};
        bool accepted {observer.TrySubmitPopulationChange(map, accept)};
        observer.TrySampleBeforeScriptRelease(map);
        release = true;
        owner.join();
        CHECK_FALSE(extra);
        CHECK_FALSE(accepted);
        CHECK_FALSE(exhausted.load());
    }

    REQUIRE(observer.HasDeferredSamples());
    auto while_busy {observer.TryCopyStaleScene(map)};
    REQUIRE(while_busy.has_value());
    REQUIRE(arrivals.empty());
    REQUIRE(observer.TrySubmitPopulationChange(map, accept));
    REQUIRE(arrivals.size() == 1);
    REQUIRE(arrivals.front().HasView);
    REQUIRE(arrivals.front().Critters.size() == 1);
    CHECK(arrivals.front().Critters.front().Blocked);
    CHECK(while_busy->MapId == id);
    CHECK(scheduled.size() == 1);
    CHECK(observer.HasDeferredSamples());
    CHECK(observer.GetJobSampleCount() == 0);
    REQUIRE_FALSE(SampleMapOnWorker(sampler, context, map, observer, true));
    REQUIRE(missed == vector<ident_t> {id});

    cr->SetScaleFactor(1200);
    optional<MapSceneFrame> extra {};
    {
        ScopedSyncContext nested {};
        REQUIRE(nested.GetContext().IsEmpty());
        REQUIRE_NOTHROW(cr->ValidateAccess());
        extra = observer.TryCopyStaleScene(map);
        CHECK(nested.GetContext().IsEmpty());
    }

    CHECK(context->ValidateAccess(map));
    REQUIRE(extra.has_value());
    CHECK(extra->MapId == id);
    CHECK(extra->Time > scheduled.front().Time);
    CHECK(extra->CaptureToHandoff >= timespan::zero);
    CHECK(extra->HasView);
    REQUIRE(extra->Critters.size() == 1);
    CHECK(extra->Critters.front().Blocked);
    cr->SetScaleFactor(1300);
    CHECK(extra->Critters.front().ScaleFactor == 1200);
    CHECK(scheduled.size() == 1);
    CHECK(observer.GetMissedSampleCount() == 1);
    CHECK(observer.GetJobSampleCount() == 0);

    // A real subsequent request must still reach the owner and be acknowledged exactly once
    REQUIRE_FALSE(SampleMapOnWorker(sampler, context, map, observer, false));
    REQUIRE(observer.TryCopyStaleScene(map).has_value());
    REQUIRE(observer.HasDeferredSamples());
    observer.CompleteDeferredSample(map);
    CHECK_FALSE(observer.HasDeferredSamples());
    CHECK_FALSE(observer.TryCopyStaleScene(map));
    CHECK_FALSE(observer.TrySubmitPopulationChange(map, accept));

    // The pending acknowledgement covers the original population only. Refusal and throw leave the arrival eligible
    context->SyncEntities(placement);
    auto newcomer {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, mpos {21, 20}, mdir {60})};
    context->SyncEntities(cover);
    ident_t newcomer_id {newcomer->GetId()};
    CHECK_FALSE(observer.TryCopyStaleScene(map));
    CHECK_THROWS_AS((void)observer.TrySubmitPopulationChange(map, failure), GenericException);
    attempted = false;
    CHECK_FALSE(observer.TrySubmitPopulationChange(map, [&attempted](MapSceneFrame&&) {
        attempted = true;
        return false;
    }));
    REQUIRE(attempted);
    REQUIRE(observer.TrySubmitPopulationChange(map, accept));
    REQUIRE(arrivals.size() == 2);
    REQUIRE(arrivals.back().Critters.size() == 2);
    CHECK(arrivals.back().Critters.back().Id == newcomer_id);
    CHECK(arrivals.back().Critters.back().Blocked);
    CHECK_FALSE(observer.TrySubmitPopulationChange(map, accept));

    // Replace the first actor and return the second. Both the size and the last id match the previous frame
    ident_t original_id {cr->GetId()};
    small_vector<ptr<ServerEntity>, 4> exchange {location, other, map, sibling};
    context->SyncEntities(exchange);
    server->MapMngr.TransferToMap(newcomer, sibling, mpos {21, 20}, mdir {60}, 2);
    context->SyncEntities(exchange);
    server->CrMngr.DestroyCritter(cr);
    auto replacement {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, mpos {20, 20}, mdir {60})};
    context->SyncEntities(exchange);
    server->MapMngr.TransferToMap(newcomer, map, mpos {21, 20}, mdir {60}, 2);
    context->SyncEntities(cover);
    REQUIRE(replacement->GetId() != original_id);
    REQUIRE(observer.TrySubmitPopulationChange(map, accept));
    REQUIRE(arrivals.size() == 3);
    REQUIRE(arrivals.back().Critters.size() == 2);
    CHECK(arrivals.back().Critters.front().Id == replacement->GetId());
    CHECK(arrivals.back().Critters.back().Id == newcomer_id);
    CHECK_FALSE(observer.TrySubmitPopulationChange(map, accept));
    CHECK_FALSE(observer.TryCopyStaleScene(map));
    CHECK_FALSE(observer.HasDeferredSamples());
    REQUIRE(SampleMapOnWorker(sampler, context, map, observer, true));
    CHECK(observer.GetJobSampleCount() == 1);
    CHECK(observer.GetDeferredSampleCount() == 2);
    CHECK(observer.GetMissedSampleCount() == 1);
    REQUIRE(scheduled.size() == 2);
    REQUIRE(scheduled.back().Critters.size() == 1);
    CHECK(scheduled.back().Critters.front().ScaleFactor == 1300);

    // Script release serves the same kind of request. A departure alone advances the population
    REQUIRE_FALSE(SampleMapOnWorker(sampler, context, map, observer, false));
    observer.TrySampleBeforeScriptRelease(map);
    REQUIRE_FALSE(observer.HasDeferredSamples());
    CHECK_FALSE(observer.TrySubmitPopulationChange(map, accept));
    context->SyncEntities(placement);
    server->CrMngr.DestroyCritter(replacement);
    context->SyncEntities(cover);
    REQUIRE(observer.TrySubmitPopulationChange(map, accept));
    REQUIRE(arrivals.size() == 4);
    REQUIRE(arrivals.back().Critters.size() == 1);
    CHECK(arrivals.back().Critters.front().Id == newcomer_id);
    CHECK_FALSE(observer.TrySubmitPopulationChange(map, accept));

    // A boundary keeps the acknowledgement but retires the population receipt, including after another departure
    observer.RecordBoundary(map, MapSceneMoment::Create);
    context->SyncEntities(placement);
    server->CrMngr.DestroyCritter(newcomer);
    context->SyncEntities(cover);
    CHECK_FALSE(observer.TrySubmitPopulationChange(map, accept));
    REQUIRE(SampleMapOnWorker(sampler, context, map, observer, true));
    CHECK(observer.GetJobSampleCount() == 2);
    CHECK(observer.GetDeferredSampleCount() == 3);
    CHECK(observer.GetMissedSampleCount() == 1);
    REQUIRE(missed == vector<ident_t> {id});
    REQUIRE(scheduled.size() == 4);
    CHECK(scheduled[2].Critters.size() == 2);
    CHECK(scheduled.back().Moment == MapSceneMoment::Create);
    CHECK(scheduled.back().Critters.size() == 1);

    observer.RecordBoundary(map, MapSceneMoment::Destroy);
    CHECK_FALSE(observer.TryCopyStaleScene(map));
    CHECK_FALSE(observer.TrySubmitPopulationChange(map, accept));
}

TEST_CASE("MapSceneScriptReleaseServesOnlyAnExistingPeriodicRequest")
{
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    hstring location_pid {server->Hashes.to_hashed_string("TestLocation")};
    hstring map_pid {server->Hashes.to_hashed_string("TestMap")};
    hstring critter_pid {server->Hashes.to_hashed_string("TestCritter")};
    auto location {server->MapMngr.CreateLocation(location_pid, vector<hstring> {map_pid})};
    auto other {server->MapMngr.CreateLocation(location_pid, vector<hstring> {map_pid})};
    ptr<Map> map {location->GetMaps().front()};
    ptr<Map> sibling {other->GetMaps().front()};
    auto cr {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, mpos {20, 20}, mdir {60})};
    auto context {server->RequireCurrentSyncContext()};
    small_vector<ptr<ServerEntity>, 2> cover {map, sibling};
    context->SyncEntities(cover);
    REQUIRE(context->ValidateAccess(map));
    REQUIRE(context->ValidateAccess(sibling));

    // Keep both maps exclusively covered here while one sampler makes every attempt on another thread
    std::atomic_bool stopping {};
    WorkerPool sampler {"SceneSampler", 1, &stopping};
    auto sample {[&sampler, &context, map](MapSceneRecorder& recorder, bool last_attempt) -> bool {
        return SampleMapOnWorker(sampler, context, map, recorder, last_attempt);
    }};

    MapSceneOptions ordinary_options {};
    ordinary_options.IncludeBoundaries = true;
    MapSceneRecorder ordinary {std::move(ordinary_options), [](MapSceneFrame&&) { return true; }};
    REQUIRE_FALSE(sample(ordinary, false));
    REQUIRE_FALSE(SampleMapOnWorker(sampler, context, sibling, ordinary, false));
    auto report_pass {[&ordinary](bool retry) {
        nanotime now {nanotime::now()};
        ordinary.RecordPass(now, now, now, timespan::zero, retry);
    }};

    report_pass(false);
    CHECK(ordinary.GetPassReport().LastActiveMaps == 2);
    CHECK(ordinary.GetPassReport().PeakActiveMaps == 2);
    ordinary.TraceScriptExit(map);
    CHECK(ordinary.GetScriptExitRequestCount() == 0);
    ordinary.TrySampleBeforeScriptRelease(map);
    CHECK(ordinary.HasDeferredSamples());
    CHECK_FALSE(sample(ordinary, true));
    CHECK(ordinary.GetMissedSampleCount() == 1);
    ordinary.CompleteDeferredSample(sibling);
    REQUIRE(SampleMapOnWorker(sampler, context, sibling, ordinary, true));
    report_pass(true);
    CHECK(ordinary.GetPassReport().LastActiveMaps == 2);

    REQUIRE_FALSE(sample(ordinary, true));
    report_pass(false);
    CHECK(ordinary.GetPassReport().LastActiveMaps == 1);
    CHECK(ordinary.GetPassReport().PeakActiveMaps == 2);

    vector<MapSceneFrame> frames {};
    MapSceneOptions options {};
    options.IncludeBoundaries = true;
    options.SampleBeforeScriptRelease = true;
    options.TracePassTimings = true;
    options.AllowViewCritter = [](ptr<const Critter>) { return false; };
    options.AllowViewItem = [](ptr<const Item>) { return true; };
    MapSceneRecorder observer {std::move(options), [&frames](MapSceneFrame&& frame) {
        frames.emplace_back(std::move(frame));
        return true;
    }};

    ident_t id {map->GetId()};
    observer.RecordBoundary(map, MapSceneMoment::Create);
    REQUIRE(frames.size() == 1);
    frames.clear();
    observer.TrySampleBeforeScriptRelease(map);
    CHECK(frames.empty());

    REQUIRE_FALSE(sample(observer, false));
    observer.TrySampleBeforeScriptRelease(sibling);
    observer.TraceScriptExit(sibling);
    CHECK(observer.GetScriptExitRequestCount() == 0);

    observer.TraceScriptExit(map);
    observer.TraceScriptExit(map);
    CHECK(observer.GetScriptExitRequestCount() == 1);
    REQUIRE(observer.HasDeferredSamples());
    CHECK(frames.empty());

    {
        ScopedSyncContext nested {};
        server->ReleaseScriptCover();
        CHECK(nested.GetContext().IsEmpty());
    }

    REQUIRE(context->ValidateAccess(map));
    cr->SetScaleFactor(1200);
    observer.TrySampleBeforeScriptRelease(map);
    CHECK(context->ValidateAccess(map));
    REQUIRE_FALSE(observer.HasDeferredSamples());
    observer.TrySampleBeforeScriptRelease(map);
    observer.CompleteDeferredSample(map);
    server->ReleaseScriptCover();
    CHECK(context->IsEmpty());
    REQUIRE(sample(observer, true));
    REQUIRE(frames.size() == 1);
    CHECK(frames.front().Moment == MapSceneMoment::Sample);
    CHECK(frames.front().MapId == id);
    CHECK(frames.front().HasView);
    REQUIRE(frames.front().Critters.size() == 1);
    CHECK(frames.front().Critters.front().Blocked);
    CHECK(frames.front().Critters.front().ScaleFactor == 1200);
    CHECK(observer.GetJobSampleCount() == 1);
    CHECK(observer.GetMissedSampleCount() == 0);

    // Releasing before the observation loses authority. The ordinary sampler must still finish this cycle
    context->SyncEntity(map);
    REQUIRE_FALSE(sample(observer, false));
    server->ReleaseScriptCover();
    observer.TrySampleBeforeScriptRelease(map);
    REQUIRE(observer.HasDeferredSamples());
    REQUIRE(sample(observer, true));
    CHECK_FALSE(observer.HasDeferredSamples());
    CHECK(frames.size() == 2);
    CHECK(observer.GetJobSampleCount() == 1);
    CHECK(observer.GetDeferredSampleCount() == 2);
    CHECK(observer.GetMissedSampleCount() == 0);
    CHECK(observer.GetScriptExitMissCount() == 0);

    // Multiple exits during the same request are one opportunity. A new cycle needs its own observation
    context->SyncEntity(map);
    REQUIRE_FALSE(sample(observer, false));
    observer.TraceScriptExit(map);
    REQUIRE_FALSE(sample(observer, false));
    observer.TraceScriptExit(map);
    REQUIRE_FALSE(sample(observer, true));
    CHECK(observer.GetScriptExitRequestCount() == 2);
    CHECK(observer.GetScriptExitMissCount() == 1);

    REQUIRE_FALSE(sample(observer, false));
    REQUIRE_FALSE(sample(observer, true));
    CHECK(observer.GetScriptExitMissCount() == 1);
    CHECK(observer.GetScriptExitBusyCount() == 0);
    CHECK(observer.GetMissedSampleCount() == 2);
    CHECK(frames.size() == 2);
    server->ReleaseScriptCover();
}

TEST_CASE("MapSceneCompletesDeferredSamplesOnlyForTheCoveredInstanceAndCurrentCycle")
{
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    hstring location_pid {server->Hashes.to_hashed_string("TestLocation")};
    hstring map_pid {server->Hashes.to_hashed_string("TestMap")};
    hstring critter_pid {server->Hashes.to_hashed_string("TestCritter")};
    auto location {server->MapMngr.CreateLocation(location_pid, vector<hstring> {map_pid})};
    auto other {server->MapMngr.CreateLocation(location_pid, vector<hstring> {map_pid})};
    ptr<Map> map {location->GetMaps().front()};
    ptr<Map> sibling {other->GetMaps().front()};
    auto cr {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, mpos {20, 20}, mdir {60})};
    auto context {server->RequireCurrentSyncContext()};
    small_vector<ptr<ServerEntity>, 2> cover {map, sibling};
    context->SyncEntities(cover);
    REQUIRE(context->ValidateAccess(map));
    REQUIRE(context->ValidateAccess(sibling));

    // Keep both maps exclusively covered here while one sampler makes every attempt on another thread
    std::atomic_bool stopping {};
    WorkerPool sampler {"SceneSampler", 1, &stopping};
    auto sample {[&sampler, &context, map](MapSceneRecorder& recorder, bool last_attempt) -> bool {
        return SampleMapOnWorker(sampler, context, map, recorder, last_attempt);
    }};

    vector<MapSceneFrame> frames {};
    vector<ident_t> missed {};
    MapSceneOptions options {};
    options.IncludeBoundaries = true;
    options.OnMissedSample = [&missed](ident_t id, nanotime) { missed.emplace_back(id); };
    MapSceneRecorder observer {std::move(options), [&frames](MapSceneFrame&& frame) {
        frames.emplace_back(std::move(frame));
        return true;
    }};

    REQUIRE_FALSE(observer.HasDeferredSamples());
    REQUIRE_FALSE(sample(observer, false));
    REQUIRE(observer.HasDeferredSamples());
    observer.CompleteDeferredSample(sibling);
    CHECK(frames.empty());
    REQUIRE(observer.HasDeferredSamples());

    cr->SetScaleFactor(1200);
    observer.CompleteDeferredSample(map);
    CHECK_FALSE(observer.HasDeferredSamples());
    observer.CompleteDeferredSample(map);
    REQUIRE(frames.size() == 1);
    CHECK(frames.front().MapId == map->GetId());
    CHECK(frames.front().Moment == MapSceneMoment::Sample);
    REQUIRE(frames.front().Critters.size() == 1);
    CHECK(frames.front().Critters.front().ScaleFactor == 1200);

    // The retry acknowledges this cycle even though the same owner still excludes the sampler
    CHECK(observer.GetJobSampleCount() == 1);
    REQUIRE(sample(observer, true));
    CHECK_FALSE(observer.HasDeferredSamples());
    CHECK(observer.GetDeferredSampleCount() == 1);
    CHECK(observer.GetMissedSampleCount() == 0);
    CHECK(missed.empty());
    CHECK(frames.size() == 1);

    REQUIRE_FALSE(sample(observer, false));
    REQUIRE(observer.HasDeferredSamples());
    REQUIRE_FALSE(sample(observer, true));
    CHECK_FALSE(observer.HasDeferredSamples());
    observer.CompleteDeferredSample(map);
    CHECK(observer.GetDeferredSampleCount() == 2);
    CHECK(observer.GetMissedSampleCount() == 1);
    CHECK(missed == vector<ident_t> {map->GetId()});
    CHECK(frames.size() == 1);

    for (MapSceneMoment moment : {MapSceneMoment::Create, MapSceneMoment::Destroy, MapSceneMoment::Final}) {
        CAPTURE(moment);
        MapSceneOptions boundary_options {};
        boundary_options.IncludeBoundaries = true;
        vector<MapSceneMoment> received {};
        MapSceneRecorder boundary {std::move(boundary_options), [&received](MapSceneFrame&& frame) {
            received.emplace_back(frame.Moment);
            return true;
        }};

        REQUIRE_FALSE(sample(boundary, false));
        REQUIRE(boundary.HasDeferredSamples());
        boundary.RecordBoundary(map, moment);
        CHECK_FALSE(boundary.HasDeferredSamples());
        boundary.CompleteDeferredSample(map);
        CHECK(sample(boundary, false));
        CHECK(boundary.GetDeferredSampleCount() == 1);
        CHECK(boundary.GetMissedSampleCount() == 0);
        CHECK(received == vector<MapSceneMoment> {moment});
    }

    // A regular retry can also win before a later owner finishes its job
    REQUIRE_FALSE(sample(observer, false));
    REQUIRE(observer.HasDeferredSamples());
    context->Release();
    REQUIRE(sample(observer, true));
    CHECK_FALSE(observer.HasDeferredSamples());
    context->SyncEntity(map);
    observer.CompleteDeferredSample(map);
    CHECK(frames.size() == 2);
    CHECK(observer.GetJobSampleCount() == 1);
    CHECK(observer.GetDeferredSampleCount() == 3);
    CHECK(observer.GetMissedSampleCount() == 1);
    CHECK(missed.size() == 1);
}

TEST_CASE("MapSceneCapturesIndependentInstancesWithoutPlayers")
{
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    hstring location_pid {server->Hashes.to_hashed_string("TestLocation")};
    hstring map_pid {server->Hashes.to_hashed_string("TestMap")};
    hstring static_map_pid {server->Hashes.to_hashed_string("StaticMap")};
    auto location {server->MapMngr.CreateLocation(location_pid, vector<hstring> {map_pid, static_map_pid})};
    auto other {server->MapMngr.CreateLocation(location_pid, vector<hstring> {map_pid})};
    ptr<Map> map {location->GetMaps().front()};
    ptr<Map> destination {other->GetMaps().front()};
    ptr<Map> baked {location->GetMaps().back()};

    hstring critter_pid {server->Hashes.to_hashed_string("TestCritter")};
    hstring item_pid {server->Hashes.to_hashed_string("TestItem")};
    auto cr {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, mpos {20, 20}, mdir {60})};
    auto item {server->ItemMngr.CreateItemOnHex(map, mpos {24, 21}, mdir {120}, item_pid, nullptr)};
    cr->SetElevation(7);
    cr->SetScaleFactor(1080);
    item->SetHidden(true);
    item->SetOffset(ipos16 {3, -5});

    hstring model {server->Hashes.to_hashed_string("Models/Scene.fo3d")};
    hstring picture {server->Hashes.to_hashed_string("Art/Scene.fofrm")};
    cr->SetModelName(model);
    item->SetPicMap(picture);

    MapSceneFrame initial {CaptureMapScene(map)};
    MapSceneFrame empty {CaptureMapScene(destination)};
    cr->SetModelName({});
    item->SetPicMap({});
    CHECK(initial.MapProto == map_pid);
    CHECK(initial.MapId == map->GetId());
    CHECK(initial.LocationId == location->GetId());
    CHECK(empty.MapProto == initial.MapProto);
    CHECK(empty.MapId != initial.MapId);
    CHECK(empty.LocationId == other->GetId());
    CHECK(empty.Critters.empty());
    CHECK(empty.Items.empty());
    REQUIRE(initial.Critters.size() == 1);
    CHECK(initial.Critters.front().Id == cr->GetId());
    CHECK(initial.Critters.front().Proto == critter_pid);
    CHECK(initial.Critters.front().Dir == cr->GetDir());
    CHECK(initial.Critters.front().HexOffset == cr->GetHexOffset());
    CHECK(initial.Critters.front().ModelNameHash == model.as_hash());
    CHECK(server->Hashes.resolve_hash(initial.Critters.front().ModelNameHash) == model);
    CHECK(initial.Critters.front().Elevation == cr->GetElevation());
    CHECK(initial.Critters.front().ScaleFactor == cr->GetScaleFactor());
    CHECK(initial.Critters.front().MovingSpeed == cr->GetMovingSpeed());
    CHECK_FALSE(initial.Critters.front().ControlledByPlayer);
    REQUIRE(initial.Items.size() == 1);
    CHECK(initial.Items.front().Id == item->GetId());
    CHECK(initial.Items.front().Proto == item_pid);
    CHECK(initial.Items.front().Dir == item->GetDir());
    CHECK(initial.Items.front().PicMapHash == picture.as_hash());
    CHECK(server->Hashes.resolve_hash(initial.Items.front().PicMapHash) == picture);
    CHECK(initial.Items.front().AlwaysHideSprite == item->GetAlwaysHideSprite());
    CHECK(initial.Items.front().Hidden);
    CHECK_FALSE(initial.Items.front().RuntimeStatic);
    CHECK(initial.Items.front().Pose == MapSceneItemPose::Default);

    CHECK_FALSE(initial.HasView);
    MapSceneOptions options {};
    options.AllowViewCritter = [](ptr<const Critter>) { return true; };
    options.AllowViewItem = [](ptr<const Item>) { return true; };
    options.SelectItemPose = [](ptr<const Item> subject) { return subject->GetHidden() ? MapSceneItemPose::FirstFrame : MapSceneItemPose::LastFrame; };
    cr->SetHideSprite(true);
    MapSceneFrame hidden {CaptureMapScene(map, options)};
    REQUIRE(hidden.HasView);
    CHECK(hidden.Eyes.empty());
    REQUIRE(hidden.Critters.size() == 1);
    REQUIRE(hidden.Items.size() == 1);
    CHECK(hidden.Critters.front().ModelNameHash == 0);
    CHECK(hidden.Items.front().PicMapHash == 0);
    CHECK(hidden.Critters.front().Blocked);
    CHECK(hidden.Items.front().Blocked);

    cr->SetHideSprite(false);
    item->SetHidden(false);
    item->SetHideSprite(true);
    MapSceneFrame suppressed {CaptureMapScene(map, options)};
    REQUIRE(suppressed.Items.size() == 1);
    CHECK_FALSE(suppressed.Items.front().Hidden);
    CHECK(suppressed.Items.front().HideSprite);
    CHECK(suppressed.Items.front().Blocked);
    CHECK(suppressed.Items.front().Pose == MapSceneItemPose::LastFrame);

    item->SetHideSprite(false);
    MapSceneFrame visible {CaptureMapScene(map, options)};
    REQUIRE(visible.Items.size() == 1);
    CHECK_FALSE(visible.Items.front().HideSprite);
    CHECK_FALSE(visible.Items.front().Blocked);

    options.AllowViewItem = [](ptr<const Item>) { return false; };
    MapSceneFrame private_item {CaptureMapScene(map, options)};
    REQUIRE(private_item.Critters.size() == 1);
    REQUIRE(private_item.Items.size() == 1);
    CHECK_FALSE(private_item.Critters.front().Blocked);
    CHECK(private_item.Items.front().Blocked);
    CHECK(private_item.Items.front().Pose == MapSceneItemPose::LastFrame);
    CHECK(hidden.Items.front().Pose == MapSceneItemPose::FirstFrame);

    server->MapMngr.TransferToMap(cr, destination, mpos {50, 50}, cr->GetDir(), 2);
    server->ItemMngr.DestroyItem(item);

    MapSceneFrame departed {CaptureMapScene(map)};
    MapSceneFrame arrived {CaptureMapScene(destination)};
    CHECK(departed.Time >= initial.Time);
    CHECK(departed.Critters.empty());
    CHECK(departed.Items.empty());
    REQUIRE(arrived.Critters.size() == 1);
    CHECK(arrived.Critters.front().Id == initial.Critters.front().Id);
    CHECK(arrived.Critters.front().Hex == mpos {50, 50});
    CHECK(initial.Critters.front().Hex == mpos {20, 20});
    CHECK(initial.Items.front().Hex == mpos {24, 21});
    CHECK(initial.Items.front().Offset == ipos16 {3, -5});

    // A private object in the client base layer must stay blocked even on a map without players
    REQUIRE(baked->GetStaticItems().size() == 2);
    int32_t checks {};
    options.IncludeBoundaries = true;
    options.AllowViewItem = [&checks](ptr<const Item> subject) {
        if (subject->GetId() == ident_t {21}) {
            checks++;
            return false;
        }

        return true;
    };

    MapSceneFrame projection {CaptureMapScene(baked, options)};
    CHECK(projection.BlockedStaticItems == vector<ident_t> {ident_t {21}});
    CHECK(checks == 1);

    vector<MapSceneFrame> snapshots {};
    MapSceneRecorder observer {std::move(options), [&snapshots](MapSceneFrame&& frame) {
        snapshots.emplace_back(std::move(frame));
        return true;
    }};

    observer.RecordBoundary(baked, MapSceneMoment::Create);
    REQUIRE(snapshots.size() == 1);
    CHECK(snapshots.front().BlockedStaticItems == projection.BlockedStaticItems);
    CHECK(snapshots.front().RemovedStaticItems.empty());

    // A runtime placement and a baked removal can cancel out in the total static item count
    auto content {server->GetProtoMap(server->Hashes.to_hashed_string("ContentMap"))};
    REQUIRE(content);
    vector<ident_t> runtime_ids {server->MapMngr.LoadRuntimeStaticItems(baked, content, mpos {30, 30}, mpos {2, 3}, msize {1, 1}, int64_t {1} << 50)};
    REQUIRE(runtime_ids.size() == 1);
    REQUIRE(baked->RemoveStaticItem(ident_t {21}));
    REQUIRE(baked->GetStaticItems().size() == 2);

    observer.RecordBoundary(baked, MapSceneMoment::Final);
    REQUIRE(snapshots.size() == 2);
    CHECK(checks == 2);
    CHECK(snapshots.back().BlockedStaticItems == snapshots.front().BlockedStaticItems);
    CHECK(snapshots.back().RemovedStaticItems == vector<ident_t> {ident_t {21}});
    REQUIRE_FALSE(snapshots.back().Items.empty());
    CHECK(snapshots.back().Items.back().RuntimeStatic);
    CHECK(snapshots.back().Items.back().Pose == MapSceneItemPose::Default);

    MapSceneFrame overlay {CaptureMapScene(baked)};
    CHECK(overlay.BlockedStaticItems.empty());
    REQUIRE(overlay.RemovedStaticItems.size() == 1);
    CHECK(overlay.RemovedStaticItems.front() == ident_t {21});
    REQUIRE(overlay.Items.size() == baked->GetItems().size() + 1);
    CHECK(overlay.Items.back().RuntimeStatic);
    CHECK(overlay.Items.back().Id == runtime_ids.front());
    CHECK(overlay.Items.back().Hex == mpos {30, 30});

    server->MapMngr.UnloadRuntimeStaticItems(baked, runtime_ids);

    MapSceneFrame unloaded {CaptureMapScene(baked)};
    CHECK(unloaded.Items.size() == baked->GetItems().size());
    CHECK(unloaded.RemovedStaticItems == overlay.RemovedStaticItems);
}

TEST_CASE("MapSceneCapturesOnlyAppliedPlayerMovementDirection", "[map-movement]")
{
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    const hstring map_pids[] {server->Hashes.to_hashed_string("TestMap")};
    auto loc {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("TestLocation"), map_pids)};
    ptr<Map> map {loc->GetMaps().front()};
    auto actor {server->CrMngr.CreateCritterOnMap(server->Hashes.to_hashed_string("TestCritter"), nullptr, map, mpos {20, 20}, mdir {0})};

    // The stored step goes east while the actor looks north. A projection to wall time would see the later turn
    actor->MarkIsForPlayer();
    actor->SetMoving(safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {100}, vector<mdir> {hdir::East, hdir::SouthEast}, vector<uint16_t> {1, 2}, nanotime {}, timespan::zero, actor->GetHex(), ipos16 {}, ipos16 {}));
    auto moving {actor->GetMoving()};
    REQUIRE(moving);
    MapSceneFrame initial {CaptureMapScene(map)};
    REQUIRE(initial.Critters.size() == 1);
    CHECK_FALSE(initial.Critters.front().MoveDir.has_value());

    timespan elapsed {std::chrono::milliseconds {50}};
    moving->UpdateCurrentTime(nanotime {elapsed});
    MovingProgress progress {moving->EvaluateProgress()};
    REQUIRE(progress.Hex == actor->GetHex());
    REQUIRE(progress.HexOffset != actor->GetHexOffset());
    CHECK_FALSE(CaptureMapScene(map).Critters.front().MoveDir.has_value());

    actor->SetHexOffset(progress.HexOffset);
    MapSceneFrame applied {CaptureMapScene(map)};
    REQUIRE(applied.Critters.size() == 1);
    CHECK(applied.Critters.front().Dir == mdir {0});
    REQUIRE(applied.Critters.front().MoveDir.has_value());
    CHECK(applied.Critters.front().MoveDir.value() == mdir {90});
    CHECK(moving->GetElapsedTime() == elapsed);

    actor->UnmarkIsForPlayer();
    CHECK_FALSE(CaptureMapScene(map).Critters.front().MoveDir.has_value());
    actor->MarkIsForPlayer();
    moving->SetLeaseTime(elapsed, nanotime {elapsed});
    REQUIRE(moving->IsHeldByLease());
    CHECK_FALSE(CaptureMapScene(map).Critters.front().MoveDir.has_value());

    actor->StopMoving(MovingState::Stopped);
    CHECK_FALSE(CaptureMapScene(map).Critters.front().MoveDir.has_value());
    CHECK(applied.Critters.front().MoveDir.value() == mdir {90});
}

// Static triggers are entered once any hex of a critter's footprint lands on them and left once none remains; identical
// neighbouring triggers (or one trigger spanning several hexes) count once, while differing neighbours stay separate
TEST_CASE("StaticTriggersFollowCritterFootprintAndMergeIdenticalNeighbors")
{
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};
    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    string critter_name {GENERATE(as<string> {}, "TestCritter", "TestMultihexCritter")};
    CAPTURE(critter_name);

    vector<hstring> map_pids {server->Hashes.to_hashed_string("TriggerMap")};
    auto location {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("TestLocation"), map_pids)};
    ptr<Map> map {location->GetMaps().front()};
    auto cr {server->CrMngr.CreateCritterOnMap(server->Hashes.to_hashed_string(critter_name), nullptr, map, mpos {60, 60}, mdir {0})};

    struct Counts
    {
        std::atomic_uint32_t Entered {};
        std::atomic_uint32_t Exited {};
    };
    auto row_a {safe_alloc::make_shared<Counts>()};
    auto row_b {safe_alloc::make_shared<Counts>()};
    auto row_c {safe_alloc::make_shared<Counts>()};
    uintptr_t subscription_id {reinterpret_cast<uintptr_t>(&row_a)};

    Entity::EventCallbackData walk {};
    walk.SubscriptionPtr = subscription_id;
    walk.Callback = [row_a, row_b, row_c](FuncCallData& call) mutable {
        ptr<void> item_data {call.ArgsData[0]};
        auto item {make_nptr(*cast_from_void<Entity**>(item_data.get())).dyn_cast<Item>()};
        ptr<void> entered_data {call.ArgsData[2]};
        bool entered {*cast_from_void<bool*>(entered_data.get())};
        FO_VERIFY_AND_THROW(item, "Static trigger event carries no item");
        int64_t id {item->GetId().underlying_value()};
        auto& counts {id >= 301 ? *row_c : (id >= 201 ? *row_b : *row_a)};

        if (entered) {
            counts.Entered.fetch_add(1);
        }
        else {
            counts.Exited.fetch_add(1);
        }

        return Entity::EventResult::ContinueChain;
    };
    server->OnStaticItemWalk.Subscribe(std::move(walk));

    small_vector<ptr<ServerEntity>, 3> cover {location, map, cr};
    server->RequireCurrentSyncContext()->SyncEntities(cover);

    // The critter walks each row from eight hexes before it to eight hexes past it
    auto walk_row {[&](mpos row_start, int32_t row_length) {
        mpos hex {ServerMapOperationsTests::StepTriggerRow(row_start, 8, hdir::West)};

        for (int32_t i {0}; i < row_length + 16; i++) {
            mpos next {ServerMapOperationsTests::StepTriggerRow(hex, 1, hdir::East)};
            map->VerifyTrigger(cr, hex, next, mdir {hdir::East});
            hex = next;
        }
    }};

    walk_row(mpos {20, 10}, ServerMapOperationsTests::TriggerRowLength);
    walk_row(mpos {20, 40}, ServerMapOperationsTests::TriggerRowDistinctLength);
    walk_row(mpos {20, 70}, ServerMapOperationsTests::TriggerRowMeshLength);

    // Twelve identical neighbours are one trigger, six that differ are six, and one item over a mesh is one
    CHECK(row_a->Entered.load() == 1);
    CHECK(row_a->Exited.load() == 1);
    CHECK(row_b->Entered.load() == ServerMapOperationsTests::TriggerRowDistinctLength);
    CHECK(row_b->Exited.load() == ServerMapOperationsTests::TriggerRowDistinctLength);
    CHECK(row_c->Entered.load() == 1);
    CHECK(row_c->Exited.load() == 1);

    server->OnStaticItemWalk.Unsubscribe(subscription_id);
    server->CrMngr.DestroyCritter(cr);
    server->MapMngr.DestroyLocation(location);
}

TEST_CASE("StaticTriggersRecheckMembershipWithinEachWalkPhase", "[server][map][triggers]")
{
    bool entering {GENERATE(false, true)};
    string action {GENERATE(as<string> {}, "keep", "remove", "replace", "remove by own script")};
    CAPTURE(entering, action);

    array<ScriptFuncDesc, 2> scripts {};
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};
    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    // One edge of the footprint crosses the two distinct triggers at the start of the second row. Only runtime statics
    // can be loaded again under the same ids, so the replacement runs on a map without baked ones
    hstring trigger_map_pid {server->Hashes.to_hashed_string("TriggerMap")};
    auto location {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("TestLocation"), vector<hstring> {action == "replace" ? server->Hashes.to_hashed_string("TestMap") : trigger_map_pid})};
    ptr<Map> map {location->GetMaps().front()};
    auto load_triggers {[&] {
        auto trigger_map_proto {server->GetProtoMap(trigger_map_pid)};
        FO_VERIFY_AND_THROW(trigger_map_proto, "Trigger map prototype is missing");
        return server->MapMngr.LoadRuntimeStaticItems(map, trigger_map_proto, mpos {0, 0}, 0);
    }};
    vector<ident_t> runtime_ids {};

    if (action == "replace") {
        runtime_ids = load_triggers();
    }

    mpos from {GameSettings::HEXAGONAL_GEOMETRY ? mpos {19, 38} : mpos {17, 38}};
    mpos to {GameSettings::HEXAGONAL_GEOMETRY ? mpos {19, 39} : mpos {18, 39}};

    if (!entering) {
        std::swap(from, to);
    }

    auto cr {server->CrMngr.CreateCritterOnMap(server->Hashes.to_hashed_string("TestMultihexCritter"), nullptr, map, from, mdir {0})};
    small_vector<ptr<ServerEntity>, 3> cover {location, map, cr};
    server->RequireCurrentSyncContext()->SyncEntities(cover);
    REQUIRE(cr->GetMultihex() == 2);
    REQUIRE(cr->GetHex() == from);

    // Whichever trigger is called first acts on the other one, which only the running step may still hold
    array<ident_t, 2> triggers {ident_t {201}, ident_t {202}};
    array<int32_t, 2> outside_refs {};
    vector<ident_t> invoked {};
    vector<ident_t> scripted {};
    bool other_held {};
    uintptr_t subscription_id {reinterpret_cast<uintptr_t>(&invoked)};
    Entity::EventCallbackData walk {};
    walk.SubscriptionPtr = subscription_id;
    walk.Callback = [&](FuncCallData& call) {
        ptr<void> data {call.ArgsData[0]};
        auto item {make_nptr(*cast_from_void<Entity**>(data.get())).dyn_cast<Item>()};
        FO_VERIFY_AND_THROW(item, "Static trigger event carries no item");
        ident_t id {item->GetId()};
        invoked.emplace_back(id);

        if (invoked.size() == 1) {
            size_t other_index {id == triggers[0] ? size_t {1} : size_t {0}};
            auto other {map->GetStaticItem(triggers[other_index])};
            FO_VERIFY_AND_THROW(other, "The other trigger is not on the map");
            other_held = other->GetRefCount() > outside_refs[other_index];

            if (action == "remove") {
                map->RemoveStaticItem(triggers[other_index]);
            }
            else if (action == "replace") {
                server->MapMngr.UnloadRuntimeStaticItems(map, runtime_ids);
                runtime_ids = load_triggers();
            }
        }

        return Entity::EventResult::ContinueChain;
    };
    server->OnStaticItemWalk.Subscribe(std::move(walk));
    auto unsubscribe {scope_exit([&]() noexcept { safe_call([&] { server->OnStaticItemWalk.Unsubscribe(subscription_id); }); })};

    for (size_t i {0}; i < triggers.size(); i++) {
        auto static_item {map->GetStaticItem(triggers[i])};
        REQUIRE(static_item);

        if (action == "remove by own script") {
            scripts[i].Name = server->Hashes.to_hashed_string("ServerMapOperationsTest::TriggerScript");
            scripts[i].Call = [&, id = triggers[i]](FuncCallData&) {
                scripted.emplace_back(id);

                if (scripted.size() == 1) {
                    map->RemoveStaticItem(id);
                }
            };
            static_item->TriggerScriptFunc = ScriptFunc<void, ptr<Critter>, ptr<StaticItem>, bool, mdir> {&scripts[i]};
        }

        outside_refs[i] = static_item->GetRefCount();
    }

    map->VerifyTrigger(cr, from, to, mdir {GeometryHelper::GetHexDir(from, to)});
    CHECK(invoked.size() == (action == "keep" ? 2 : 1));
    CHECK(scripted.size() == (action == "remove by own script" ? 2 : 0));

    // The own script removes the first trigger before any event, so the only event has no other trigger ahead
    if (action != "remove by own script") {
        CHECK(other_held);
    }

    for (ident_t id : invoked) {
        CHECK(map->GetStaticItem(id));
    }
}

TEST_CASE("ItemTriggersRecheckMembershipWithinEachWalkPhase", "[server][map][triggers]")
{
    bool entering {GENERATE(false, true)};
    string action {GENERATE(as<string> {}, "keep", "destroy", "pick up", "move away", "turn off")};
    CAPTURE(entering, action);

    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};
    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto location {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("TestLocation"), vector<hstring> {server->Hashes.to_hashed_string("TestMap")})};
    ptr<Map> map {location->GetMaps().front()};
    mpos outside {20, 20};
    mpos trigger_hex {outside};
    REQUIRE(GeometryHelper::MoveHexByDir(trigger_hex, hdir::East, map->GetSize()));

    auto cr {server->CrMngr.CreateCritterOnMap(server->Hashes.to_hashed_string("TestCritter"), nullptr, map, entering ? trigger_hex : outside, mdir {0})};
    small_vector<ptr<ServerEntity>, 3> cover {location, map, cr};
    server->RequireCurrentSyncContext()->SyncEntities(cover);

    // Whichever trigger is called first acts on the other one, which only the running step may still hold
    vector<ident_t> triggers {};
    vector<int32_t> outside_refs {};
    vector<ident_t> invoked {};
    bool other_held {};
    uintptr_t subscription_id {reinterpret_cast<uintptr_t>(&invoked)};

    for (string_view pid : {"TestItem", "TestItem2"}) {
        auto item {server->ItemMngr.CreateItemOnHex(map, trigger_hex, mdir {0}, server->Hashes.to_hashed_string(pid), nullptr)};
        item->SetIsTrigger(true);

        Entity::EventCallbackData walk {};
        walk.SubscriptionPtr = subscription_id;
        walk.Callback = [&, index = triggers.size(), id = item->GetId()](FuncCallData&) {
            invoked.emplace_back(id);

            if (invoked.size() == 1) {
                auto other {map->GetItem(triggers[1 - index])};
                FO_VERIFY_AND_THROW(other, "The other trigger is not on the map");
                other_held = other->GetRefCount() > outside_refs[1 - index];

                if (action == "destroy") {
                    server->ItemMngr.DestroyItem(other);
                }
                else if (action == "pick up") {
                    server->ItemMngr.MoveItem(other, cr);
                }
                else if (action == "move away") {
                    server->ItemMngr.MoveItem(other, map, mpos {40, 40}, mdir {0});
                }
                else if (action == "turn off") {
                    other->SetIsTrigger(false);
                }
            }

            return Entity::EventResult::ContinueChain;
        };
        item->OnCritterWalk.Subscribe(std::move(walk));
        triggers.emplace_back(item->GetId());
    }

    REQUIRE(map->GetTriggerItemsOnHex(trigger_hex).size() == 2);

    for (ident_t id : triggers) {
        auto item {map->GetItem(id)};
        REQUIRE(item);
        outside_refs.emplace_back(item->GetRefCount());
    }

    if (entering) {
        map->VerifyTrigger(cr, outside, trigger_hex, mdir {hdir::East});
    }
    else {
        map->VerifyTrigger(cr, trigger_hex, outside, mdir {hdir::West});
    }

    // The critter has left a trigger wherever that one is now, but enters only what still lies under it
    bool other_called {action == "keep" || (!entering && (action == "move away" || action == "turn off"))};
    CHECK(invoked.size() == (other_called ? 2 : 1));
    CHECK(other_held);

    for (ident_t id : invoked) {
        CHECK(map->GetItem(id));
    }
    for (ident_t id : triggers) {
        if (auto item {server->EntityMngr.GetItem(id)}) {
            item->OnCritterWalk.Unsubscribe(subscription_id);
        }
    }
}

// Cost of a walk step through static triggers: open ground, bands, chains of touching items and a row of blocks,
// walked with a footprint of 0 and of 2. The numbers are not asserted: select it explicitly and read TRIGGER_STEP_COST
TEST_CASE("StaticTriggerWalkStepCost", "[.][server][map][triggers][benchmark]")
{
    constexpr int32_t samples {7};
    constexpr int32_t steps_per_sample {30000};
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources(msize {200, 200}, true))};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};
    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    vector<hstring> map_pids {server->Hashes.to_hashed_string("TriggerBench")};
    auto location {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("TestLocation"), map_pids)};
    ptr<Map> map {location->GetMaps().front()};

    for (string critter_name : {"TestCritter", "TestMultihexCritter"}) {
        auto cr {server->CrMngr.CreateCritterOnMap(server->Hashes.to_hashed_string(critter_name), nullptr, map, mpos {250, 250}, mdir {0})};
        small_vector<ptr<ServerEntity>, 3> cover {location, map, cr};
        server->RequireCurrentSyncContext()->SyncEntities(cover);
        int32_t multihex {cr->GetMultihex()};

        for (const auto& bench_case : ServerMapOperationsTests::GetTriggerBenchCases()) {
            // Eight hexes before the structure to eight hexes past it
            vector<mpos> path {ServerMapOperationsTests::StepBenchRow(bench_case.Origin, 8, hdir::West)};
            int32_t walk_steps {bench_case.Length + 16};

            for (int32_t i {0}; i < walk_steps; i++) {
                path.emplace_back(ServerMapOperationsTests::StepBenchRow(path.back(), 1, hdir::East));
            }

            auto walk_once {[&] {
                for (size_t i {0}; i + 1 < path.size(); i++) {
                    map->VerifyTrigger(cr, path[i], path[i + 1], mdir {hdir::East});
                }
            }};

            // Event counts of one walk, so a reader can tell what the walk crossed
            std::atomic_uint32_t entered {};
            std::atomic_uint32_t exited {};
            uintptr_t subscription_id {reinterpret_cast<uintptr_t>(&entered)};
            Entity::EventCallbackData count_events {};
            count_events.SubscriptionPtr = subscription_id;
            count_events.Callback = [&entered, &exited](FuncCallData& call) mutable {
                ptr<void> entered_data {call.ArgsData[2]};

                if (*cast_from_void<bool*>(entered_data.get())) {
                    entered.fetch_add(1);
                }
                else {
                    exited.fetch_add(1);
                }

                return Entity::EventResult::ContinueChain;
            };
            server->OnStaticItemWalk.Subscribe(std::move(count_events));
            walk_once();
            server->OnStaticItemWalk.Unsubscribe(subscription_id);

            int32_t repeats {std::max(1, steps_per_sample / walk_steps)};
            walk_once();
            vector<double> ns_per_step {};

            for (int32_t sample {0}; sample < samples; sample++) {
                auto started {std::chrono::steady_clock::now()};

                for (int32_t repeat {0}; repeat < repeats; repeat++) {
                    walk_once();
                }

                double elapsed_ns {std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - started).count()};
                ns_per_step.emplace_back(elapsed_ns / (double(repeats) * double(walk_steps)));
            }

            std::ranges::sort(ns_per_step);
            WARN(strex("TRIGGER_STEP_COST,{},{},{},{},{},{:.0f},{:.0f},{:.0f}", bench_case.Name, multihex, walk_steps, entered.load(), exited.load(), ns_per_step.front(), ns_per_step[ns_per_step.size() / 2], ns_per_step.back()).str());
        }

        server->CrMngr.DestroyCritter(cr);
    }

    server->MapMngr.DestroyLocation(location);
}

TEST_CASE("MapLoadsAndUnloadsContentOfOtherMaps")
{
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};
    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    hstring content_pid {server->Hashes.to_hashed_string("ContentMap")};
    hstring static_map_pid {server->Hashes.to_hashed_string("StaticMap")};
    auto content_proto {server->GetProtoMap(content_pid)};
    REQUIRE(content_proto);

    // Baked content is read on first use, never at startup
    CHECK_FALSE(server->MapMngr.IsStaticMapLoaded(content_proto));

    // Id offsets derive from the placement, as a project would make them
    auto id_offset {[](mpos dest_hex) -> int64_t { return (int64_t {1} << 50) + int64_t {dest_hex.x} * 1000000 + int64_t {dest_hex.y} * 1000; }};

    vector<hstring> map_pids {server->Hashes.to_hashed_string("TestMap"), static_map_pid};
    auto location {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("TestLocation"), map_pids)};
    REQUIRE(location->GetMaps().size() == 2);
    ptr<Map> map {location->GetMaps().front()};
    ptr<Map> baked_map {location->GetMaps().back()};
    REQUIRE(map->GetStaticItems().empty());

    vector<ident_t> first_ids {server->MapMngr.LoadRuntimeStaticItems(map, content_proto, mpos {100, 120}, id_offset(mpos {100, 120}))};
    vector<ident_t> second_ids {server->MapMngr.LoadRuntimeStaticItems(map, content_proto, mpos {20, 20}, id_offset(mpos {20, 20}))};
    CHECK(server->MapMngr.IsStaticMapLoaded(content_proto));
    REQUIRE(first_ids.size() == 2);
    REQUIRE(second_ids.size() == 2);

    ident_t first_blocker_id {ident_t {(int64_t {1} << 50) + 100120031}};
    ident_t second_blocker_id {ident_t {(int64_t {1} << 50) + 20020031}};
    CHECK(std::ranges::find(first_ids, first_blocker_id) != first_ids.end());
    REQUIRE(map->GetStaticItem(first_blocker_id));
    REQUIRE(map->GetStaticItem(second_blocker_id));
    CHECK(map->GetStaticItem(first_blocker_id)->GetHex() == mpos {102, 123});
    CHECK(map->GetStaticItem(second_blocker_id)->GetHex() == mpos {22, 23});
    CHECK(map->IsRuntimeStaticItem(first_blocker_id));
    CHECK(map->GetStaticItems().size() == 4);
    CHECK(map->GetStaticItemsOnHex(mpos {102, 123}).size() == 1);
    CHECK_FALSE(map->IsHexMovable(mpos {102, 123}));
    CHECK_FALSE(map->IsHexMovable(mpos {22, 23}));
    CHECK(map->IsHexMovable(mpos {101, 123}));
    CHECK(map->IsHexMovable(mpos {2, 3}));

    // Runtime items leave through UnloadRuntimeStaticItems, not the persisted removal list
    CHECK_THROWS(map->RemoveStaticItem(first_blocker_id));
    server->MapMngr.UnloadRuntimeStaticItems(map, first_ids);
    CHECK_FALSE(map->GetStaticItem(first_blocker_id));
    CHECK_FALSE(map->HasStaticItem(first_blocker_id));
    CHECK(map->IsHexMovable(mpos {102, 123}));
    CHECK(map->GetStaticItems().size() == 2);
    CHECK_THROWS(server->MapMngr.UnloadRuntimeStaticItems(map, first_ids));

    // A failed load leaves the map as it was: ids in use, a zero or overflowing id, content outside the map
    CHECK_THROWS(server->MapMngr.LoadRuntimeStaticItems(map, content_proto, mpos {20, 20}, id_offset(mpos {20, 20})));
    CHECK_THROWS(server->MapMngr.LoadRuntimeStaticItems(map, content_proto, mpos {40, 40}, id_offset(mpos {20, 20})));
    CHECK_THROWS(server->MapMngr.LoadRuntimeStaticItems(map, content_proto, mpos {40, 40}, -31));
    CHECK_THROWS(server->MapMngr.LoadRuntimeStaticItems(map, content_proto, mpos {40, 40}, std::numeric_limits<int64_t>::max()));
    CHECK_THROWS(server->MapMngr.LoadRuntimeStaticItems(map, content_proto, mpos {190, 190}, id_offset(mpos {190, 190})));
    CHECK(map->GetStaticItems().size() == 2);

    // An area of the source map lands with its first hex at offset and must lie inside the source map
    vector<ident_t> area_ids {server->MapMngr.LoadRuntimeStaticItems(map, content_proto, mpos {40, 40}, mpos {2, 3}, msize {1, 1}, id_offset(mpos {40, 40}))};
    REQUIRE(area_ids.size() == 1);
    REQUIRE(map->GetStaticItem(area_ids.front()));
    CHECK(area_ids.front() == ident_t {(int64_t {1} << 50) + 40040031});
    CHECK(map->GetStaticItem(area_ids.front())->GetHex() == mpos {40, 40});
    CHECK_FALSE(map->IsHexMovable(mpos {40, 40}));
    CHECK(server->MapMngr.LoadRuntimeStaticItems(map, content_proto, mpos {50, 50}, mpos {5, 5}, msize {3, 3}, id_offset(mpos {50, 50})).empty());
    CHECK_THROWS(server->MapMngr.LoadRuntimeStaticItems(map, content_proto, mpos {60, 60}, mpos {10, 10}, msize {7, 1}, id_offset(mpos {60, 60})));
    CHECK_THROWS(server->MapMngr.LoadRuntimeStaticItems(map, content_proto, mpos {60, 60}, mpos {0, 0}, msize {0, 1}, id_offset(mpos {60, 60})));
    server->MapMngr.UnloadRuntimeStaticItems(map, area_ids);
    CHECK(map->GetStaticItems().size() == 2);

    // Loaded items merge with baked ones on a shared hex and leave the baked one when unloaded
    vector<ident_t> merged_ids {server->MapMngr.LoadRuntimeStaticItems(baked_map, content_proto, mpos {10, 10}, id_offset(mpos {10, 10}))};
    CHECK(baked_map->GetStaticItemsOnHex(mpos {12, 13}).size() == 2);
    CHECK(baked_map->GetStaticItems().size() == 4);
    CHECK_FALSE(baked_map->IsHexMovable(mpos {12, 13}));
    REQUIRE(baked_map->RemoveStaticItem(ident_t {21}));
    CHECK(baked_map->GetStaticItemsOnHex(mpos {12, 13}).size() == 1);
    CHECK_FALSE(baked_map->IsHexMovable(mpos {12, 13}));
    server->MapMngr.UnloadRuntimeStaticItems(baked_map, merged_ids);
    CHECK(baked_map->GetStaticItemsOnHex(mpos {12, 13}).empty());
    CHECK(baked_map->IsHexMovable(mpos {12, 13}));
    CHECK(baked_map->GetStaticItems().size() == 1);

    // Critters and dynamic items come as entities of the map
    vector<ident_t> entity_ids {server->MapMngr.GenerateContent(map, content_proto, mpos {50, 60})};
    REQUIRE(entity_ids.size() == 2);
    auto critter {map->GetCritter(entity_ids[0])};
    auto item {map->GetItem(entity_ids[1])};
    REQUIRE(critter);
    REQUIRE(item);
    CHECK(critter->GetHex() == mpos {56, 67});
    CHECK(item->GetHex() == mpos {54, 65});
    CHECK_THROWS(server->MapMngr.GenerateContent(map, content_proto, mpos {195, 0}));

    // Cached content is released on request unless a map instance of that proto exists
    CHECK(server->MapMngr.UnloadStaticMap(content_proto));
    CHECK_FALSE(server->MapMngr.IsStaticMapLoaded(content_proto));
    CHECK(server->MapMngr.UnloadStaticMap(content_proto));
    CHECK_FALSE(server->MapMngr.UnloadStaticMap(baked_map->GetProtoMap()));
    server->MapMngr.LoadStaticMap(content_proto, false);
    CHECK(server->MapMngr.IsStaticMapLoaded(content_proto));
    REQUIRE(server->MapMngr.UnloadStaticMap(content_proto));
    server->MapMngr.LoadStaticMaps(vector<ptr<const ProtoMap>> {content_proto}, false);
    CHECK(server->MapMngr.IsStaticMapLoaded(content_proto));
    server->MapMngr.UnloadRuntimeStaticItems(map, second_ids);
    CHECK(map->GetStaticItems().empty());

    // Concurrent first requests for one map wait for a single read and share its result
    REQUIRE(server->MapMngr.UnloadStaticMap(content_proto));
    constexpr size_t request_count {8};
    vector<nptr<StaticMap>> results(request_count);
    vector<string> errors(request_count);
    std::atomic_bool start {};
    vector<std::thread> requests {};

    for (size_t i {0}; i < request_count; i++) {
        requests.emplace_back([&, i] {
            while (!start.load()) {
                std::this_thread::yield();
            }

            try {
                results[i] = server->MapMngr.GetStaticMap(content_proto);
            }
            catch (const std::exception& ex) {
                errors[i] = ex.what();
            }
        });
    }

    start.store(true);

    for (auto& request : requests) {
        request.join();
    }

    for (size_t i {0}; i < request_count; i++) {
        INFO(errors[i]);
        REQUIRE(results[i]);
        CHECK(results[i] == results.front());
    }

    CHECK(server->MapMngr.IsStaticMapLoaded(content_proto));
    CHECK(results.front()->GetStaticItems().size() == 2);

    // A background load returns at once; a request before it finishes waits for the same read
    REQUIRE(server->MapMngr.UnloadStaticMap(content_proto));
    server->MapMngr.LoadStaticMap(content_proto, true);
    CHECK(server->MapMngr.GetStaticMap(content_proto)->GetStaticItems().size() == 2);
    REQUIRE(server->MapMngr.UnloadStaticMap(content_proto));
    server->MapMngr.LoadStaticMaps(vector<ptr<const ProtoMap>> {content_proto, baked_map->GetProtoMap()}, true);
    auto preloaded {server->MapMngr.GetStaticMap(content_proto)};
    CHECK(preloaded->GetStaticItems().size() == 2);
    CHECK(server->MapMngr.IsStaticMapLoaded(content_proto));
    vector<ident_t> preloaded_ids {server->MapMngr.LoadRuntimeStaticItems(map, content_proto, mpos {60, 60}, id_offset(mpos {60, 60}))};
    CHECK(preloaded_ids.size() == 2);
    server->MapMngr.UnloadRuntimeStaticItems(map, preloaded_ids);
}

TEST_CASE("MapManagerRejectsMapLargerThanEngineMaximum")
{
    if constexpr (GameSettings::MAX_MAP_SIZE < std::numeric_limits<mcoord_t>::max()) {
        auto settings {ServerMapOperationsTests::MakeSettings()};
        msize oversized {numeric_cast<mcoord_t>(GameSettings::MAX_MAP_SIZE + 1), 10};
        auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources(oversized))};
        auto shutdown {scope_exit([&server]() noexcept {
            safe_call([&server] {
                if (server->IsStarted() || server->IsStartingError()) {
                    server->Shutdown();
                }
            });
        })};

        // Baked map content is read on first use, so the oversized map fails there instead of at startup
        string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
        INFO(startup_error);
        REQUIRE(startup_error.empty());
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

        auto map_proto {server->GetProtoMap(server->Hashes.to_hashed_string("TestMap"))};
        REQUIRE(map_proto);
        CHECK_THROWS_WITH(server->MapMngr.GetStaticMap(map_proto), Catch::Matchers::ContainsSubstring("Map size exceeds the engine maximum"));
        CHECK_FALSE(server->MapMngr.IsStaticMapLoaded(map_proto));

        // A failed background read reaches the next request, which reads the map again
        server->MapMngr.LoadStaticMaps(vector<ptr<const ProtoMap>> {map_proto}, true);
        CHECK_THROWS_WITH(server->MapMngr.GetStaticMap(map_proto), Catch::Matchers::ContainsSubstring("Map size exceeds the engine maximum"));
        CHECK_FALSE(server->MapMngr.IsStaticMapLoaded(map_proto));
    }
}

TEST_CASE("MapPathGagChecksRespectStaticBlockers", "[map-path]")
{
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};
    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    array<hstring, 1> map_pids {server->Hashes.to_hashed_string("StaticMap")};
    auto location {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("TestLocation"), map_pids)};
    auto maps {location->GetMaps()};
    REQUIRE(maps.size() == 1);
    auto map {maps.front()};
    auto allow_gag {[](ptr<const Item>) { return true; }};

    for (mpos hex : {mpos {12, 13}, mpos {14, 15}, mpos {11, 14}}) {
        auto gag {server->ItemMngr.CreateItemOnHex(map, hex, mdir {}, server->Hashes.to_hashed_string("TestItem"), nullptr)};
        gag->SetNoBlock(false);
        gag->SetShootThru(true);
        gag->SetIsGag(true);
    }

    CHECK(map->IsHexMovable(mpos {11, 13}));
    CHECK_FALSE(map->IsHexMovable(mpos {11, 14}));
    CHECK_FALSE(map->CheckGagItem(mpos {11, 14}, {}));
    CHECK(map->CheckGagItem(mpos {11, 14}, allow_gag));
    CHECK(server->MapMngr.FindPath(map, nullptr, mpos {11, 13}, mpos {11, 14}, 0, 0, {}, allow_gag).Result == FindPathOutput::ResultType::Ok);

    for (mpos target : {mpos {12, 13}, mpos {14, 15}}) {
        CHECK_FALSE(map->IsHexMovable(target));
        CHECK_FALSE(map->CheckGagItem(target, {}));
        CHECK_FALSE(map->CheckGagItem(target, allow_gag));
        CHECK(server->MapMngr.FindPath(map, nullptr, mpos {11, 13}, target, 0, 0, {}, allow_gag).Result == FindPathOutput::ResultType::HexBusy);
    }

    array<mpos, 3> targets {mpos {12, 13}, mpos {14, 15}, mpos {11, 14}};
    CHECK(server->MapMngr.FindReachableHexes(map, mpos {11, 13}, targets, allow_gag) == vector<mpos> {mpos {11, 14}});

    REQUIRE(map->RemoveStaticItem(ident_t {21}));
    CHECK_FALSE(map->IsHexMovable(mpos {12, 13}));
    CHECK(map->CheckGagItem(mpos {12, 13}, allow_gag));
    CHECK(server->MapMngr.FindPath(map, nullptr, mpos {11, 13}, mpos {12, 13}, 0, 0, {}, allow_gag).Result == FindPathOutput::ResultType::Ok);
    CHECK_FALSE(map->CheckGagItem(mpos {14, 15}, allow_gag));
}

TEST_CASE("MapPathfindingObstaclePolicyFollowsObstacleProperty")
{
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};
    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    const hstring map_pids[] {server->Hashes.to_hashed_string("TestMap")};
    auto loc {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("TestLocation"), map_pids)};
    auto map {loc->GetMaps().front()};
    auto cr {server->CrMngr.CreateCritterOnMap(server->Hashes.to_hashed_string("TestCritter"), nullptr, map, mpos {20, 20}, mdir {0})};
    auto from_hex {cr->GetHex()};
    auto to_hex {cr->GetHex()};

    for (int32_t i {0}; i < 2; i++) {
        REQUIRE(GeometryHelper::MoveHexByDir(from_hex, mdir {0}.reverse(), map->GetSize()));
        REQUIRE(GeometryHelper::MoveHexByDir(to_hex, mdir {0}, map->GetSize()));
    }

    auto crosses_critter {[&](const FindPathOutput& path) {
        auto hex {from_hex};

        for (auto dir : path.Steps) {
            REQUIRE(GeometryHelper::MoveHexByDir(hex, dir, map->GetSize()));

            if (hex == cr->GetHex()) {
                return true;
            }
        }

        return false;
    }};

    auto check_paths {[&](bool should_cross) {
        auto path {server->MapMngr.FindPath(map, nullptr, from_hex, to_hex, 0, 0)};
        REQUIRE(path.Result == FindPathOutput::ResultType::Ok);
        CHECK(crosses_critter(path) == should_cross);

        const mpos targets[] {to_hex};
        auto path_to_any {server->MapMngr.FindPathToAny(map, nullptr, from_hex, targets, 0)};
        REQUIRE(path_to_any.Result == FindPathOutput::ResultType::Ok);
        CHECK(crosses_critter(path_to_any) == should_cross);
    }};

    cr->SetPathfindingObstacle(false);
    CHECK_FALSE(map->HasPathfindingObstacle(cr->GetHex(), nullptr));
    check_paths(true);

    cr->SetPathfindingObstacle(true);
    CHECK(map->HasPathfindingObstacle(cr->GetHex(), nullptr));
    CHECK_FALSE(map->HasPathfindingObstacle(cr->GetHex(), cr));
    check_paths(false);

    cr->SetPathfindingObstacle(false);
    CHECK_FALSE(map->HasPathfindingObstacle(cr->GetHex(), nullptr));
    check_paths(true);
}

// The index answers for the critters of its map alone: the end of an active movement and a reservation count until the
// movement stops, the reservation clears or the critter leaves the map; the find type filters dead critters out
TEST_CASE("MapMoveDestinationIndexFollowsMovementsReservationsAndMembership", "[map-movement]")
{
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};
    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    const hstring map_pids[] {server->Hashes.to_hashed_string("TestMap")};
    hstring critter_pid {server->Hashes.to_hashed_string("TestCritter")};
    auto loc {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("TestLocation"), map_pids)};
    auto other_loc {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("TestLocation"), map_pids)};
    ptr<Map> map {loc->GetMaps().front()};
    ptr<Map> other_map {other_loc->GetMaps().front()};
    auto mover {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, mpos {20, 20}, mdir {0})};
    auto observer {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, mpos {40, 40}, mdir {0})};

    auto start_moving {[&](mpos to_hex) -> mpos {
        auto path {server->MapMngr.FindPath(map, mover, mover->GetHex(), to_hex, mover->GetMultihex(), 0)};
        REQUIRE(path.Result == FindPathOutput::ResultType::Ok);
        server->StartCritterMoving(mover, 1, path.Steps, path.ControlSteps, ipos16 {}, nullptr);

        auto moving {mover->GetMoving()};
        REQUIRE(moving);

        return moving->GetEndHex();
    }};

    SECTION("ActiveMovementClaimsItsEndHexUntilItStops")
    {
        mpos end_hex {start_moving(mpos {26, 20})};

        CHECK(map->IsMoveDestination(end_hex, CritterFindType::Any, observer));
        CHECK(map->IsMoveDestination(end_hex, CritterFindType::Any, nullptr));
        CHECK_FALSE(map->IsMoveDestination(end_hex, CritterFindType::Any, mover));
        CHECK_FALSE(map->IsMoveDestination(mpos {27, 20}, CritterFindType::Any, observer));
        CHECK_FALSE(other_map->IsMoveDestination(end_hex, CritterFindType::Any, nullptr));

        mpos next_end_hex {start_moving(mpos {20, 26})};
        REQUIRE(next_end_hex != end_hex);
        CHECK_FALSE(map->IsMoveDestination(end_hex, CritterFindType::Any, observer));
        CHECK(map->IsMoveDestination(next_end_hex, CritterFindType::Any, observer));

        server->StopCritterMoving(mover);
        CHECK_FALSE(map->IsMoveDestination(next_end_hex, CritterFindType::Any, observer));
    }

    SECTION("ReservationClaimsItsHexUntilCleared")
    {
        mpos reserved_hex {30, 30};

        Server_Critter_ReserveMoveDestination(mover, reserved_hex);
        CHECK(mover->GetReservedMoveDestination() == reserved_hex);
        CHECK(Server_Map_IsMoveDestination(map, reserved_hex, CritterFindType::Any, observer));
        CHECK_FALSE(Server_Map_IsMoveDestination(map, reserved_hex, CritterFindType::Any, mover));

        // The reservation and the movement are separate claims on the same hex
        mpos end_hex {start_moving(reserved_hex)};
        REQUIRE(end_hex == reserved_hex);
        Server_Critter_ClearMoveDestinationReservation(mover);
        CHECK(map->IsMoveDestination(reserved_hex, CritterFindType::Any, observer));
        server->StopCritterMoving(mover);
        CHECK_FALSE(map->IsMoveDestination(reserved_hex, CritterFindType::Any, observer));

        CHECK_THROWS_WITH(Server_Map_IsMoveDestination(map, mpos {30000, 30000}, CritterFindType::Any, nullptr), Catch::Matchers::ContainsSubstring("Invalid hex arg"));
    }

    SECTION("TeleportStopsTheMovementClaimAndKeepsTheReservation")
    {
        mpos reserved_hex {30, 30};
        mpos end_hex {start_moving(mpos {26, 20})};
        mover->SetReservedMoveDestination(reserved_hex);

        server->MapMngr.TransferToMap(mover, map, mpos {22, 24}, mover->GetDir(), 2);
        CHECK_FALSE(mover->IsMoving());
        CHECK_FALSE(map->IsMoveDestination(end_hex, CritterFindType::Any, observer));
        CHECK(map->IsMoveDestination(reserved_hex, CritterFindType::Any, observer));
    }

    SECTION("MapChangeMovesTheReservationToTheNewMap")
    {
        mpos reserved_hex {30, 30};
        mpos end_hex {start_moving(mpos {26, 20})};
        mover->SetReservedMoveDestination(reserved_hex);

        server->MapMngr.TransferToMap(mover, other_map, mpos {50, 50}, mover->GetDir(), 2);
        CHECK_FALSE(map->IsMoveDestination(end_hex, CritterFindType::Any, observer));
        CHECK_FALSE(map->IsMoveDestination(reserved_hex, CritterFindType::Any, observer));
        CHECK(other_map->IsMoveDestination(reserved_hex, CritterFindType::Any, nullptr));

        server->CrMngr.DestroyCritter(mover);
        CHECK_FALSE(other_map->IsMoveDestination(reserved_hex, CritterFindType::Any, nullptr));
    }
}

TEST_CASE("MapMovableHexesInSightMatchesScalarLineTrace", "[map-visibility]")
{
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};
    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    hstring static_map_pid {server->Hashes.to_hashed_string("StaticMap")};
    array<hstring, 1> map_pids {static_map_pid};
    auto location {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("TestLocation"), map_pids)};
    auto isolated_location {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("TestLocation"), map_pids)};
    auto maps {location->GetMaps()};
    auto isolated_maps {isolated_location->GetMaps()};
    REQUIRE(maps.size() == 1);
    REQUIRE(isolated_maps.size() == 1);
    ptr<Map> map {maps.front()};
    ptr<Map> isolated_map {isolated_maps.front()};

    auto collect_reference {[&](ptr<const Map> target_map, mpos origin, int32_t radius) -> vector<mpos> {
        vector<mpos> expected {};
        msize map_size {target_map->GetSize()};

        for (int32_t x {0}; x < map_size.width; x++) {
            for (int32_t y {0}; y < map_size.height; y++) {
                mpos probe {numeric_cast<int16_t>(x), numeric_cast<int16_t>(y)};

                if (!target_map->IsHexMovable(probe)) {
                    continue;
                }

                int32_t distance {GeometryHelper::GetDistance(origin, probe)};

                if (distance > radius) {
                    continue;
                }

                mpos traced {probe};

                if (distance > 0) {
                    traced = server->MapMngr.TracePath(target_map, origin, probe, distance, 0.0f).PreBlock;
                }

                if (traced == probe) {
                    expected.emplace_back(probe);
                }
            }
        }

        return expected;
    }};

    auto check_query {[&](ptr<const Map> target_map, mpos origin, int32_t radius) {
        vector<mpos> expected {collect_reference(target_map, origin, radius)};

        CHECK(target_map->GetMovableHexesInSight(origin, radius) == expected);
    }};

    check_query(map, mpos {25, 25}, 0);
    check_query(map, mpos {25, 25}, 7);
    check_query(map, mpos {25, 25}, std::numeric_limits<int32_t>::max());

    for (mpos origin : {mpos {0, 25}, mpos {49, 25}, mpos {25, 0}, mpos {25, 49}}) {
        check_query(map, origin, 7);
    }

    mpos control_origin {11, 12};
    mpos blocked_probe {12, 13};
    mpos clear_probe {13, 12};
    int32_t control_radius {3};
    vector<mpos> visible {map->GetMovableHexesInSight(control_origin, control_radius)};
    REQUIRE_FALSE(map->IsHexMovable(blocked_probe));
    REQUIRE(map->IsHexMovable(clear_probe));
    CHECK(std::ranges::find(visible, blocked_probe) == visible.end());
    CHECK(std::ranges::find(visible, clear_probe) != visible.end());
    CHECK(visible == collect_reference(map, control_origin, control_radius));

    vector<mpos> before_invalid {visible};
    CHECK_THROWS(map->GetMovableHexesInSight(control_origin, -1));
    CHECK_THROWS(map->GetMovableHexesInSight(mpos {-1, 0}, control_radius));
    CHECK_THROWS(map->GetMovableHexesInSight(mpos {50, 0}, control_radius));
    CHECK(map->GetMovableHexesInSight(control_origin, control_radius) == before_invalid);

    map->SetHexManualBlock(clear_probe, true, true);
    vector<mpos> manually_blocked {map->GetMovableHexesInSight(control_origin, control_radius)};
    CHECK(std::ranges::find(manually_blocked, clear_probe) == manually_blocked.end());
    CHECK(manually_blocked == collect_reference(map, control_origin, control_radius));

    map->SetHexManualBlock(clear_probe, false, false);
    CHECK(map->GetMovableHexesInSight(control_origin, control_radius) == visible);
    CHECK(isolated_map->GetMovableHexesInSight(control_origin, control_radius) == visible);

    REQUIRE(map->RemoveStaticItem(ident_t {21}));
    CHECK(map->IsHexMovable(blocked_probe));
    CHECK_FALSE(isolated_map->IsHexMovable(blocked_probe));

    vector<mpos> statically_unblocked {map->GetMovableHexesInSight(control_origin, control_radius)};
    CHECK(std::ranges::find(statically_unblocked, blocked_probe) != statically_unblocked.end());
    CHECK(statically_unblocked == collect_reference(map, control_origin, control_radius));
    CHECK(isolated_map->GetMovableHexesInSight(control_origin, control_radius) == visible);
}

TEST_CASE("ServerMapGeometryFootprint")
{
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};
    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    hstring geometry_pid {server->Hashes.to_hashed_string("TestGeometryItem")};
    hstring override_pid {server->Hashes.to_hashed_string("TestGeometryOverrideItem")};
    hstring geometry_map_pid {server->Hashes.to_hashed_string("GeometryMap")};
    hstring location_pid {server->Hashes.to_hashed_string("TestLocation")};

    auto location {server->MapMngr.CreateLocation(location_pid, vector<hstring> {server->Hashes.to_hashed_string("TestMap"), geometry_map_pid})};
    REQUIRE(location->GetMaps().size() == 2);
    ptr<Map> map {location->GetMaps().front()};
    ptr<Map> static_instance {location->GetMaps().back()};
    msize map_size {map->GetSize()};

    auto neighbor {[map_size](mpos hex, hdir dir) -> mpos {
        REQUIRE(GeometryHelper::MoveHexByDir(hex, mdir(dir), map_size));
        return hex;
    }};

    auto add_item {[&](hstring pid, mpos hex, int32_t dir) -> ptr<Item> { return server->ItemMngr.CreateItemOnHex(map, hex, mdir(dir), pid, nullptr); }};

    // Every blocked hex of a square window around the origin, to compare whole footprints
    auto blocked_hexes {[](ptr<Map> check_map, mpos origin) {
        vector<mpos> blocked {};

        for (int32_t y {origin.y - 4}; y <= origin.y + 4; y++) {
            for (int32_t x {origin.x - 4}; x <= origin.x + 4; x++) {
                mpos hex {numeric_cast<mcoord_t>(x), numeric_cast<mcoord_t>(y)};

                if (!check_map->IsHexMovable(hex)) {
                    blocked.emplace_back(hex);
                }
            }
        }

        return blocked;
    }};

    mpos origin {20, 20};
    mpos east {neighbor(origin, hdir::East)};
    mpos south_east {neighbor(origin, hdir::SouthEast)};

    SECTION("DirSelectsTheBlockedHexes")
    {
        auto item_0 {add_item(geometry_pid, origin, 0)};
        CHECK_FALSE(map->IsHexMovable(origin));
        CHECK_FALSE(map->IsHexMovable(east));
        CHECK(map->IsHexMovable(south_east));
        map->RemoveItem(item_0->GetId());

        auto item_60 {add_item(geometry_pid, origin, 60)};
        CHECK_FALSE(map->IsHexMovable(origin));
        CHECK(map->IsHexMovable(east));
        CHECK_FALSE(map->IsHexMovable(south_east));
        map->RemoveItem(item_60->GetId());
    }

    SECTION("OverrideWinsForFootprint")
    {
        // The item override {5, 1} is one step in direction 5, whatever the sprite geometry says
        mpos override_hex {neighbor(origin, hdir(5))};
        auto item {add_item(override_pid, origin, 60)};

        CHECK_FALSE(map->IsHexMovable(origin));
        CHECK_FALSE(map->IsHexMovable(override_hex));
        CHECK(map->IsHexMovable(east));
        CHECK(map->IsHexMovable(south_east));
        CHECK(blocked_hexes(map, origin).size() == 2);
        map->RemoveItem(item->GetId());
    }

    SECTION("EdgePlacementIsAllowed")
    {
        // Dir 0 adds the East neighbour and Dir 60 the South-East one, so the edge hex keeps only the second inside the map
        mpos edge {0, 0};
        mpos inside_hex {};
        bool found_edge {false};

        for (mpos candidate : {mpos {0, 20}, mpos {0, 21}, mpos {numeric_cast<mcoord_t>(map_size.width - 1), 20}, mpos {numeric_cast<mcoord_t>(map_size.width - 1), 21}}) {
            mpos east_probe {candidate};
            mpos south_east_probe {candidate};

            if (!found_edge && !GeometryHelper::MoveHexByDir(east_probe, mdir(hdir::East), map_size) && GeometryHelper::MoveHexByDir(south_east_probe, mdir(hdir::SouthEast), map_size)) {
                edge = candidate;
                inside_hex = south_east_probe;
                found_edge = true;
            }
        }

        REQUIRE(found_edge);

        auto outside_item {add_item(geometry_pid, edge, 0)};
        CHECK(map->GetItem(outside_item->GetId()) == outside_item);
        CHECK_FALSE(map->IsHexMovable(edge));

        // The off-map hex is skipped, which leaves no entry besides the main hex
        auto outside_entries {outside_item->GetMultihexEntries()};
        CHECK((!outside_entries || outside_entries->empty()));

        map->RemoveItem(outside_item->GetId());
        CHECK(map->IsHexMovable(edge));

        auto inside_item {add_item(geometry_pid, edge, 60)};
        auto inside_entries {inside_item->GetMultihexEntries()};
        REQUIRE(inside_entries);
        CHECK(*inside_entries == vector<mpos> {inside_hex});
        CHECK_FALSE(map->IsHexMovable(edge));
        CHECK_FALSE(map->IsHexMovable(inside_hex));

        map->RemoveItem(inside_item->GetId());
        CHECK(map->IsHexMovable(edge));
        CHECK(map->IsHexMovable(inside_hex));
    }

    SECTION("StaticItemMatchesDynamic")
    {
        auto static_proto {server->GetProtoMap(geometry_map_pid)};
        REQUIRE(static_proto);
        auto static_map {server->MapMngr.GetStaticMap(static_proto)};
        auto static_item {static_map->GetStaticItem(ident_t {41})};
        REQUIRE(static_item);
        CHECK(static_item->GetDir() == mdir(60));

        CHECK(static_map->GetField(origin).MoveBlocked);
        CHECK(static_map->GetField(south_east).MoveBlocked);
        CHECK_FALSE(static_map->GetField(east).MoveBlocked);

        auto dynamic_item {add_item(geometry_pid, origin, 60)};
        vector<mpos> dynamic_blocked {blocked_hexes(map, origin)};
        CHECK(dynamic_blocked.size() >= 2);
        CHECK(blocked_hexes(static_instance, origin) == dynamic_blocked);
        CHECK_FALSE(static_instance->IsHexMovable(south_east));
        map->RemoveItem(dynamic_item->GetId());
    }

    SECTION("RuntimeStaticItemMatchesDynamic")
    {
        auto static_proto {server->GetProtoMap(geometry_map_pid)};
        REQUIRE(static_proto);
        mpos runtime_origin {30, 30};
        mpos runtime_south_east {neighbor(runtime_origin, hdir::SouthEast)};
        int64_t id_offset {int64_t {1} << 50};

        vector<ident_t> ids {server->MapMngr.LoadRuntimeStaticItems(map, static_proto, runtime_origin, origin, msize {1, 1}, id_offset)};
        REQUIRE(ids.size() == 1);
        vector<mpos> runtime_blocked {blocked_hexes(map, runtime_origin)};
        CHECK(runtime_blocked.size() >= 2);
        CHECK_FALSE(map->IsHexMovable(runtime_south_east));

        server->MapMngr.UnloadRuntimeStaticItems(map, ids);
        CHECK(blocked_hexes(map, runtime_origin).empty());

        auto dynamic_item {add_item(geometry_pid, runtime_origin, 60)};
        CHECK(blocked_hexes(map, runtime_origin) == runtime_blocked);
        map->RemoveItem(dynamic_item->GetId());
    }

    SECTION("RefreshFollowsDir")
    {
        auto item {add_item(geometry_pid, origin, 0)};
        CHECK_FALSE(map->IsHexMovable(east));
        CHECK(map->IsHexMovable(south_east));

        item->SetDir(mdir(60));
        map->RefreshItemFootprint(item);
        CHECK_FALSE(map->IsHexMovable(origin));
        CHECK(map->IsHexMovable(east));
        CHECK_FALSE(map->IsHexMovable(south_east));

        map->RemoveItem(item->GetId());
        CHECK(blocked_hexes(map, origin).empty());
    }

    SECTION("RemoveClearsTheFootprint")
    {
        auto item {add_item(geometry_pid, origin, 60)};
        CHECK(blocked_hexes(map, origin).size() >= 2);

        map->RemoveItem(item->GetId());
        CHECK(blocked_hexes(map, origin).empty());
    }
}

TEST_CASE("ServerMapGeometryMoves")
{
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};
    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    hstring geometry_pid {server->Hashes.to_hashed_string("TestGeometryItem")};
    hstring location_pid {server->Hashes.to_hashed_string("TestLocation")};

    auto location {server->MapMngr.CreateLocation(location_pid, vector<hstring> {server->Hashes.to_hashed_string("TestMap")})};
    ptr<Map> map {location->GetMaps().front()};
    msize map_size {map->GetSize()};

    auto neighbor {[map_size](mpos hex, hdir dir) -> mpos {
        REQUIRE(GeometryHelper::MoveHexByDir(hex, mdir(dir), map_size));
        return hex;
    }};

    mpos origin {20, 20};
    mpos east {neighbor(origin, hdir::East)};
    mpos south_east {neighbor(origin, hdir::SouthEast)};

    // An observer that sees the origin counts how many times the item appears to it
    auto observer {server->CrMngr.CreateCritterOnMap(server->Hashes.to_hashed_string("TestCritter"), nullptr, map, mpos {24, 24}, mdir {0})};
    observer->SetLookDistance(10);
    int32_t appeared_count {0};
    Entity::EventCallbackData appeared {};
    appeared.SubscriptionPtr = reinterpret_cast<uintptr_t>(&appeared_count);
    appeared.Callback = [&appeared_count](FuncCallData&) {
        appeared_count++;
        return Entity::EventResult::ContinueChain;
    };
    observer->OnItemOnMapAppeared.Subscribe(std::move(appeared));
    int32_t disappeared_count {0};
    Entity::EventCallbackData disappeared {};
    disappeared.SubscriptionPtr = reinterpret_cast<uintptr_t>(&disappeared_count);
    disappeared.Callback = [&disappeared_count](FuncCallData&) {
        disappeared_count++;
        return Entity::EventResult::ContinueChain;
    };
    observer->OnItemOnMapDisappeared.Subscribe(std::move(disappeared));
    auto unsubscribe {scope_exit([&]() noexcept {
        safe_call([&] {
            if (!observer->IsDestroyed()) {
                observer->OnItemOnMapAppeared.Unsubscribe(reinterpret_cast<uintptr_t>(&appeared_count));
                observer->OnItemOnMapDisappeared.Unsubscribe(reinterpret_cast<uintptr_t>(&disappeared_count));
            }
        });
    })};

    auto add_item {[&](hstring pid, mdir dir) -> ptr<Item> {
        auto item {server->ItemMngr.CreateItemOnHex(map, origin, dir, pid, nullptr)};
        REQUIRE(observer->CanSeeItemOnMap(item));
        return item;
    }};

    SECTION("StartHexSearchEndsOnTheLastHexInRadius")
    {
        bool last_free {GENERATE(false, true)};
        CAPTURE(last_free);
        int32_t count {GeometryHelper::HexesInRadius(2)};
        mpos last {origin};
        REQUIRE(GeometryHelper::MoveHexAroundAway(last, count - 1, map_size));
        REQUIRE(GeometryHelper::GetDistance(origin, last) == 2);
        mpos outside {origin};
        REQUIRE(GeometryHelper::MoveHexAroundAway(outside, count, map_size));
        REQUIRE(map->IsHexMovable(outside));

        for (int32_t i {0}; i < count; i++) {
            mpos pos {origin};
            REQUIRE(GeometryHelper::MoveHexAroundAway(pos, i, map_size));
            map->SetHexManualBlock(pos, !last_free || pos != last, true);
        }

        auto found {map->FindStartHex(origin, 0, 2, false)};
        REQUIRE(found.has_value() == last_free);

        if (found) {
            CHECK(*found == last);
        }

        auto cr {server->CrMngr.CreateCritterOnMap(server->Hashes.to_hashed_string("TestCritter"), nullptr, map, origin, mdir {0})};
        CHECK(cr->GetHex() == (last_free ? last : origin));
    }

    SECTION("NestedVisibilityRefreshPublishesOneAppearancePerObserver")
    {
        auto other {server->CrMngr.CreateCritterOnMap(server->Hashes.to_hashed_string("TestCritter"), nullptr, map, mpos {23, 24}, mdir {0})};
        other->SetLookDistance(10);

        int32_t refreshes {};
        int32_t other_appearances {};
        uintptr_t subscription_id {reinterpret_cast<uintptr_t>(&refreshes)};
        Entity::EventCallbackData refresh {};
        refresh.SubscriptionPtr = subscription_id;
        refresh.Callback = [&](FuncCallData&) {
            refreshes++;
            server->MapMngr.ProcessVisibleItems(other);
            return Entity::EventResult::ContinueChain;
        };
        observer->OnItemOnMapAppeared.Subscribe(std::move(refresh));

        Entity::EventCallbackData count {};
        count.SubscriptionPtr = subscription_id;
        count.Callback = [&](FuncCallData&) {
            other_appearances++;
            return Entity::EventResult::ContinueChain;
        };
        other->OnItemOnMapAppeared.Subscribe(std::move(count));
        auto unsubscribe_appearances {scope_exit([&]() noexcept {
            safe_call([&] {
                observer->OnItemOnMapAppeared.Unsubscribe(subscription_id);
                other->OnItemOnMapAppeared.Unsubscribe(subscription_id);
            });
        })};

        auto item {add_item(geometry_pid, mdir {0})};
        CHECK(refreshes == 1);
        CHECK(other_appearances == 1);
        REQUIRE(other->CheckVisibleItem(item->GetId()));

        // A genuine removal followed by a new placement must still publish the new appearance
        auto rotated {server->ItemMngr.MoveItem(item, map, origin, mdir {60})};
        REQUIRE(rotated == item);
        CHECK(refreshes == 2);
        CHECK(other_appearances == 2);
        CHECK(other->CheckVisibleItem(item->GetId()));
    }

    SECTION("PropertyCallbackCanRetireTheNextObserver")
    {
        auto other {server->CrMngr.CreateCritterOnMap(server->Hashes.to_hashed_string("TestCritter"), nullptr, map, mpos {23, 24}, mdir {0})};
        auto held_other {other.hold_ref()};
        other->SetLookDistance(10);
        auto item {add_item(geometry_pid, mdir {0})};
        REQUIRE(other->CheckVisibleItem(item->GetId()));

        int32_t changes {};
        uintptr_t subscription_id {reinterpret_cast<uintptr_t>(&changes)};
        Entity::EventCallbackData changed {};
        changed.SubscriptionPtr = subscription_id;
        changed.Callback = [&](FuncCallData&) {
            changes++;
            server->CrMngr.DestroyCritter(other);
            return Entity::EventResult::ContinueChain;
        };
        observer->OnItemOnMapChanged.Subscribe(std::move(changed));
        auto unsubscribe_changed {scope_exit([&]() noexcept { safe_call([&] { observer->OnItemOnMapChanged.Unsubscribe(subscription_id); }); })};

        item->SetLightDistance(3);
        CHECK(changes == 1);
        CHECK(held_other->IsDestroyed());
        CHECK(observer->CheckVisibleItem(item->GetId()));
        CHECK(item->GetLightDistance() == 3);
    }

    SECTION("EveryObserverLosesVisibilityBeforeRemovalCallbacks")
    {
        string action {GENERATE(as<string> {}, "keep", "destroy item", "place item", "destroy observer", "move observer")};
        CAPTURE(action);
        auto other {server->CrMngr.CreateCritterOnMap(server->Hashes.to_hashed_string("TestCritter"), nullptr, map, mpos {23, 24}, mdir {0})};
        auto held_other {other.hold_ref()};
        other->SetLookDistance(10);
        auto other_location {server->MapMngr.CreateLocation(location_pid, vector<hstring> {server->Hashes.to_hashed_string("TestMap")})};
        ptr<Map> other_map {other_location->GetMaps().front()};
        auto item {add_item(geometry_pid, mdir(0))};
        auto held_item {item.hold_ref()};
        ident_t id {item->GetId()};
        REQUIRE(observer->CheckVisibleItem(id));
        REQUIRE(other->CheckVisibleItem(id));

        bool visible_during_callback {};
        int32_t calls {};
        int32_t other_calls {};
        uintptr_t subscription_id {reinterpret_cast<uintptr_t>(&calls)};
        Entity::EventCallbackData on_remove {};
        on_remove.SubscriptionPtr = subscription_id;
        on_remove.Callback = [&](FuncCallData&) {
            calls++;
            visible_during_callback = other->CheckVisibleItem(id);

            if (action == "destroy item") {
                server->ItemMngr.DestroyItem(item);
            }
            else if (action == "place item") {
                server->ItemMngr.MoveItem(item, other);
            }
            else if (action == "destroy observer") {
                server->CrMngr.DestroyCritter(other);
            }
            else if (action == "move observer") {
                server->MapMngr.TransferToMap(other, other_map, mpos {20, 20}, mdir {0}, std::nullopt);
            }

            return Entity::EventResult::ContinueChain;
        };
        observer->OnItemOnMapDisappeared.Subscribe(std::move(on_remove));

        Entity::EventCallbackData on_other_remove {};
        on_other_remove.SubscriptionPtr = subscription_id;
        on_other_remove.Callback = [&other_calls](FuncCallData&) {
            other_calls++;
            return Entity::EventResult::ContinueChain;
        };
        other->OnItemOnMapDisappeared.Subscribe(std::move(on_other_remove));
        auto unsubscribe_remove {scope_exit([&]() noexcept { safe_call([&] { observer->OnItemOnMapDisappeared.Unsubscribe(subscription_id); }); })};

        auto moved {server->ItemMngr.MoveItem(item, observer)};
        CHECK(calls == 1);
        CHECK(other_calls == (action == "keep" ? 1 : 0));
        CHECK_FALSE(visible_during_callback);
        CHECK(held_item->IsDestroyed() == (action == "destroy item"));
        CHECK(static_cast<bool>(moved) == (action == "keep" || action == "destroy observer" || action == "move observer"));
        CHECK_FALSE(map->GetItem(id));
        CHECK_FALSE(observer->CheckVisibleItem(id));

        if (action == "move observer") {
            CHECK(other->GetMapId() == other_map->GetId());
        }
        if (action == "place item") {
            CHECK(held_item->GetCritterId() == other->GetId());
        }
        if (action != "destroy observer") {
            CHECK_FALSE(other->CheckVisibleItem(id));
            other->OnItemOnMapDisappeared.Unsubscribe(subscription_id);
        }
    }

    SECTION("SameHexOtherDirReplaces")
    {
        auto item {add_item(geometry_pid, mdir(0))};
        CHECK(item->GetDir() == mdir(0));
        CHECK_FALSE(map->IsHexMovable(east));
        CHECK(map->IsHexMovable(south_east));
        int32_t appeared_before {appeared_count};
        int32_t disappeared_before {disappeared_count};

        auto moved {server->ItemMngr.MoveItem(item, map, item->GetHex(), mdir(60))};
        REQUIRE(moved);
        CHECK(moved == item);
        CHECK(disappeared_count == disappeared_before + 1);
        CHECK(item->GetDir() == mdir(60));
        CHECK(item->GetHex() == origin);
        CHECK(map->GetItem(item->GetId()) == item);
        CHECK_FALSE(map->IsHexMovable(origin));
        CHECK(map->IsHexMovable(east));
        CHECK_FALSE(map->IsHexMovable(south_east));
        CHECK(appeared_count == appeared_before + 1);
        CHECK(map->GetItemsOnHex(origin).size() == 1);

        map->RemoveItem(item->GetId());
    }

    SECTION("SameHexSameDirIsNoop")
    {
        auto item {add_item(geometry_pid, mdir(60))};
        vector<mpos> entries_before {};

        if (auto entries {item->GetMultihexEntries()}) {
            entries_before = *entries;
        }

        int32_t appeared_before {appeared_count};
        int32_t disappeared_before {disappeared_count};

        auto moved {server->ItemMngr.MoveItem(item, map, item->GetHex(), mdir(60))};
        REQUIRE(moved);
        CHECK(moved == item);
        CHECK(appeared_count == appeared_before);
        CHECK(disappeared_count == disappeared_before);
        CHECK(item->GetDir() == mdir(60));
        CHECK_FALSE(map->IsHexMovable(south_east));
        CHECK(map->IsHexMovable(east));

        vector<mpos> entries_after {};

        if (auto entries {item->GetMultihexEntries()}) {
            entries_after = *entries;
        }

        CHECK(entries_after == entries_before);

        map->RemoveItem(item->GetId());
    }

    SECTION("PicMapSwapRefreshesFootprint")
    {
        hstring plain_pic {server->Hashes.to_hashed_string("Test/Plain.png")};
        hstring bench_pic {server->Hashes.to_hashed_string("Test/Bench.fofrm")};
        auto item {add_item(geometry_pid, mdir(0))};
        REQUIRE(item->GetPicMap() == bench_pic);
        CHECK_FALSE(map->IsHexMovable(east));
        CHECK(map->GetItemsOnHex(east).size() == 1);

        item->SetPicMap(plain_pic);
        CHECK_FALSE(map->IsHexMovable(origin));
        CHECK(map->IsHexMovable(east));
        CHECK(map->GetItemsOnHex(east).empty());
        CHECK(map->GetItemsOnHex(origin).size() == 1);

        item->SetPicMap(bench_pic);
        CHECK_FALSE(map->IsHexMovable(origin));
        CHECK_FALSE(map->IsHexMovable(east));
        CHECK(map->IsHexMovable(south_east));
        CHECK(map->GetItemsOnHex(east).size() == 1);

        map->RemoveItem(item->GetId());
        CHECK(map->IsHexMovable(origin));
        CHECK(map->IsHexMovable(east));
        CHECK(map->GetItemsOnHex(east).empty());
    }

    SECTION("MultihexLinesChangeOnMapRefreshes")
    {
        // The item override {5, 1} is one step in direction 5 and wins over the sprite geometry
        mpos override_hex {neighbor(origin, hdir(5))};
        auto item {add_item(geometry_pid, mdir(0))};
        CHECK_FALSE(map->IsHexMovable(east));
        CHECK(map->IsHexMovable(override_hex));

        CHECK_NOTHROW(item->SetMultihexLines({5, 1}));
        CHECK_FALSE(map->IsHexMovable(origin));
        CHECK(map->IsHexMovable(east));
        CHECK_FALSE(map->IsHexMovable(override_hex));
        CHECK(map->GetItemsOnHex(east).empty());

        CHECK_NOTHROW(item->SetMultihexLines({}));
        CHECK_FALSE(map->IsHexMovable(east));
        CHECK(map->IsHexMovable(override_hex));
        CHECK(map->GetItemsOnHex(override_hex).empty());

        map->RemoveItem(item->GetId());
    }

    SECTION("MultihexLinesWriteDuringMapTeardownAddsNoFootprintFailure")
    {
        auto item {add_item(geometry_pid, mdir(0))};
        auto item_holder {item.hold_ref()};
        int32_t map_finish_count {0};
        int32_t item_finish_count {0};
        int32_t write_failures {0};

        // The writes reach the footprint post-setter while the map is already being destroyed; the lambdas record a throw
        // because the event dispatcher reports callback exceptions and continues
        Entity::EventCallbackData map_finish {};
        map_finish.SubscriptionPtr = reinterpret_cast<uintptr_t>(&map_finish_count);
        map_finish.Callback = [&](FuncCallData&) {
            map_finish_count++;

            try {
                item->SetMultihexLines({5, 1});
            }
            catch (const std::exception&) {
                write_failures++;
            }

            return Entity::EventResult::ContinueChain;
        };
        Entity::EventCallbackData item_finish {};
        item_finish.SubscriptionPtr = reinterpret_cast<uintptr_t>(&item_finish_count);
        item_finish.Callback = [&](FuncCallData&) {
            item_finish_count++;

            try {
                item->SetMultihexLines({});
            }
            catch (const std::exception&) {
                write_failures++;
            }

            return Entity::EventResult::ContinueChain;
        };
        server->OnMapFinish.Subscribe(std::move(map_finish));
        server->OnItemFinish.Subscribe(std::move(item_finish));
        auto unsubscribe_finish {scope_exit([&]() noexcept {
            safe_call([&] {
                server->OnMapFinish.Unsubscribe(reinterpret_cast<uintptr_t>(&map_finish_count));
                server->OnItemFinish.Unsubscribe(reinterpret_cast<uintptr_t>(&item_finish_count));
            });
        })};

        server->MapMngr.DestroyMap(map);
        REQUIRE(map_finish_count == 1);
        REQUIRE(item_finish_count == 1);
        CHECK(write_failures == 0);
        CHECK(item->IsDestroyed());
    }

    SECTION("MultihexLinesWriteInItemFinishRefreshesFootprint")
    {
        mpos override_hex {neighbor(origin, hdir(5))};
        auto item {add_item(geometry_pid, mdir(0))};
        auto item_holder {item.hold_ref()};
        int32_t item_finish_count {0};
        int32_t write_failures {0};
        bool override_blocked {false};

        Entity::EventCallbackData item_finish {};
        item_finish.SubscriptionPtr = reinterpret_cast<uintptr_t>(&item_finish_count);
        item_finish.Callback = [&](FuncCallData&) {
            item_finish_count++;

            try {
                item->SetMultihexLines({5, 1});
                override_blocked = !map->IsHexMovable(override_hex);
            }
            catch (const std::exception&) {
                write_failures++;
            }

            return Entity::EventResult::ContinueChain;
        };
        server->OnItemFinish.Subscribe(std::move(item_finish));
        auto unsubscribe_finish {scope_exit([&]() noexcept { safe_call([&] { server->OnItemFinish.Unsubscribe(reinterpret_cast<uintptr_t>(&item_finish_count)); }); })};

        CHECK_FALSE(map->IsHexMovable(east));
        server->ItemMngr.DestroyItem(item);
        REQUIRE(item_finish_count == 1);
        CHECK(write_failures == 0);

        // The finish handler saw the refreshed footprint, and destroying the item then releases every hex
        CHECK(override_blocked);
        CHECK(item->IsDestroyed());
        CHECK(map->IsHexMovable(origin));
        CHECK(map->IsHexMovable(east));
        CHECK(map->IsHexMovable(override_hex));
        CHECK(map->GetItemsOnHex(override_hex).empty());
    }

    SECTION("ScriptApiPlacesAndRotates")
    {
        auto proto {Common_Game_GetProtoItem(server, geometry_pid)};

        auto created {Server_Map_AddItem(map, origin, mdir(60), geometry_pid)};
        CHECK(created->GetDir() == mdir(60));
        CHECK_FALSE(map->IsHexMovable(south_east));
        CHECK(map->IsHexMovable(east));

        auto rotated {Server_Game_MoveItem(server, created, map, origin, mdir(0))};
        REQUIRE(rotated);
        CHECK(rotated->GetDir() == mdir(0));
        CHECK_FALSE(map->IsHexMovable(east));
        CHECK(map->IsHexMovable(south_east));

        // The legacy overload keeps the current direction
        auto kept {Server_Game_MoveItem(server, rotated, map, mpos {30, 30})};
        REQUIRE(kept);
        CHECK(kept->GetDir() == mdir(0));
        CHECK(kept->GetHex() == mpos {30, 30});

        auto from_proto {Server_Map_AddItem(map, origin, mdir(60), proto)};
        CHECK(from_proto->GetDir() == mdir(60));
        CHECK_FALSE(map->IsHexMovable(south_east));

        map->RemoveItem(from_proto->GetId());
        map->RemoveItem(kept->GetId());
    }
}

TEST_CASE("ServerGameDistanceToFootprint")
{
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};
    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    hstring geometry_pid {server->Hashes.to_hashed_string("TestGeometryItem")};
    hstring critter_pid {server->Hashes.to_hashed_string("TestCritter")};
    hstring geometry_map_pid {server->Hashes.to_hashed_string("GeometryMap")};
    hstring location_pid {server->Hashes.to_hashed_string("TestLocation")};

    auto location {server->MapMngr.CreateLocation(location_pid, vector<hstring> {server->Hashes.to_hashed_string("TestMap"), geometry_map_pid})};
    REQUIRE(location->GetMaps().size() == 2);
    ptr<Map> map {location->GetMaps().front()};
    ptr<Map> static_instance {location->GetMaps().back()};
    msize map_size {map->GetSize()};

    auto neighbor {[map_size](mpos hex, hdir dir) -> mpos {
        REQUIRE(GeometryHelper::MoveHexByDir(hex, mdir(dir), map_size));
        return hex;
    }};

    // The footprint of TestGeometryItem at Dir 0 is the origin and its East neighbour, at Dir 60 the origin and its SouthEast neighbour
    mpos origin {20, 20};
    mpos east {neighbor(origin, hdir::East)};
    mpos south_east {neighbor(origin, hdir::SouthEast)};
    mpos beyond_east {neighbor(east, hdir::East)};
    mpos two_beyond_east {neighbor(beyond_east, hdir::East)};

    SECTION("CritterMeasuresFromTheFarEnd")
    {
        auto item {server->ItemMngr.CreateItemOnHex(map, origin, mdir(0), geometry_pid, nullptr)};
        auto cr {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, beyond_east, mdir {0})};

        CHECK(GeometryHelper::GetDistance(beyond_east, origin) == 2);
        CHECK(Server_Game_GetDistance(server, cr, item) == 1);
        CHECK(Server_Game_GetDistance(server, item, cr) == 1);

        // Multihex still shrinks the distance, but never below zero
        cr->SetMultihex(1);
        CHECK(Server_Game_GetDistance(server, cr, item) == 0);
        CHECK(Server_Game_GetDistance(server, item, cr) == 0);
        cr->SetMultihex(2);
        CHECK(Server_Game_GetDistance(server, cr, item) == 0);
        CHECK(Server_Game_GetDistance(server, item, cr) == 0);

        map->RemoveItem(item->GetId());
    }

    SECTION("MultihexSubtractsFromTheFootprintDistance")
    {
        auto item {server->ItemMngr.CreateItemOnHex(map, origin, mdir(0), geometry_pid, nullptr)};
        auto cr {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, two_beyond_east, mdir {0})};

        CHECK(Server_Game_GetDistance(server, cr, item) == 2);
        CHECK(Server_Game_GetDistance(server, item, cr) == 2);

        cr->SetMultihex(1);
        CHECK(Server_Game_GetDistance(server, cr, item) == 1);
        CHECK(Server_Game_GetDistance(server, item, cr) == 1);

        map->RemoveItem(item->GetId());
    }

    SECTION("ItemPairTakesTheMinimumOverBothFootprints")
    {
        mpos far_origin {neighbor(beyond_east, hdir::East)};
        auto item1 {server->ItemMngr.CreateItemOnHex(map, origin, mdir(0), geometry_pid, nullptr)};
        auto item2 {server->ItemMngr.CreateItemOnHex(map, far_origin, mdir(0), geometry_pid, nullptr)};

        vector<mpos> hexes1 {origin, east};
        vector<mpos> hexes2 {far_origin, neighbor(far_origin, hdir::East)};
        int32_t expected {GeometryHelper::GetDistance(origin, far_origin)};

        for (mpos hex1 : hexes1) {
            for (mpos hex2 : hexes2) {
                expected = std::min(expected, GeometryHelper::GetDistance(hex1, hex2));
            }
        }

        CHECK(expected == GeometryHelper::GetDistance(east, far_origin));
        CHECK(expected < GeometryHelper::GetDistance(origin, far_origin));
        CHECK(Server_Game_GetDistance(server, item1, item2) == expected);
        CHECK(Server_Game_GetDistance(server, item2, item1) == expected);
        CHECK(Server_Game_GetDistance(server, item1, item1) == 0);

        map->RemoveItem(item1->GetId());
        map->RemoveItem(item2->GetId());
    }

    SECTION("ItemToHexMeasuresFromTheNearestFootprintHex")
    {
        auto item {server->ItemMngr.CreateItemOnHex(map, origin, mdir(0), geometry_pid, nullptr)};

        CHECK(Server_Game_GetDistance(server, item, east) == 0);
        CHECK(Server_Game_GetDistance(server, east, item) == 0);
        CHECK(Server_Game_GetDistance(server, item, origin) == 0);
        CHECK(Server_Game_GetDistance(server, item, beyond_east) == 1);
        CHECK(Server_Game_GetDistance(server, beyond_east, item) == 1);
        CHECK(Server_Game_GetDistance(server, item, two_beyond_east) == 2);

        // The footprint follows Dir
        item->SetDir(mdir(60));
        map->RefreshItemFootprint(item);
        CHECK(Server_Game_GetDistance(server, item, south_east) == 0);
        CHECK(Server_Game_GetDistance(server, item, east) == 1);

        map->RemoveItem(item->GetId());
    }

    SECTION("StaticItemMeasuresFromTheFarEnd")
    {
        auto static_item {static_instance->GetStaticItem(ident_t {41})};
        REQUIRE(static_item);

        mpos beyond_south_east {neighbor(south_east, hdir::SouthEast)};
        auto cr {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, static_instance, beyond_south_east, mdir {0})};

        CHECK(GeometryHelper::GetDistance(beyond_south_east, origin) == 2);
        CHECK(Server_Game_GetDistance(server, cr, static_item.as_ptr()) == 1);
        CHECK(Server_Game_GetDistance(server, static_item.as_ptr(), cr) == 1);

        cr->SetMultihex(1);
        CHECK(Server_Game_GetDistance(server, cr, static_item.as_ptr()) == 0);
        CHECK(Server_Game_GetDistance(server, static_item.as_ptr(), cr) == 0);

        // A critter on another map cannot be measured against this static item
        auto other_cr {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, beyond_south_east, mdir {0})};
        CHECK_THROWS_AS(Server_Game_GetDistance(server, other_cr, static_item.as_ptr()), ScriptException);
        CHECK_THROWS_AS(Server_Game_GetDistance(server, static_item.as_ptr(), other_cr), ScriptException);
    }
}

TEST_CASE("ServerGameContactHexes")
{
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};
    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    hstring geometry_pid {server->Hashes.to_hashed_string("TestGeometryItem")};
    hstring critter_pid {server->Hashes.to_hashed_string("TestCritter")};
    hstring geometry_map_pid {server->Hashes.to_hashed_string("GeometryMap")};
    hstring location_pid {server->Hashes.to_hashed_string("TestLocation")};

    auto location {server->MapMngr.CreateLocation(location_pid, vector<hstring> {server->Hashes.to_hashed_string("TestMap"), geometry_map_pid})};
    REQUIRE(location->GetMaps().size() == 2);
    ptr<Map> map {location->GetMaps().front()};
    ptr<Map> static_instance {location->GetMaps().back()};
    msize map_size {map->GetSize()};

    auto neighbor {[map_size](mpos hex, hdir dir) -> mpos {
        REQUIRE(GeometryHelper::MoveHexByDir(hex, mdir(dir), map_size));
        return hex;
    }};

    auto walk {[&neighbor](mpos hex, hdir dir, int32_t count) -> mpos {
        for (int32_t i {0}; i < count; i++) {
            hex = neighbor(hex, dir);
        }

        return hex;
    }};

    // Hexes of a body with the given radius around its center
    auto body_hexes {[](mpos center, int32_t radius) -> vector<mpos> {
        vector<mpos> hexes {};

        for (int32_t y {-radius - 1}; y <= radius + 1; y++) {
            for (int32_t x {-radius - 1}; x <= radius + 1; x++) {
                mpos hex {numeric_cast<mcoord_t>(center.x + x), numeric_cast<mcoord_t>(center.y + y)};

                if (GeometryHelper::GetDistance(center, hex) <= radius) {
                    hexes.emplace_back(hex);
                }
            }
        }

        return hexes;
    }};

    // The hexes are taken by reference because the call writing them is evaluated among the arguments
    // The value equals the distance, the hexes belong to their entities and span exactly that distance
    auto check_contacts {[](int32_t value, int32_t distance, const mpos& hex1, const mpos& hex2, const vector<mpos>& set1, const vector<mpos>& set2) {
        CHECK(value == distance);
        CHECK(std::ranges::find(set1, hex1) != set1.end());
        CHECK(std::ranges::find(set2, hex2) != set2.end());
        CHECK(GeometryHelper::GetDistance(hex1, hex2) == value);

        if (value == 0) {
            CHECK(hex1 == hex2);
        }
    }};

    // The footprint of TestGeometryItem at Dir 0 is the origin and its East neighbour
    mpos origin {20, 20};
    mpos east {neighbor(origin, hdir::East)};
    mpos beyond_east {neighbor(east, hdir::East)};
    mpos two_beyond_east {neighbor(beyond_east, hdir::East)};
    vector<mpos> footprint {origin, east};

    SECTION("CritterNearTheFarEndOfAnItem")
    {
        auto item {server->ItemMngr.CreateItemOnHex(map, origin, mdir(0), geometry_pid, nullptr)};
        auto cr {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, beyond_east, mdir {0})};

        for (int32_t multihex : {0, 1, 2}) {
            cr->SetMultihex(multihex);
            vector<mpos> body {body_hexes(beyond_east, multihex)};
            int32_t distance {Server_Game_GetDistance(server, cr, item)};
            mpos cr_hex {};
            mpos item_hex {};

            CHECK(distance == std::max(0, 1 - multihex));
            check_contacts(Server_Game_GetContactHexes(server, cr, item, cr_hex, item_hex), distance, cr_hex, item_hex, body, footprint);

            if (multihex == 0) {
                CHECK(cr_hex == beyond_east);
                CHECK(item_hex == east);
            }

            check_contacts(Server_Game_GetContactHexes(server, item, cr, item_hex, cr_hex), distance, item_hex, cr_hex, footprint, body);
        }

        map->RemoveItem(item->GetId());
    }

    SECTION("ItemPairSeparatedAndOverlapping")
    {
        mpos far_origin {neighbor(beyond_east, hdir::East)};
        vector<mpos> far_footprint {far_origin, neighbor(far_origin, hdir::East)};
        auto item1 {server->ItemMngr.CreateItemOnHex(map, origin, mdir(0), geometry_pid, nullptr)};
        auto item2 {server->ItemMngr.CreateItemOnHex(map, far_origin, mdir(0), geometry_pid, nullptr)};
        mpos hex1 {};
        mpos hex2 {};

        check_contacts(Server_Game_GetContactHexes(server, item1, item2, hex1, hex2), Server_Game_GetDistance(server, item1, item2), hex1, hex2, footprint, far_footprint);
        CHECK(hex1 == east);
        CHECK(hex2 == far_origin);

        check_contacts(Server_Game_GetContactHexes(server, item2, item1, hex2, hex1), Server_Game_GetDistance(server, item2, item1), hex2, hex1, far_footprint, footprint);

        // The same item overlaps itself on its first footprint hex
        check_contacts(Server_Game_GetContactHexes(server, item1, item1, hex1, hex2), 0, hex1, hex2, footprint, footprint);
        CHECK(hex1 == origin);

        map->RemoveItem(item1->GetId());
        map->RemoveItem(item2->GetId());

        // An item shifted by one hex shares the East hex with the first one
        auto base {server->ItemMngr.CreateItemOnHex(map, origin, mdir(0), geometry_pid, nullptr)};
        auto shifted {server->ItemMngr.CreateItemOnHex(map, east, mdir(0), geometry_pid, nullptr)};
        vector<mpos> shifted_footprint {east, beyond_east};

        check_contacts(Server_Game_GetContactHexes(server, base, shifted, hex1, hex2), 0, hex1, hex2, footprint, shifted_footprint);
        CHECK(hex1 == east);

        map->RemoveItem(base->GetId());
        map->RemoveItem(shifted->GetId());
    }

    SECTION("CritterPairSeparatedAndOverlapping")
    {
        mpos start {30, 30};
        auto cr1 {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, start, mdir {0})};
        cr1->SetMultihex(1);

        for (int32_t gap : {5, 4, 3, 2}) {
            mpos other {walk(start, hdir::East, gap)};
            auto cr2 {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, other, mdir {0})};
            cr2->SetMultihex(1);
            mpos hex1 {};
            mpos hex2 {};

            check_contacts(Server_Game_GetContactHexes(server, cr1, cr2, hex1, hex2), Server_Game_GetDistance(server, cr1, cr2), hex1, hex2, body_hexes(start, 1), body_hexes(other, 1));
            CHECK(Server_Game_GetDistance(server, cr1, cr2) == std::max(0, gap - 2));

            check_contacts(Server_Game_GetContactHexes(server, cr2, cr1, hex2, hex1), Server_Game_GetDistance(server, cr2, cr1), hex2, hex1, body_hexes(other, 1), body_hexes(start, 1));

            // The field registration of a body is made at placement, so the radius returns to its placed value before removal
            cr2->SetMultihex(0);
            server->CrMngr.DestroyCritter(cr2);
        }

        // Different radii
        mpos far_hex {walk(start, hdir::East, 6)};
        auto cr3 {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, far_hex, mdir {0})};
        cr3->SetMultihex(2);
        mpos hex1 {};
        mpos hex2 {};

        check_contacts(Server_Game_GetContactHexes(server, cr1, cr3, hex1, hex2), Server_Game_GetDistance(server, cr1, cr3), hex1, hex2, body_hexes(start, 1), body_hexes(far_hex, 2));
        CHECK(Server_Game_GetDistance(server, cr1, cr3) == 3);

        cr3->SetMultihex(0);
        cr1->SetMultihex(0);
        server->CrMngr.DestroyCritter(cr3);
        server->CrMngr.DestroyCritter(cr1);
    }

    SECTION("NegativeMultihexKeepsTheDistanceArithmetic")
    {
        mpos cr_hex {30, 30};
        auto item {server->ItemMngr.CreateItemOnHex(map, origin, mdir(0), geometry_pid, nullptr)};
        auto cr {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, cr_hex, mdir {0})};
        auto other {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, walk(cr_hex, hdir::East, 4), mdir {0})};
        mpos target {walk(cr_hex, hdir::East, 4)};
        cr->SetMultihex(-1);
        mpos hex1 {};
        mpos hex2 {};

        // The old arithmetic subtracts the radius, so a negative radius lengthens the distance
        int32_t center_dist {GeometryHelper::GetDistance(cr_hex, target)};
        CHECK(Server_Game_GetDistance(server, cr, target) == center_dist + 1);
        CHECK(Server_Game_GetDistance(server, target, cr) == center_dist + 1);
        CHECK(Server_Game_GetDistance(server, cr, other) == center_dist + 1);
        CHECK(Server_Game_GetDistance(server, cr, item) == GeometryHelper::GetDistanceToHexes(cr_hex, footprint) + 1);

        // The contact hex of a body with a negative radius is its centre
        CHECK(Server_Game_GetContactHexes(server, cr, target, hex1, hex2) == center_dist + 1);
        CHECK(hex1 == cr_hex);
        CHECK(hex2 == target);
        CHECK(Server_Game_GetContactHexes(server, cr, other, hex1, hex2) == center_dist + 1);
        CHECK(hex1 == cr_hex);
        CHECK(hex2 == target);
        CHECK(Server_Game_GetContactHexes(server, cr, item, hex1, hex2) == GeometryHelper::GetDistanceToHexes(cr_hex, footprint) + 1);
        CHECK(hex1 == cr_hex);

        map->RemoveItem(item->GetId());
    }

    SECTION("EntityToHex")
    {
        mpos cr_hex {30, 30};
        auto item {server->ItemMngr.CreateItemOnHex(map, origin, mdir(0), geometry_pid, nullptr)};
        auto cr {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, cr_hex, mdir {0})};
        mpos target {walk(cr_hex, hdir::East, 4)};
        mpos hex1 {};
        mpos hex2 {};

        for (int32_t multihex : {0, 1, 2}) {
            cr->SetMultihex(multihex);
            vector<mpos> body {body_hexes(cr_hex, multihex)};

            check_contacts(Server_Game_GetContactHexes(server, cr, target, hex1, hex2), Server_Game_GetDistance(server, cr, target), hex1, hex2, body, vector<mpos> {target});
            check_contacts(Server_Game_GetContactHexes(server, target, cr, hex2, hex1), Server_Game_GetDistance(server, target, cr), hex2, hex1, vector<mpos> {target}, body);
            CHECK(Server_Game_GetDistance(server, cr, target) == 4 - multihex);
        }

        // A hex inside the body is reached at distance zero
        check_contacts(Server_Game_GetContactHexes(server, cr, cr_hex, hex1, hex2), 0, hex1, hex2, body_hexes(cr_hex, 2), vector<mpos> {cr_hex});

        for (mpos hex : {origin, east, beyond_east, two_beyond_east}) {
            check_contacts(Server_Game_GetContactHexes(server, item, hex, hex1, hex2), Server_Game_GetDistance(server, item, hex), hex1, hex2, footprint, vector<mpos> {hex});
            check_contacts(Server_Game_GetContactHexes(server, hex, item, hex2, hex1), Server_Game_GetDistance(server, hex, item), hex2, hex1, vector<mpos> {hex}, footprint);
        }

        Server_Game_GetContactHexes(server, item, two_beyond_east, hex1, hex2);
        CHECK(hex1 == east);

        // The distance accepts a hex outside the map, only the contact query refuses it
        mpos outside {numeric_cast<mcoord_t>(map_size.width + 2), numeric_cast<mcoord_t>(cr_hex.y)};

        for (int32_t multihex : {0, 2}) {
            cr->SetMultihex(multihex);
            CHECK(Server_Game_GetDistance(server, cr, outside) == std::max(0, GeometryHelper::GetDistance(cr_hex, outside) - multihex));
            CHECK(Server_Game_GetDistance(server, outside, cr) == Server_Game_GetDistance(server, cr, outside));
        }

        CHECK(Server_Game_GetDistance(server, item, outside) == GeometryHelper::GetDistanceToHexes(outside, footprint));
        CHECK(Server_Game_GetDistance(server, outside, item) == Server_Game_GetDistance(server, item, outside));
        CHECK_THROWS_AS(Server_Game_GetContactHexes(server, cr, outside, hex1, hex2), ScriptException);
        CHECK_THROWS_AS(Server_Game_GetContactHexes(server, outside, cr, hex1, hex2), ScriptException);
        CHECK_THROWS_AS(Server_Game_GetContactHexes(server, item, outside, hex1, hex2), ScriptException);
        CHECK_THROWS_AS(Server_Game_GetContactHexes(server, outside, item, hex1, hex2), ScriptException);

        map->RemoveItem(item->GetId());
    }

    SECTION("StaticItemAndDifferentMaps")
    {
        auto static_item {static_instance->GetStaticItem(ident_t {41})};
        REQUIRE(static_item);
        vector<mpos> static_footprint {static_item->GetFootprintHexes()};

        mpos beyond_south_east {neighbor(neighbor(origin, hdir::SouthEast), hdir::SouthEast)};
        auto cr {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, static_instance, beyond_south_east, mdir {0})};

        for (int32_t multihex : {0, 1}) {
            cr->SetMultihex(multihex);
            vector<mpos> body {body_hexes(beyond_south_east, multihex)};
            int32_t distance {Server_Game_GetDistance(server, cr, static_item.as_ptr())};
            mpos cr_hex {};
            mpos item_hex {};

            check_contacts(Server_Game_GetContactHexes(server, cr, static_item.as_ptr(), cr_hex, item_hex), distance, cr_hex, item_hex, body, static_footprint);
            check_contacts(Server_Game_GetContactHexes(server, static_item.as_ptr(), cr, item_hex, cr_hex), distance, item_hex, cr_hex, static_footprint, body);
        }

        // A critter on another map cannot be measured against this static item or critter
        auto other_cr {server->CrMngr.CreateCritterOnMap(critter_pid, nullptr, map, beyond_south_east, mdir {0})};
        mpos hex1 {};
        mpos hex2 {};

        CHECK_THROWS_AS(Server_Game_GetContactHexes(server, other_cr, static_item.as_ptr(), hex1, hex2), ScriptException);
        CHECK_THROWS_AS(Server_Game_GetContactHexes(server, static_item.as_ptr(), other_cr, hex1, hex2), ScriptException);
        CHECK_THROWS_AS(Server_Game_GetContactHexes(server, cr, other_cr, hex1, hex2), ScriptException);
    }
}

TEST_CASE("ServerItemGetFootprintHexesOfProtoMapStaticItem")
{
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};
    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    // No map of this prototype is instantiated: the items come from the baked content alone
    auto map_proto {server->GetProtoMap(server->Hashes.to_hashed_string("GeometryMap"))};
    REQUIRE(map_proto);

    ptr<ProtoMap> script_proto {make_ptr(const_cast<ProtoMap*>(std::addressof(*map_proto)))};
    vector<ptr<StaticItem>> static_items {Server_Game_GetStaticItemsForProtoMap(server, script_proto)};
    REQUIRE(static_items.size() == 1);

    ptr<StaticItem> static_item {static_items.front()};
    msize map_size {map_proto->GetSize()};
    mpos origin {20, 20};
    mpos south_east {origin};
    REQUIRE(GeometryHelper::MoveHexByDir(south_east, mdir(hdir::SouthEast), map_size));

    CHECK(static_item->GetHex() == origin);
    CHECK(Server_Item_GetFootprintHexes(static_item) == vector<mpos> {origin, south_east});
}

TEST_CASE("ServerMapGetItemFootprintHexes")
{
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};
    string startup_error {ServerMapOperationsTests::WaitForStart(server.get())};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    hstring geometry_pid {server->Hashes.to_hashed_string("TestGeometryItem")};
    hstring geometry_map_pid {server->Hashes.to_hashed_string("GeometryMap")};
    hstring location_pid {server->Hashes.to_hashed_string("TestLocation")};

    auto location {server->MapMngr.CreateLocation(location_pid, vector<hstring> {server->Hashes.to_hashed_string("TestMap"), geometry_map_pid})};
    REQUIRE(location->GetMaps().size() == 2);
    ptr<Map> map {location->GetMaps().front()};
    ptr<Map> static_instance {location->GetMaps().back()};
    msize map_size {map->GetSize()};

    auto neighbor {[map_size](mpos hex, hdir dir) -> mpos {
        REQUIRE(GeometryHelper::MoveHexByDir(hex, mdir(dir), map_size));
        return hex;
    }};

    mpos origin {20, 20};
    mpos east {neighbor(origin, hdir::East)};
    mpos south_east {neighbor(origin, hdir::SouthEast)};
    auto proto {Common_Game_GetProtoItem(server, geometry_pid)};

    SECTION("FuturePlacementFollowsTheGivenDir")
    {
        CHECK(Server_Map_GetItemFootprintHexes(map, proto, origin, mdir(60)) == vector<mpos> {origin, south_east});
        CHECK(Server_Map_GetItemFootprintHexes(map, proto, origin, mdir(0)) == vector<mpos> {origin, east});
        CHECK(map->IsHexMovable(south_east));
        CHECK_THROWS_AS(Server_Map_GetItemFootprintHexes(map, proto, mpos {numeric_cast<mcoord_t>(map_size.width), 0}, mdir(0)), ScriptException);
    }

    SECTION("PlacedItemReportsItsFootprint")
    {
        auto item {server->ItemMngr.CreateItemOnHex(map, origin, mdir(60), geometry_pid, nullptr)};
        CHECK(Server_Item_GetFootprintHexes(item) == vector<mpos> {origin, south_east});

        item->SetDir(mdir(0));
        map->RefreshItemFootprint(item);
        CHECK(Server_Item_GetFootprintHexes(item) == vector<mpos> {origin, east});

        map->RemoveItem(item->GetId());

        auto detached {server->ItemMngr.CreateItem(geometry_pid, nullptr)};
        CHECK_THROWS_AS(Server_Item_GetFootprintHexes(detached), ScriptException);
    }

    SECTION("StaticItemReportsItsFootprint")
    {
        auto static_item {static_instance->GetStaticItem(ident_t {41})};
        REQUIRE(static_item);
        CHECK(Server_Map_GetStaticItemFootprintHexes(static_instance, static_item) == vector<mpos> {origin, south_east});
        CHECK_THROWS_AS(Server_Map_GetStaticItemFootprintHexes(map, static_item), ScriptException);
    }

    SECTION("SpriteAnglesAndResolution")
    {
        hstring bench {server->Hashes.to_hashed_string("Test/Bench.fofrm")};
        hstring no_geometry {server->Hashes.to_hashed_string("Test/NoGeometry.fofrm")};

        CHECK(Common_Game_GetSpriteAngles(server, bench) == vector<int16_t> {0, 60});
        CHECK(Common_Game_ResolveSpriteAngle(server, bench, mdir(50)) == mdir(60));
        CHECK(Common_Game_ResolveSpriteAngle(server, bench, mdir(20)) == mdir(0));

        CHECK(Common_Game_GetSpriteAngles(server, no_geometry).empty());
        CHECK(Common_Game_ResolveSpriteAngle(server, no_geometry, mdir(50)) == mdir(50));
    }
}

FO_END_NAMESPACE
