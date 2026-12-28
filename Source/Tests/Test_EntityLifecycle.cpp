// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "DataSource.h"
#include "MapScene.h"
#include "Movement.h"
#include "PropertiesSerializer.h"
#include "ResourceDefaults.h"
#include "Test_EntityLifecycleHelpers.h"

FO_BEGIN_NAMESPACE

using namespace EntityLifecycleTests;

// Same declaration shape as the other script exports driven directly from native tests
bool Server_Critter_MapTransfersLocked(ptr<Critter> self);
void Server_Critter_TransferToOffMapGroup(ptr<Critter> self, ptr<Critter> groupCr);
void Server_Critter_LeaveOffMapGroup(ptr<Critter> self);
void Server_Critter_ReleaseExplicitPersistence(ptr<Critter> self, ptr<Map> map);
map<string, string> Server_Game_DbGetRecord(ptr<ServerEngine> server, hstring collectionName, ident_t id);

// The starter enumerates baked maps before OnStart on every backend. Leave all files to the real test source
class MapSceneTransferStartup final : public DataSource
{
public:
    explicit MapSceneTransferStartup(function<void()> install) :
        _install {std::move(install)}
    {
    }

    [[nodiscard]] auto IsDiskDir() const -> bool override { return false; }
    [[nodiscard]] auto GetPackName() const -> string_view override { return "MapSceneTransferStartup"; }
    [[nodiscard]] auto IsFileExists(string_view) const -> bool override { return false; }
    [[nodiscard]] auto GetFileInfo(string_view, size_t&, uint64_t&) const -> bool override { return false; }
    [[nodiscard]] auto OpenFile(string_view, size_t&, uint64_t&) const -> unique_del_nptr<const uint8_t> override { return nullptr; }
    [[nodiscard]] auto GetFileNames(string_view, bool, string_view ext) const -> vector<string> override
    {
        if (ext == ResourceExtensions::FomapBinServer) {
            std::call_once(_installed, _install);
        }

        return {};
    }

private:
    function<void()> _install;
    mutable std::once_flag _installed {};
};

TEST_CASE("MapSceneRestrictsPlaybackToFullVisibilityAndOnlinePlayers")
{
    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    string startup_error {EntityLifecycleTests::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};
    auto player {EntityLifecycleTests::CreateLoggedPlayer(server, "ReplayViewer")};
    auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
    ptr<Map> map {loc->GetMaps().front()};
    auto cr {server->CreateCritter(fn("TestCritter"), true)};
    server->MapMngr.TransferToMap(cr, map, mpos {20, 20}, mdir {}, std::nullopt);

    MapSceneOptions options {};
    options.AllowViewCritter = [](ptr<const Critter>) { return true; };
    options.AllowViewItem = [](ptr<const Item>) { return true; };
    MapSceneFrame offline {CaptureMapScene(map, options)};
    REQUIRE(offline.HasView);
    REQUIRE(offline.Critters.size() == 1);
    CHECK(offline.Critters.front().Blocked);
    CHECK(offline.Eyes.empty());

    server->SwitchPlayerCritter(player, cr);
    auto target {server->CrMngr.CreateCritterOnMap(fn("TestCritter"), nullptr, map, mpos {23, 20}, mdir {})};
    auto item {server->ItemMngr.CreateItemOnHex(map, mpos {21, 21}, mdir {}, fn("TestItem"), nullptr)};
    if (!target->AddVisibleCritter(cr, CritterVisibilityMode::Full)) {
        cr->SetVisibleCritterMode(target->GetId(), CritterVisibilityMode::Full);
    }

    REQUIRE(cr->IsSeeCritter(target->GetId()));
    (void)cr->AddVisibleItem(item->GetId());
    MapSceneFrame visible {CaptureMapScene(map, options)};
    REQUIRE(visible.Eyes.size() == 1);
    CHECK(visible.Eyes.front().Id == cr->GetId());
    CHECK(visible.Eyes.front().Critters.size() == 2);
    REQUIRE(visible.Eyes.front().Items.size() == 1);
    CHECK(visible.Eyes.front().Items.front() == item->GetId());

    cr->SetVisibleCritterMode(target->GetId(), static_cast<CritterVisibilityMode>(2));
    REQUIRE(cr->RemoveVisibleItem(item->GetId()));
    MapSceneFrame partial {CaptureMapScene(map, options)};
    REQUIRE(partial.Eyes.size() == 1);
    REQUIRE(partial.Eyes.front().Critters.size() == 1);
    CHECK(partial.Eyes.front().Critters.front() == cr->GetId());
    CHECK(partial.Eyes.front().Items.empty());

    cr->SetVisibleCritterMode(target->GetId(), CritterVisibilityMode::Full);
    REQUIRE(cr->AddVisibleItem(item->GetId()));
    options.AllowViewCritter = [id = target->GetId()](ptr<const Critter> actor) { return actor->GetId() != id; };
    options.AllowViewItem = [](ptr<const Item>) { return false; };
    MapSceneFrame private_target {CaptureMapScene(map, options)};
    REQUIRE(private_target.Eyes.size() == 1);
    CHECK(private_target.Eyes.front().Critters.size() == 1);
    CHECK(private_target.Eyes.front().Items.empty());
    CHECK(visible.Eyes.front().Critters.size() == 2);

    options.AllowViewCritter = [](ptr<const Critter>) { return false; };
    CHECK(CaptureMapScene(map, options).Eyes.empty());
    options.AllowViewCritter = [](ptr<const Critter>) { return true; };
    server->SwitchPlayerCritter(player, nullptr);
    CHECK(CaptureMapScene(map, options).Eyes.empty());
    cr->UnmarkIsForPlayer();
    server->CrMngr.DestroyCritter(cr);
    server->MapMngr.DestroyLocation(loc);
}

TEST_CASE("MapSceneDistinguishesNonPlayerActorsFromOfflineCharacters")
{
    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    string startup_error {EntityLifecycleTests::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};
    auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
    ptr<Map> map {loc->GetMaps().front()};
    auto actor {server->CreateCritter(fn("TestCritter"), true)};
    auto viewer {server->CreateCritter(fn("TestCritter"), true)};
    server->MapMngr.TransferToMap(actor, map, mpos {20, 20}, mdir {}, std::nullopt);
    server->MapMngr.TransferToMap(viewer, map, mpos {23, 20}, mdir {}, std::nullopt);
    REQUIRE(actor->GetIsPlayerOffline());
    REQUIRE_FALSE(actor->HasPlayer());

    // The same stored progress supplies a direction only for a player character
    actor->SetMoving(safe_alloc::make_refcounted<MovingContext>(map->GetSize(), uint16_t {100}, vector<mdir> {hdir::East, hdir::SouthEast}, vector<uint16_t> {1, 2}, nanotime {}, timespan::zero, actor->GetHex(), ipos16 {}, ipos16 {}));
    auto moving {actor->GetMoving()};
    REQUIRE(moving);

    timespan elapsed {std::chrono::milliseconds {50}};
    moving->UpdateCurrentTime(nanotime {elapsed});
    actor->SetHexOffset(moving->EvaluateProgress().HexOffset);

    MapSceneOptions options {};
    options.AllowViewCritter = [](ptr<const Critter>) { return true; };
    options.AllowViewItem = [](ptr<const Item>) { return true; };

    MapSceneFrame initial {CaptureMapScene(map, options)};
    REQUIRE(initial.Critters.size() == 2);
    REQUIRE(initial.Critters.front().Id == actor->GetId());
    CHECK(initial.Critters.front().ControlledByPlayer);
    CHECK(initial.Critters.front().Blocked);
    CHECK(initial.Critters.front().MoveDir.has_value());

    options.IsNonPlayerActor = [id = actor->GetId()](ptr<const Critter> cr) { return cr->GetId() == id; };
    MapSceneFrame classified {CaptureMapScene(map, options)};
    REQUIRE(classified.Critters.size() == 2);
    CHECK_FALSE(classified.Critters.front().ControlledByPlayer);
    CHECK_FALSE(classified.Critters.front().Blocked);
    CHECK_FALSE(classified.Critters.front().MoveDir.has_value());
    CHECK(classified.Critters.back().ControlledByPlayer);
    CHECK(classified.Critters.back().Blocked);
    CHECK(classified.Eyes.empty());
    CHECK(actor->GetControlledByPlayer());
    CHECK(actor->GetIsPlayerOffline());

    actor->StopMoving(MovingState::Stopped);
    auto player {EntityLifecycleTests::CreateLoggedPlayer(server, "ActorViewer")};
    server->SwitchPlayerCritter(player, viewer);

    if (!actor->AddVisibleCritter(viewer, CritterVisibilityMode::Full)) {
        viewer->SetVisibleCritterMode(actor->GetId(), CritterVisibilityMode::Full);
    }

    // Even an overbroad predicate cannot reclassify the connected observer
    options.IsNonPlayerActor = [](ptr<const Critter>) { return true; };
    MapSceneFrame visible {CaptureMapScene(map, options)};
    REQUIRE(visible.Eyes.size() == 1);
    CHECK(visible.Eyes.front().Id == viewer->GetId());
    CHECK(visible.Eyes.front().Critters.size() == 2);

    actor->SetHideSprite(true);
    MapSceneFrame hidden {CaptureMapScene(map, options)};
    REQUIRE(hidden.Critters.size() == 2);
    CHECK(hidden.Critters.front().Blocked);
    REQUIRE(hidden.Eyes.size() == 1);
    CHECK(hidden.Eyes.front().Critters.size() == 1);

    actor->SetHideSprite(false);
    options.AllowViewCritter = [id = actor->GetId()](ptr<const Critter> cr) { return cr->GetId() != id; };
    MapSceneFrame denied {CaptureMapScene(map, options)};
    REQUIRE(denied.Critters.size() == 2);
    CHECK(denied.Critters.front().Blocked);
    REQUIRE(denied.Eyes.size() == 1);
    CHECK(denied.Eyes.front().Critters.size() == 1);
}

TEST_CASE("MapSceneRequiresTheWholeSeatingGroupBeforeRecordingAnySeat")
{
    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    string startup_error {EntityLifecycleTests::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};
    auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
    ptr<Map> map {loc->GetMaps().front()};
    auto make_actor {[&](mpos hex) {
        auto cr {server->CreateCritter(fn("TestCritter"), true)};
        server->MapMngr.TransferToMap(cr, map, hex, mdir {}, std::nullopt);
        return cr;
    }};

    auto passenger {make_actor(mpos {20, 20})};
    auto carrier {make_actor(mpos {23, 20})};
    auto driver {make_actor(mpos {26, 20})};
    auto first {EntityLifecycleTests::CreateLoggedPlayer(server, "SeatDriver")};
    auto second {EntityLifecycleTests::CreateLoggedPlayer(server, "SeatPassenger")};
    server->SwitchPlayerCritter(first, driver);
    server->SwitchPlayerCritter(second, passenger);
    passenger->AttachToCritter(carrier);
    driver->AttachToCritter(carrier);

    MapSceneOptions options {};
    options.IsNonPlayerActor = [id = carrier->GetId()](ptr<const Critter> cr) { return cr->GetId() == id; };
    options.AllowViewCritter = [](ptr<const Critter>) { return true; };
    options.AllowViewItem = [](ptr<const Item>) { return true; };
    MapSceneFrame previous {CaptureMapScene(map, options)};
    CHECK(previous.Seating.empty());
    CHECK(previous.UnresolvedSeating.empty());

    // Neither the map order nor the attachment order is the seat order
    optional<uint8_t> front {uint8_t {0}};
    optional<uint8_t> rear {uint8_t {2}};
    options.SelectMountSeat = [id = driver->GetId(), &front, &rear](ptr<const Critter>, ptr<const Critter> rider) { return rider->GetId() == id ? front : rear; };
    MapSceneFrame full {CaptureMapScene(map, options)};
    REQUIRE(full.Seating.size() == 1);
    CHECK(full.Seating.front().Carrier == carrier->GetId());
    REQUIRE(full.Seating.front().Riders.size() == 2);
    CHECK(full.Seating.front().Riders.front().Actor == driver->GetId());
    CHECK(full.Seating.front().Riders.front().Seat == 0);
    CHECK(full.Seating.front().Riders.back().Actor == passenger->GetId());
    CHECK(full.Seating.front().Riders.back().Seat == 2);
    CHECK(full.UnresolvedSeating.empty());
    REQUIRE(full.Eyes.size() == 2);
    CHECK(full.Eyes.front().Id != carrier->GetId());
    CHECK(full.Eyes.back().Id != carrier->GetId());

    vector<MapSceneAttachmentChange> changes {};
    bool invalidated {};
    MapSceneOptions recording {};
    recording.OnAttachmentChange = [&](optional<MapSceneAttachmentChange> change) {
        if (change) {
            changes.emplace_back(*change);
        }
        else {
            invalidated = true;
        }
    };
    MapSceneRecorder observer {std::move(recording), [](MapSceneFrame&&) { return true; }};
    REQUIRE(observer.TracksAttachments());
    nanotime before {nanotime::now()};
    observer.RecordAttachmentChange(passenger, carrier, true);
    REQUIRE(changes.size() == 1);
    CHECK(changes.front().Time >= before);
    CHECK(changes.front().Time <= nanotime::now());
    CHECK(changes.front().FirstMap == map->GetId());
    CHECK(changes.front().SecondMap == map->GetId());
    CHECK(changes.front().First == passenger->GetId());
    CHECK(changes.front().Second == carrier->GetId());
    CHECK_FALSE(invalidated);

    auto expect_closed {[&] {
        MapSceneFrame frame {CaptureMapScene(map, options)};
        CHECK(frame.Seating.empty());
        REQUIRE(frame.UnresolvedSeating.size() == 3);
        CHECK(frame.Eyes.empty());
        CHECK(std::ranges::all_of(frame.Critters, [](const MapSceneCritter& cr) { return cr.Blocked; }));

        for (const auto& cr : frame.Critters) {
            CHECK(std::ranges::count(frame.UnresolvedSeating, cr.Id) == 1);
        }
    }};

    rear.reset();
    expect_closed();
    rear = uint8_t {0};
    expect_closed();
    rear = uint8_t {2};
    front = uint8_t {1};
    expect_closed();
    front = uint8_t {0};

    passenger->SetHideSprite(true);
    expect_closed();
    passenger->SetHideSprite(false);
    options.AllowViewCritter = [id = carrier->GetId()](ptr<const Critter> cr) { return cr->GetId() != id; };
    expect_closed();
    options.AllowViewCritter = [](ptr<const Critter>) { return true; };

    // A transfer can be observed before any rider has reached the destination, or after only one has
    carrier->BeginSceneAttachmentTransfer();
    passenger->BeginSceneAttachmentTransfer();
    driver->BeginSceneAttachmentTransfer();
    passenger->DetachFromCritter(false);
    driver->DetachFromCritter(false);
    expect_closed();

    passenger->BeginSceneAttachmentTransfer();
    passenger->EndSceneAttachmentTransfer();
    expect_closed();

    driver->AttachToCritter(carrier);
    expect_closed();
    passenger->AttachToCritter(carrier);
    driver->EndSceneAttachmentTransfer();
    passenger->EndSceneAttachmentTransfer();
    expect_closed();
    carrier->EndSceneAttachmentTransfer();
    CHECK(CaptureMapScene(map, options).Seating.size() == 1);

    // A one-sided reference must invalidate even the seats still listed by the carrier
    carrier->RemoveAttachedCritter(passenger);
    expect_closed();
    carrier->AddAttachedCritter(passenger);
    CHECK(CaptureMapScene(map, options).Seating.size() == 1);

    passenger->DetachFromCritter();
    carrier->AddAttachedCritter(passenger);
    expect_closed();
    carrier->RemoveAttachedCritter(passenger);

    driver->DetachFromCritter();
    MapSceneFrame dismounted {CaptureMapScene(map, options)};
    CHECK(dismounted.Seating.empty());
    CHECK(dismounted.UnresolvedSeating.empty());
    CHECK(dismounted.Eyes.size() == 2);
    CHECK(full.Seating.front().Riders.size() == 2);

    observer.RecordAttachmentChange(passenger, carrier, false);
    CHECK(invalidated);
    CHECK(changes.size() == 1);

    MapSceneOptions disabled {};
    MapSceneRecorder silent {std::move(disabled), [](MapSceneFrame&&) { return true; }};
    CHECK_FALSE(silent.TracksAttachments());
    silent.RecordAttachmentChange(passenger, carrier, true);
    CHECK(silent.IsActive());
}

TEST_CASE("MapSceneTracksSeatedTransfersThroughArrivalAndInterruptedReturn")
{
    auto settings {EntityLifecycleTests::MakeSettings()};
    auto resources {EntityLifecycleTests::MakeResources()};
    ident_t driver_id {};
    auto view {[&driver_id] {
        MapSceneOptions options {};
        options.AllowViewCritter = [](ptr<const Critter>) { return true; };
        options.AllowViewItem = [](ptr<const Item>) { return true; };
        options.SelectMountSeat = [&driver_id](ptr<const Critter>, ptr<const Critter> rider) -> optional<uint8_t> { return rider->GetId() == driver_id ? uint8_t {0} : uint8_t {2}; };
        return options;
    }};

    vector<MapSceneAttachmentChange> changes {};
    bool invalidated {};
    MapSceneOptions recording {view()};
    recording.IncludeBoundaries = true;
    recording.SupplementAfter = std::chrono::seconds {1};
    recording.OnAttachmentChange = [&](optional<MapSceneAttachmentChange> change) {
        if (change) {
            changes.emplace_back(*change);
        }
        else {
            invalidated = true;
        }
    };

    // Publish the constructed engine before the starter subscribes. Register the recorder inside its startup pause
    std::promise<ptr<ServerEngine>> publication {};
    auto published {publication.get_future()};
    resources.AddCustomSource(safe_alloc::make_unique<MapSceneTransferStartup>([&] {
        auto ready {published.wait_for(std::chrono::seconds {10})};
        FO_VERIFY_AND_THROW(ready == std::future_status::ready, "Server publication timed out");

        auto engine {published.get()};
        engine->OnStart.Subscribe(Entity::EventCallbackData {.Callback = [engine, &recording](FuncCallData&) mutable {
            engine->StartMapSceneCapture(std::chrono::seconds {1}, [](MapSceneFrame&&) { return true; }, std::move(recording));
            return Entity::EventResult::ContinueChain;
        }});
    }));

    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, std::move(resources))};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    publication.set_value(server);

    string startup_error {EntityLifecycleTests::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
    REQUIRE(server->TracksMapSceneAttachments());

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};
    auto origin {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
    auto destination {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
    ptr<Map> from {origin->GetMaps().front()};
    ptr<Map> to {destination->GetMaps().front()};

    auto carrier {server->CrMngr.CreateCritterOnMap(fn("TestCritter"), nullptr, from, mpos {20, 20}, mdir {}).hold_ref()};
    auto driver {server->CreateCritter(fn("TestCritter"), true)};
    auto passenger {server->CreateCritter(fn("TestCritter"), true)};
    driver_id = driver->GetId();
    server->MapMngr.TransferToMap(driver, from, mpos {23, 20}, mdir {}, std::nullopt);
    server->MapMngr.TransferToMap(passenger, from, mpos {26, 20}, mdir {}, std::nullopt);

    auto first {EntityLifecycleTests::CreateLoggedPlayer(server, "TransferDriver")};
    auto second {EntityLifecycleTests::CreateLoggedPlayer(server, "TransferPassenger")};
    server->SwitchPlayerCritter(first, driver);
    server->SwitchPlayerCritter(second, passenger);

    auto context {server->RequireCurrentSyncContext()};
    small_vector<ptr<ServerEntity>, 9> cover {origin, destination, from, to, carrier, driver, passenger, first, second};
    context->SyncEntities(cover);

    nanotime before {nanotime::now()};
    passenger->AttachToCritter(carrier);
    driver->AttachToCritter(carrier);
    REQUIRE(changes.size() == 2);

    struct Arrival
    {
        MapSceneFrame Source {};
        MapSceneFrame Target {};
        size_t Changes {};
    };

    vector<Arrival> arrivals {};
    bool interrupt {};
    MapSceneOptions observation {view()};
    Entity::EventCallbackData entered {};
    entered.SubscriptionPtr = make_ptr(&arrivals).as_uintptr();
    entered.Callback = [&](FuncCallData&) {
        arrivals.emplace_back(Arrival {CaptureMapScene(from, observation), CaptureMapScene(to, observation), changes.size()});

        if (interrupt) {
            server->CrMngr.DestroyCritter(carrier);
        }

        return Entity::EventResult::ContinueChain;
    };
    server->OnMapCritterIn.Subscribe(std::move(entered));
    auto unsubscribe {scope_exit([&]() noexcept { server->OnMapCritterIn.Unsubscribe(make_ptr(&arrivals).as_uintptr()); })};

    server->MapMngr.TransferToMap(carrier, to, mpos {30, 30}, mdir {}, std::nullopt);
    REQUIRE(arrivals.size() == 3);
    REQUIRE(changes.size() == 6);

    auto check_hidden {[](const MapSceneFrame& frame, size_t expected) {
        CHECK(frame.Critters.size() == expected);
        CHECK(frame.UnresolvedSeating.size() == expected);
        CHECK(frame.Seating.empty());
        CHECK(frame.Eyes.empty());
        CHECK(std::ranges::all_of(frame.Critters, [](const MapSceneCritter& cr) { return cr.Blocked; }));
    }};

    for (size_t i {}; i < arrivals.size(); i++) {
        const auto& arrival {arrivals[i]};
        CHECK(arrival.Changes == 4);
        check_hidden(arrival.Source, 2 - i);
        check_hidden(arrival.Target, i + 1);
        CHECK(changes[3].Time <= arrival.Source.Time);
        CHECK(arrival.Target.Time <= changes[4].Time);
    }

    // Only the completed transfer may become a new camera anchor, using the recorder's direct map cover
    context->Release();
    REQUIRE(context->TrySyncEntity(to));
    MapSceneFrame landed {};
    bool accepted {server->TrySubmitMapPopulationChange(to->GetId(), [&landed](MapSceneFrame&& frame) {
        landed = std::move(frame);
        return true;
    })};
    REQUIRE(accepted);
    CHECK(landed.Time >= changes[5].Time);
    CHECK(landed.UnresolvedSeating.empty());
    REQUIRE(landed.Seating.size() == 1);
    CHECK(landed.Seating.front().Carrier == carrier->GetId());
    REQUIRE(landed.Seating.front().Riders.size() == 2);
    CHECK(landed.Seating.front().Riders[0].Actor == driver_id);
    CHECK(landed.Seating.front().Riders[1].Actor == passenger->GetId());
    CHECK(landed.Eyes.size() == 2);

    // Destroy the carrier at the first return callback. Both retained riders stay dismounted on the other map
    context->SyncEntities(cover);
    interrupt = true;
    server->MapMngr.TransferToMap(carrier, from, mpos {20, 20}, mdir {}, std::nullopt);
    REQUIRE(carrier->IsDestroyed());
    REQUIRE(arrivals.size() == 4);
    CHECK(arrivals.back().Changes == 8);
    check_hidden(arrivals.back().Source, 1);
    check_hidden(arrivals.back().Target, 2);
    CHECK_FALSE(carrier->IsSceneAttachmentInTransit());
    CHECK_FALSE(driver->IsSceneAttachmentInTransit());
    CHECK_FALSE(passenger->IsSceneAttachmentInTransit());
    CHECK_FALSE(driver->GetIsAttached());
    CHECK_FALSE(passenger->GetIsAttached());

    MapSceneFrame remaining {CaptureMapScene(to, observation)};
    CHECK(remaining.UnresolvedSeating.empty());
    CHECK(remaining.Seating.empty());
    CHECK(remaining.Eyes.size() == 2);

    REQUIRE(changes.size() == 8);
    CHECK_FALSE(invalidated);
    CHECK(server->TracksMapSceneAttachments());

    for (size_t i {}; i < changes.size(); i++) {
        const auto& change {changes[i]};
        ident_t map_id {i < 4 ? from->GetId() : to->GetId()};
        CHECK(change.Time >= before);
        CHECK(change.Time <= remaining.Time);
        CHECK(change.FirstMap == map_id);
        CHECK(change.SecondMap == map_id);
        CHECK(change.Second == landed.Seating.front().Carrier);
        CHECK((change.First == driver_id || change.First == passenger->GetId()));

        if (i % 2 != 0) {
            CHECK(change.First != changes[i - 1].First);
        }

        before = change.Time;
    }
}

TEST_CASE("MapSceneKeepsVisibleItemsInFrameOrderForEachViewer")
{
    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    string startup_error {EntityLifecycleTests::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};
    auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
    ptr<Map> map {loc->GetMaps().front()};

    auto first {server->CreateCritter(fn("TestCritter"), true)};
    server->MapMngr.TransferToMap(first, map, mpos {20, 20}, mdir {}, std::nullopt);
    auto left {EntityLifecycleTests::CreateLoggedPlayer(server, "LeftViewer")};
    server->SwitchPlayerCritter(left, first);

    auto second {server->CreateCritter(fn("TestCritter"), true)};
    server->MapMngr.TransferToMap(second, map, mpos {23, 20}, mdir {}, std::nullopt);
    auto right {EntityLifecycleTests::CreateLoggedPlayer(server, "RightViewer")};
    server->SwitchPlayerCritter(right, second);

    auto add {[&](mpos pos) { return server->ItemMngr.CreateItemOnHex(map, pos, mdir {}, fn("TestItem"), nullptr)->GetId(); }};
    ident_t common {add(mpos {20, 21})};
    ident_t restricted {add(mpos {21, 21})};
    ident_t personal {add(mpos {22, 21})};

    // Drop setup locks and read both caches under the same map cover as the recorder
    auto context {server->RequireCurrentSyncContext()};
    context->Release();
    REQUIRE(context->TrySyncEntity(map));
    REQUIRE(context->GetHeldEntities().size() == 1);
    REQUIRE(context->GetHeldEntities().front()->GetId() == map->GetId());

    (void)first->AddVisibleItem(personal);
    (void)first->AddVisibleItem(restricted);
    (void)first->AddVisibleItem(common);
    (void)second->AddVisibleItem(restricted);
    (void)second->AddVisibleItem(common);
    (void)second->RemoveVisibleItem(personal);

    MapSceneOptions options {};
    options.AllowViewCritter = [](ptr<const Critter>) { return true; };
    options.AllowViewItem = [restricted](ptr<const Item> item) { return item->GetId() != restricted; };
    MapSceneFrame initial {CaptureMapScene(map, options)};
    REQUIRE(initial.Items.size() == 3);
    REQUIRE(initial.Eyes.size() == 2);
    REQUIRE(initial.Eyes.front().Id == first->GetId());
    REQUIRE(initial.Eyes.back().Id == second->GetId());
    REQUIRE(initial.Eyes.front().Items.size() == 2);
    CHECK(initial.Eyes.front().Items.front() == common);
    CHECK(initial.Eyes.front().Items.back() == personal);
    REQUIRE(initial.Eyes.back().Items.size() == 1);
    CHECK(initial.Eyes.back().Items.front() == common);

    REQUIRE(first->RemoveVisibleItem(common));
    REQUIRE(first->RemoveVisibleItem(restricted));
    REQUIRE(first->RemoveVisibleItem(personal));
    REQUIRE(second->AddVisibleItem(personal));

    MapSceneFrame changed {CaptureMapScene(map, options)};
    REQUIRE(changed.Eyes.size() == 2);
    CHECK(changed.Eyes.front().Items.empty());
    REQUIRE(changed.Eyes.back().Items.size() == 2);
    CHECK(changed.Eyes.back().Items.front() == common);
    CHECK(changed.Eyes.back().Items.back() == personal);
    CHECK(initial.Eyes.front().Items.size() == 2);
    CHECK(initial.Eyes.back().Items.size() == 1);
}

TEST_CASE("EntityManagerCppApi")
{
    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {EntityLifecycleTests::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};

    SECTION("GetEntitiesReturnsCorrectCollections")
    {
        size_t initial_critter_count {server->EntityMngr.GetCrittersCount()};

        auto cr {server->CreateCritter(fn("TestCritter"), false)};

        CHECK(server->EntityMngr.GetCrittersCount() == initial_critter_count + 1);

        size_t after_critter_item_count {server->EntityMngr.GetItemsCount()};

        auto item {server->ItemMngr.CreateItem(fn("TestItem"), nullptr)};

        CHECK(server->EntityMngr.GetItemsCount() == after_critter_item_count + 1);

        server->ItemMngr.DestroyItem(item);
        CHECK(server->EntityMngr.GetItemsCount() == after_critter_item_count);

        server->CrMngr.DestroyCritter(cr);
        CHECK(server->EntityMngr.GetCrittersCount() == initial_critter_count);
    }

    SECTION("GetEntityReturnsNullForInvalidId")
    {
        CHECK_FALSE(static_cast<bool>(server->EntityMngr.GetEntity(ident_t {999999})));
        CHECK_FALSE(static_cast<bool>(server->EntityMngr.GetCritter(ident_t {999999})));
        CHECK_FALSE(static_cast<bool>(server->EntityMngr.GetItem(ident_t {999999})));
        CHECK_FALSE(static_cast<bool>(server->EntityMngr.GetLocation(ident_t {999999})));
        CHECK_FALSE(static_cast<bool>(server->EntityMngr.GetMap(ident_t {999999})));
        CHECK_FALSE(static_cast<bool>(server->EntityMngr.GetPlayer(ident_t {999999})));
    }

    SECTION("GetEntityFindsCreatedCritter")
    {
        auto cr {server->CreateCritter(fn("TestCritter"), false)};

        ident_t cr_id {cr->GetId()};
        auto found_cr {server->EntityMngr.GetCritter(cr_id)};
        REQUIRE(found_cr);
        CHECK(found_cr == cr);

        auto found_entity {server->EntityMngr.GetEntity(cr_id)};
        REQUIRE(found_entity);
        ptr<ServerEntity> cr_entity {cr};
        CHECK(found_entity == cr_entity);

        auto typed_found {server->EntityMngr.Get<Critter>(cr_id)};
        REQUIRE(typed_found);
        CHECK(typed_found == cr);

        const EntityManager& const_entity_mngr {server->EntityMngr};
        auto const_typed_found {const_entity_mngr.Get<Critter>(cr_id)};
        REQUIRE(const_typed_found);
        ptr<const Critter> const_cr {cr};
        CHECK(const_typed_found == const_cr);

        auto wrong_type {server->EntityMngr.Get<Item>(cr_id)};
        CHECK_FALSE(static_cast<bool>(wrong_type));

        server->CrMngr.DestroyCritter(cr);
    }

    SECTION("GetEntityFindsCreatedItem")
    {
        auto item {server->ItemMngr.CreateItem(fn("TestItem"), nullptr)};

        ident_t item_id {item->GetId()};
        auto found {server->EntityMngr.GetItem(item_id)};
        REQUIRE(found);
        CHECK(nptr<Item> {found} == item);

        server->ItemMngr.DestroyItem(item);
    }

    SECTION("GetEntityFindsCreatedLocation")
    {
        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"))};

        ident_t loc_id {loc->GetId()};
        auto found {server->EntityMngr.GetLocation(loc_id)};
        REQUIRE(found);
        CHECK(nptr<Location> {found} == loc);

        server->MapMngr.DestroyLocation(loc);
    }

    SECTION("LocationCount")
    {
        size_t initial_count {server->EntityMngr.GetLocationsCount()};

        auto loc1 {server->MapMngr.CreateLocation(fn("TestLocation"))};
        CHECK(server->EntityMngr.GetLocationsCount() == initial_count + 1);

        auto loc2 {server->MapMngr.CreateLocation(fn("TestLocation"))};
        CHECK(server->EntityMngr.GetLocationsCount() == initial_count + 2);

        server->MapMngr.DestroyLocation(loc1);
        CHECK(server->EntityMngr.GetLocationsCount() == initial_count + 1);

        server->MapMngr.DestroyLocation(loc2);
        CHECK(server->EntityMngr.GetLocationsCount() == initial_count);
    }

    SECTION("PlayersCountIsZero")
    {
        CHECK(server->EntityMngr.GetPlayersCount() == 0);
    }

    SECTION("MapsCountIsZero")
    {
        CHECK(server->EntityMngr.GetMapsCount() == 0);
    }

    SECTION("MapTransfersLockedExportObservesNestedLocks")
    {
        auto cr {server->CreateCritter(fn("TestCritter"), false)};

        // Balances any lock still held if an assertion unwinds before the explicit unlock path completes
        int32_t held_locks {0};
        auto balance_locks {scope_exit([&cr, &held_locks]() noexcept {
            while (held_locks > 0) {
                cr->UnlockMapTransfers();
                held_locks--;
            }
        })};

        CHECK_FALSE(Server_Critter_MapTransfersLocked(cr));

        cr->LockMapTransfers();
        held_locks++;
        CHECK(Server_Critter_MapTransfersLocked(cr));

        cr->LockMapTransfers();
        held_locks++;

        // Repeated reads are snapshots: neither read releases nor resets the nesting counter
        CHECK(Server_Critter_MapTransfersLocked(cr));
        CHECK(Server_Critter_MapTransfersLocked(cr));

        cr->UnlockMapTransfers();
        held_locks--;
        CHECK(Server_Critter_MapTransfersLocked(cr));

        cr->UnlockMapTransfers();
        held_locks--;
        CHECK_FALSE(Server_Critter_MapTransfersLocked(cr));

        REQUIRE(held_locks == 0);
        server->CrMngr.DestroyCritter(cr);
    }
}

TEST_CASE("CritterCppApi")
{
    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {EntityLifecycleTests::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};

    SECTION("CritterStateChecks")
    {
        auto cr {server->CreateCritter(fn("TestCritter"), false)};

        CHECK_FALSE(cr->IsMoving());
        CHECK_FALSE(cr->HasPlayer());

        server->CrMngr.DestroyCritter(cr);
    }

    SECTION("CritterIdentity")
    {
        auto cr {server->CreateCritter(fn("TestCritter"), false)};

        CHECK(cr->GetId() != ident_t {});
        CHECK(cr->GetProtoId() == fn("TestCritter"));
        CHECK_FALSE(cr->IsDestroyed());
        CHECK_FALSE(cr->IsDestroying());

        server->CrMngr.DestroyCritter(cr);
    }

    SECTION("CritterPlayerFlag")
    {
        auto npc {server->CreateCritter(fn("TestCritter"), false)};

        CHECK_FALSE(npc->GetControlledByPlayer());

        server->CrMngr.DestroyCritter(npc);
    }

    SECTION("CritterInventoryOperations")
    {
        auto cr {server->CreateCritter(fn("TestCritter"), false)};

        CHECK_FALSE(cr->HasItems());

        auto item1 {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(fn("TestItem"), nullptr), true)};
        CHECK(cr->HasItems());

        auto item2 {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(fn("TestItem"), nullptr), true)};
        CHECK(item2->GetId() != item1->GetId());

        vector<ptr<Item>> inv_items {cr->GetInvItems()};
        CHECK(inv_items.size() == 2);

        // Find by pid
        auto found {cr->GetItemByPidInvPriority(fn("TestItem"))};
        CHECK(static_cast<bool>(found));

        // Find by id
        auto found_by_id {cr->GetInvItem(item1->GetId())};
        CHECK(found_by_id == item1);

        // Destroy inventory
        server->CrMngr.DestroyInventory(cr);
        CHECK_FALSE(cr->HasItems());

        server->CrMngr.DestroyCritter(cr);
    }

    SECTION("MultipleCritterCreation")
    {
        size_t count {5};
        vector<ptr<Critter>> critters {};

        for (size_t i {0}; i < count; i++) {
            auto cr {server->CreateCritter(fn("TestCritter"), false)};
            critters.push_back(cr);
        }

        // All should have unique IDs
        for (size_t i {0}; i < count; i++) {
            for (size_t j {i + 1}; j < count; j++) {
                CHECK(critters[i]->GetId() != critters[j]->GetId());
            }
        }

        // Clean up
        for (ptr<Critter> cr : critters) {
            server->CrMngr.DestroyCritter(cr);
        }
    }

    SECTION("CritterDestroyState")
    {
        // Hold a ref so the critter object survives DestroyCritter (which drops the manager's last
        // reference and frees it) and the post-destroy IsDestroyed() check reads a valid object
        auto cr {server->CreateCritter(fn("TestCritter"), false).hold_ref()};

        CHECK_FALSE(cr->IsDestroyed());
        server->CrMngr.DestroyCritter(cr.get());
        CHECK(cr->IsDestroyed());
    }
}

TEST_CASE("IndependentRootCoverEnumeration")
{
    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {EntityLifecycleTests::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};

    SECTION("OffMapGroupIdsReportEveryMemberWithAStableRevision")
    {
        auto leader {server->CreateCritter(fn("TestCritter"), false)};
        auto member {server->CreateCritter(fn("TestCritter"), false)};
        server->MapMngr.RemoveCritterFromMap(member, nullptr);
        server->MapMngr.AddCritterToMap(member, nullptr, {}, mdir {}, leader->GetId());
        REQUIRE(leader->GetOffMapGroup().size() == 2);

        uint64_t revision {0};
        vector<ident_t> ids {leader->GetOffMapGroupIds(revision)};
        CHECK(ids.size() == 2);
        CHECK(std::ranges::find(ids, leader->GetId()) != ids.end());
        CHECK(std::ranges::find(ids, member->GetId()) != ids.end());

        // One group object is shared by every member, so each of them reports the same membership and revision
        uint64_t member_revision {0};
        CHECK(member->GetOffMapGroupIds(member_revision).size() == ids.size());
        CHECK(member_revision == revision);

        // Reading again without a membership change must not move the revision
        uint64_t repeated_revision {0};
        CHECK(leader->GetOffMapGroupIds(repeated_revision).size() == 2);
        CHECK(repeated_revision == revision);

        // Leaving is a membership change: the reported ids shrink and the revision advances
        server->MapMngr.RemoveCritterFromMap(member, nullptr);

        uint64_t shrunk_revision {0};
        CHECK(leader->GetOffMapGroupIds(shrunk_revision) == vector<ident_t> {leader->GetId()});
        CHECK(shrunk_revision > revision);

        // A critter with no off-map group has nothing to enumerate
        uint64_t detached_revision {42};
        CHECK(member->GetOffMapGroupIds(detached_revision).empty());
        CHECK(detached_revision == 0);

        // A fresh group never reuses a revision reported for another group, so stale snapshots cannot match it
        server->MapMngr.AddCritterToMap(member, nullptr, {}, mdir {}, {});
        CHECK_FALSE(member->GetRawOffMapGroup() == leader->GetRawOffMapGroup());

        uint64_t new_group_revision {0};
        CHECK(member->GetOffMapGroupIds(new_group_revision) == vector<ident_t> {member->GetId()});
        CHECK(new_group_revision != revision);
        CHECK(new_group_revision != shrunk_revision);

        server->CrMngr.DestroyCritter(member);
        server->CrMngr.DestroyCritter(leader);
    }

    SECTION("CoveringTheReportedGroupIdsLetsTheGroupFanOutSucceed")
    {
        auto leader {server->CreateCritter(fn("TestCritter"), false)};
        auto member {server->CreateCritter(fn("TestCritter"), false)};
        server->MapMngr.RemoveCritterFromMap(member, nullptr);
        server->MapMngr.AddCritterToMap(member, nullptr, {}, mdir {}, leader->GetId());

        auto ctx {server->RequireCurrentSyncContext()};

        // Bootstrap: with nothing but the critter itself covered, the enumeration still reports the group
        small_vector<ptr<ServerEntity>, 1> leader_only_cover {leader};
        ctx->SyncEntities(leader_only_cover);

        uint64_t revision {0};
        vector<ident_t> ids {leader->GetOffMapGroupIds(revision)};
        REQUIRE(ids.size() == 2);
        REQUIRE(std::ranges::find(ids, member->GetId()) != ids.end());

        // The group fan-out validates every group member, which that minimal cover does not include
        CHECK_THROWS_WITH(leader->Send_AddCritter(member), Catch::Matchers::ContainsSubstring("Entity access without sync"));

        // Covering exactly what the enumeration reported makes the same fan-out legal
        small_vector<ptr<ServerEntity>, 2> group_cover {leader, member};
        ctx->SyncEntities(group_cover);
        CHECK_NOTHROW(leader->Send_AddCritter(member));

        uint64_t final_revision {0};
        CHECK(leader->GetOffMapGroupIds(final_revision).size() == 2);
        CHECK(final_revision == revision);

        server->CrMngr.DestroyCritter(member);
        server->CrMngr.DestroyCritter(leader);
    }

    SECTION("InitialInfoLeavesTheOffMapGroupFanOutToTheScript")
    {
        auto test_connection {safe_alloc::make_shared<TestNetworkConnection>(server->Settings)};
        auto player {EntityLifecycleTests::CreateLoggedPlayer(server, test_connection, "OffMapGroupInitialInfo")};

        auto cr {server->CreateCritter(fn("TestCritter"), true)};
        auto group_member {server->CreateCritter(fn("TestCritter"), false)};
        server->MapMngr.RemoveCritterFromMap(group_member, nullptr);
        server->MapMngr.AddCritterToMap(group_member, nullptr, {}, mdir {}, cr->GetId());
        REQUIRE(cr->GetOffMapGroup().size() == 2);

        auto ctx {server->RequireCurrentSyncContext()};

        // The critter to attach is chosen inside the login callback, so the travelling companion is an
        // independent root the caller could not pre-cover. Initial info must work with the attach pair alone
        small_vector<ptr<ServerEntity>, 2> attach_cover {player, cr};
        ctx->SyncEntities(attach_cover);

        test_connection->Dispatch();
        test_connection->ResetSentPacketCount();
        CHECK_NOTHROW(server->SwitchPlayerCritter(player, cr));
        test_connection->Dispatch();

        CHECK(player->GetControlledCritter() == cr.get());
        // Only the chosen critter itself: the companion is delivered later by Critter.SendOffMapGroupInfo
        CHECK(test_connection->GetSentMessageCount(NetMessage::AddCritter) == 1);

        server->SwitchPlayerCritter(player, nullptr);

        small_vector<ptr<ServerEntity>, 3> group_cover {player, cr, group_member};
        ctx->SyncEntities(group_cover);
        cr->UnmarkIsForPlayer();
        server->CrMngr.DestroyCritter(group_member);
        server->CrMngr.DestroyCritter(cr);
    }

    SECTION("SendOffMapGroupInfoRequiresTheCallerToCoverEveryGroupMember")
    {
        auto test_connection {safe_alloc::make_shared<TestNetworkConnection>(server->Settings)};
        auto player {EntityLifecycleTests::CreateLoggedPlayer(server, test_connection, "OffMapGroupFanOut")};

        auto cr {server->CreateCritter(fn("TestCritter"), true)};
        auto group_member {server->CreateCritter(fn("TestCritter"), false)};
        server->MapMngr.RemoveCritterFromMap(group_member, nullptr);
        server->MapMngr.AddCritterToMap(group_member, nullptr, {}, mdir {}, cr->GetId());

        auto ctx {server->RequireCurrentSyncContext()};

        small_vector<ptr<ServerEntity>, 2> attach_cover {player, cr};
        ctx->SyncEntities(attach_cover);
        server->SwitchPlayerCritter(player, cr);
        REQUIRE(player->GetControlledCritter() == cr.get());

        test_connection->Dispatch();
        test_connection->ResetSentPacketCount();

        // The export validates the group instead of acquiring it, so an incomplete cover sends nothing at all
        ctx->SyncEntities(attach_cover);
        CHECK_THROWS_WITH(Server_Critter_SendOffMapGroupInfo(cr), Catch::Matchers::ContainsSubstring("Entity access without sync"));
        test_connection->Dispatch();
        CHECK(test_connection->GetSentMessageCount(NetMessage::AddCritter) == 0);

        // Covering exactly what Critter.GetOffMapGroupIds reports delivers the travelling companion
        small_vector<ptr<ServerEntity>, 3> group_cover {player, cr, group_member};
        ctx->SyncEntities(group_cover);
        CHECK_NOTHROW(Server_Critter_SendOffMapGroupInfo(cr));
        test_connection->Dispatch();
        CHECK(test_connection->GetSentMessageCount(NetMessage::AddCritter) == 1);

        server->SwitchPlayerCritter(player, nullptr);
        cr->UnmarkIsForPlayer();
        server->CrMngr.DestroyCritter(group_member);
        server->CrMngr.DestroyCritter(cr);
    }

    SECTION("OffMapRegroupReplacesPeersOnBothSidesWithoutReloadingTheMap")
    {
        auto traveller_link {safe_alloc::make_shared<TestNetworkConnection>(server->Settings)};
        auto old_link {safe_alloc::make_shared<TestNetworkConnection>(server->Settings)};
        auto new_link {safe_alloc::make_shared<TestNetworkConnection>(server->Settings)};
        array<ptr<TestNetworkConnection>, 3> links {traveller_link, old_link, new_link};

        auto traveller_player {EntityLifecycleTests::CreateLoggedPlayer(server, traveller_link, "Traveller")};
        auto old_player {EntityLifecycleTests::CreateLoggedPlayer(server, old_link, "OldLeader")};
        auto new_player {EntityLifecycleTests::CreateLoggedPlayer(server, new_link, "NewLeader")};
        auto traveller {server->CreateCritter(fn("TestCritter"), true)};
        auto old_leader {server->CreateCritter(fn("TestCritter"), true)};
        auto new_leader {server->CreateCritter(fn("TestCritter"), true)};

        auto ctx {server->RequireCurrentSyncContext()};
        small_vector<ptr<ServerEntity>, 6> cover {traveller_player, old_player, new_player, traveller, old_leader, new_leader};
        ctx->SyncEntities(cover);
        server->SwitchPlayerCritter(traveller_player, traveller);
        server->SwitchPlayerCritter(old_player, old_leader);
        server->SwitchPlayerCritter(new_player, new_leader);

        Server_Critter_TransferToOffMapGroup(traveller, old_leader);

        for (ptr<TestNetworkConnection> link : links) {
            link->Dispatch();
            link->ResetSentPacketCount();
        }

        // A missing target or a repeated join must not discard the former peers
        server->MapMngr.RegroupOffMap(traveller, ident_t {999999});
        Server_Critter_TransferToOffMapGroup(traveller, old_leader);

        small_vector<ptr<ServerEntity>, 4> incomplete_cover {traveller_player, new_player, traveller, new_leader};
        ctx->SyncEntities(incomplete_cover);
        CHECK_THROWS_WITH(Server_Critter_TransferToOffMapGroup(traveller, new_leader), Catch::Matchers::ContainsSubstring("Entity access without sync"));
        ctx->SyncEntities(cover);
        REQUIRE(traveller->GetRawOffMapGroup() == old_leader->GetRawOffMapGroup());

        for (ptr<TestNetworkConnection> link : links) {
            link->Dispatch();
            CHECK(link->GetSentTrackedMessageCount() == 0);
        }

        Server_Critter_TransferToOffMapGroup(traveller, new_leader);
        REQUIRE(traveller->GetRawOffMapGroup() == new_leader->GetRawOffMapGroup());

        for (ptr<TestNetworkConnection> link : links) {
            link->Dispatch();
        }

        REQUIRE(traveller_link->GetSentTrackedMessageCount() == 2);
        CHECK(traveller_link->GetSentTrackedMessage(0) == NetMessage::RemoveCritter);
        CHECK(traveller_link->GetSentTrackedCritterId(0) == old_leader->GetId());
        CHECK(traveller_link->GetSentTrackedMessage(1) == NetMessage::AddCritter);
        CHECK(traveller_link->GetSentTrackedCritterId(1) == new_leader->GetId());
        REQUIRE(old_link->GetSentTrackedMessageCount() == 1);
        CHECK(old_link->GetSentTrackedMessage(0) == NetMessage::RemoveCritter);
        CHECK(old_link->GetSentTrackedCritterId(0) == traveller->GetId());
        REQUIRE(new_link->GetSentTrackedMessageCount() == 1);
        CHECK(new_link->GetSentTrackedMessage(0) == NetMessage::AddCritter);
        CHECK(new_link->GetSentTrackedCritterId(0) == traveller->GetId());

        traveller_link->ResetSentPacketCount();
        Server_Critter_LeaveOffMapGroup(traveller);
        Server_Critter_TransferToOffMapGroup(traveller, old_leader);
        traveller_link->Dispatch();

        REQUIRE(traveller_link->GetSentTrackedMessageCount() == 2);
        CHECK(traveller_link->GetSentTrackedMessage(0) == NetMessage::RemoveCritter);
        CHECK(traveller_link->GetSentTrackedCritterId(0) == new_leader->GetId());
        CHECK(traveller_link->GetSentTrackedMessage(1) == NetMessage::AddCritter);
        CHECK(traveller_link->GetSentTrackedCritterId(1) == old_leader->GetId());

        server->SwitchPlayerCritter(traveller_player, nullptr);
        server->SwitchPlayerCritter(old_player, nullptr);
        server->SwitchPlayerCritter(new_player, nullptr);

        for (ptr<Critter> cr : {traveller, old_leader, new_leader}) {
            cr->UnmarkIsForPlayer();
            server->CrMngr.DestroyCritter(cr);
        }
    }

    SECTION("CoveringTheReportedSpectatorsLetsTheMapDestroySucceed")
    {
        auto ctx {server->RequireCurrentSyncContext()};

        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto spectator {MakeSpectatorPlayer(server)};
        small_vector<ptr<ServerEntity>, 3> full_cover {loc, map, spectator};
        ctx->SyncEntities(full_cover);
        spectator->SetViewMap(map, mpos {10, 10});

        vector<refcount_ptr<Player>> spectators {map->GetSpectatorPlayersForSend()};
        REQUIRE(spectators.size() == 1);
        CHECK(spectators.front() == spectator);

        // The spectator is not a map descendant, so the map tree cover alone cannot eject it
        small_vector<ptr<ServerEntity>, 2> tree_only_cover {loc, map};
        ctx->SyncEntities(tree_only_cover);
        CHECK_THROWS_WITH(server->MapMngr.DestroyLocation(loc), Catch::Matchers::ContainsSubstring("Entity access without sync"));

        // Detach the spectator from the location that stayed half-destroyed by that throw-as-signal failure
        ctx->SyncEntities(full_cover);
        spectator->ResetViewMap();

        // The same destroy succeeds once the reported spectator is part of the cover
        auto covered_loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto covered_map {covered_loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(covered_map));

        small_vector<ptr<ServerEntity>, 3> covered_cover {covered_loc, covered_map, spectator};
        ctx->SyncEntities(covered_cover);
        spectator->SetViewMap(covered_map, mpos {10, 10});
        REQUIRE(covered_map->GetSpectatorPlayersForSend().size() == 1);

        CHECK_NOTHROW(server->MapMngr.DestroyLocation(covered_loc));
        CHECK(covered_loc->IsDestroyed());
        CHECK_FALSE(static_cast<bool>(spectator->GetViewMapTarget()));
    }
}

TEST_CASE("ItemCppApi")
{
    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {EntityLifecycleTests::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};

    SECTION("ItemCreationAndDestruction")
    {
        // Hold a ref so the item survives DestroyItem (which drops the manager's last reference and
        // frees it) and the post-destroy IsDestroyed() check reads a valid object
        auto item {server->ItemMngr.CreateItem(fn("TestItem"), nullptr).hold_ref()};

        CHECK(item->GetId() != ident_t {});
        CHECK(item->GetProtoId() == fn("TestItem"));
        CHECK_FALSE(item->IsDestroyed());

        server->ItemMngr.DestroyItem(item.get());
        CHECK(item->IsDestroyed());
    }

    SECTION("ItemAddToCritterAndRemove")
    {
        auto cr {server->CreateCritter(fn("TestCritter"), false)};

        auto item {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(fn("TestItem"), nullptr), true)};
        CHECK(cr->HasItems());

        server->ItemMngr.DestroyItem(item);
        CHECK_FALSE(cr->HasItems());

        server->CrMngr.DestroyCritter(cr);
    }

    SECTION("MultipleItemTypes")
    {
        auto cr {server->CreateCritter(fn("TestCritter"), false)};

        auto item1 {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(fn("TestItem"), nullptr), true)};
        auto item2 {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(fn("TestItem"), nullptr), true)};

        // Different item instances
        CHECK(item1->GetId() != item2->GetId());

        vector<ptr<Item>> inv {cr->GetInvItems()};
        CHECK(inv.size() >= 2);

        server->CrMngr.DestroyInventory(cr);
        server->CrMngr.DestroyCritter(cr);
    }
}

TEST_CASE("LocationCppApi")
{
    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {EntityLifecycleTests::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};

    SECTION("CreateAndDestroyLocation")
    {
        // Hold a ref so the location survives DestroyLocation (which drops the manager's last
        // reference and frees it) and the post-destroy IsDestroyed() check reads a valid object
        auto loc {server->MapMngr.CreateLocation(fn("TestLocation")).hold_ref()};

        CHECK(loc->GetId() != ident_t {});
        CHECK(loc->GetProtoId() == fn("TestLocation"));
        CHECK_FALSE(loc->IsDestroyed());

        server->MapMngr.DestroyLocation(loc.get());
        CHECK(loc->IsDestroyed());
    }

    SECTION("MultipleLocations")
    {
        auto loc1 {server->MapMngr.CreateLocation(fn("TestLocation"))};
        auto loc2 {server->MapMngr.CreateLocation(fn("TestLocation"))};

        CHECK(loc1->GetId() != loc2->GetId());

        server->MapMngr.DestroyLocation(loc1);
        CHECK_FALSE(loc2->IsDestroyed());

        server->MapMngr.DestroyLocation(loc2);
    }

    SECTION("LocationMapsEmpty")
    {
        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"))};

        vector<ptr<Map>> maps {loc->GetMaps()};
        CHECK(maps.empty());

        server->MapMngr.DestroyLocation(loc);
    }

    // A single player/NPC flag picks the map partition; any other find type still filters every critter through CheckFind
    SECTION("MapCrittersByFindTypeFollowThePlayerPartition")
    {
        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto player_cr {server->CreateCritter(fn("TestCritter"), true)};
        auto npc {server->CreateCritter(fn("TestCritter"), false)};
        server->MapMngr.TransferToMap(player_cr, map, mpos {20, 20}, mdir {}, std::nullopt);
        server->MapMngr.TransferToMap(npc, map, mpos {24, 20}, mdir {}, std::nullopt);

        auto contains {[](const vector<ptr<Critter>>& critters, ptr<Critter> cr) { return std::ranges::find(critters, cr) != critters.end(); }};

        CHECK(contains(map->GetCritters(CritterFindType::Players), player_cr.get()));
        CHECK_FALSE(contains(map->GetCritters(CritterFindType::Players), npc.get()));
        CHECK(contains(map->GetCritters(CritterFindType::NonPlayers), npc.get()));
        CHECK_FALSE(contains(map->GetCritters(CritterFindType::NonPlayers), player_cr.get()));
        CHECK(map->GetCritters(CritterFindType::Any).size() == map->GetCritters().size());

        player_cr->UnmarkIsForPlayer();
        CHECK(contains(map->GetCritters(CritterFindType::NonPlayers), player_cr.get()));
        CHECK_FALSE(contains(map->GetCritters(CritterFindType::Players), player_cr.get()));

        server->CrMngr.DestroyCritter(player_cr);
        server->CrMngr.DestroyCritter(npc);
        server->MapMngr.DestroyLocation(loc);
    }
}

TEST_CASE("ServerHealthInfo")
{
    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {EntityLifecycleTests::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    SECTION("HealthInfoNotEmpty")
    {
        string info {server->GetHealthInfo()};
        CHECK_FALSE(info.empty());
    }

    SECTION("HealthInfoContainsUptime")
    {
        string info {server->GetHealthInfo()};
        CHECK(info.find("Server uptime") != string::npos);
    }
}

TEST_CASE("CritterManagerCppApi")
{
    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {EntityLifecycleTests::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};

    SECTION("GetNonPlayerCritters")
    {
        auto cr1 {server->CreateCritter(fn("TestCritter"), false)};
        auto cr2 {server->CreateCritter(fn("TestCritter"), false)};

        auto npcs {server->CrMngr.GetNonPlayerCritters()};
        CHECK(npcs.size() >= 2);

        bool found1 {false};
        bool found2 {false};

        for (auto& npc : npcs) {
            if (npc == cr1.get()) {
                found1 = true;
            }
            if (npc == cr2.get()) {
                found2 = true;
            }
        }

        CHECK(found1);
        CHECK(found2);

        server->CrMngr.DestroyCritter(cr1);
        server->CrMngr.DestroyCritter(cr2);
    }

    SECTION("DestroyInventory")
    {
        auto cr {server->CreateCritter(fn("TestCritter"), false)};

        for (int32_t i {0}; i < 3; i++) {
            (void)server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(fn("TestItem"), nullptr), true);
        }

        CHECK(cr->HasItems());

        server->CrMngr.DestroyInventory(cr);
        CHECK_FALSE(cr->HasItems());

        server->CrMngr.DestroyCritter(cr);
    }
}

TEST_CASE("ProtoAccessCppApi")
{
    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {EntityLifecycleTests::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};

    SECTION("GetProtoCritter")
    {
        auto proto {server->GetProtoCritter(fn("TestCritter"))};
        CHECK(static_cast<bool>(proto));
    }

    SECTION("GetProtoItem")
    {
        auto proto {server->GetProtoItem(fn("TestItem"))};
        CHECK(static_cast<bool>(proto));
    }

    SECTION("GetProtoLocation")
    {
        auto proto {server->GetProtoLocation(fn("TestLocation"))};
        CHECK(static_cast<bool>(proto));
    }

    SECTION("GetProtoCritterReturnsNullForMissing")
    {
        auto proto {server->GetProtoCritter(fn("NonExistentProto"))};
        CHECK_FALSE(static_cast<bool>(proto));
    }

    SECTION("GetProtoItemReturnsNullForMissing")
    {
        auto proto {server->GetProtoItem(fn("NonExistentProto"))};
        CHECK_FALSE(static_cast<bool>(proto));
    }

    SECTION("GetProtoLocationReturnsNullForMissing")
    {
        auto proto {server->GetProtoLocation(fn("NonExistentProto"))};
        CHECK_FALSE(static_cast<bool>(proto));
    }
}

TEST_CASE("CommonCppApiTests")
{
    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    string startup_error {EntityLifecycleTests::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
    auto get_func {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};

    SECTION("ProtoManagerLookups")
    {
        // Verify that protos loaded in our test setup
        CHECK(server->EntityMngr.GetCrittersCount() == 0);
        CHECK(server->EntityMngr.GetLocationsCount() == 0);
        CHECK(server->EntityMngr.GetItemsCount() == 0);
    }

    SECTION("EntityManagerMultipleEntities")
    {
        // Create multiple entities and verify counts
        auto cr1 {server->CreateCritter(get_func("TestCritter"), false)};
        auto cr2 {server->CreateCritter(get_func("TestCritter"), false)};
        auto cr3 {server->CreateCritter(get_func("TestCritter"), false)};

        CHECK(server->EntityMngr.GetCrittersCount() >= 3);

        // Clean up
        server->CrMngr.DestroyCritter(cr3);
        server->CrMngr.DestroyCritter(cr2);
        server->CrMngr.DestroyCritter(cr1);
    }

    SECTION("ItemManagerContainerOps")
    {
        auto cr {server->CreateCritter(get_func("TestCritter"), false)};

        auto item1 {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(get_func("TestItem"), nullptr), true)};
        auto item2 {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(get_func("TestItem"), nullptr), true)};

        const auto& inv {cr->GetInvItems()};
        CHECK(inv.size() == 2);

        server->ItemMngr.DestroyItem(item2);
        server->ItemMngr.DestroyItem(item1);
        server->CrMngr.DestroyCritter(cr);
    }

    SECTION("ServerHealthCheck")
    {
        string health {server->GetHealthInfo()};
        CHECK(health.find("Server uptime") != string::npos);
        CHECK(health.find("Worker pool overdue jobs") != string::npos);
        CHECK(health.find("Worker pool longest overdue") != string::npos);
    }
}

TEST_CASE("PlayerRegistrationNativeApi")
{
    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {EntityLifecycleTests::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    bool server_locked {true};
    auto unlock {scope_exit([&server, &server_locked]() noexcept {
        if (server_locked) {
            safe_call([&server] { server->Unlock(); });
        }
    })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};

    SECTION("LoginPlayerToNewRecordAllocatesNonZeroId")
    {
        auto player {EntityLifecycleTests::CreateLoggedPlayer(server, "TestPlayer1")};
        CHECK(player->GetId() != ident_t {});
    }

    SECTION("LoginPlayerToNewRecordRegistersPlayer")
    {
        auto player {EntityLifecycleTests::CreateLoggedPlayer(server, "Player1")};
        auto registered_player {server->EntityMngr.GetPlayer(player->GetId())};
        REQUIRE(registered_player);
        CHECK(registered_player == player);
    }

    SECTION("LoginPlayerToNewRecordProducesUniqueIds")
    {
        auto player1 {EntityLifecycleTests::CreateLoggedPlayer(server, "Player1")};
        auto player2 {EntityLifecycleTests::CreateLoggedPlayer(server, "Player2")};
        CHECK(player1->GetId() != player2->GetId());
    }

    SECTION("RegisterPlayerRejectsDuplicateIdBeforeMutatingCandidate")
    {
        auto registered_player {EntityLifecycleTests::CreateLoggedPlayer(server, "RegisteredPlayer").hold_ref()};
        ident_t registered_id {registered_player->GetId()};
        auto net_connection {NetworkServer::CreateDummyConnection(server->Settings, NetworkServer::DummyConnectionState::Connected)};
        auto connection {safe_alloc::make_shared<ServerConnection>(server->Settings, std::move(net_connection), BakerTests::MakeTestChannelIdentity())};
        auto candidate {safe_alloc::make_refcounted<Player>(server, ident_t {}, std::move(connection))};
        server->RequireCurrentSyncContext()->SyncEntity(candidate);

        CHECK_THROWS_WITH(server->EntityMngr.RegisterPlayer(candidate, registered_id), Catch::Matchers::ContainsSubstring("Player id is already registered"));

        CHECK(candidate->GetId() == ident_t {});
        CHECK(server->EntityMngr.GetPlayer(registered_id) == registered_player);
        CHECK(server->EntityMngr.GetEntity(registered_id) == registered_player);

        candidate->MarkAsDestroyed();
    }

    SECTION("LoginPlayerToExistentRecordKeepsHardDisconnectForCompletionFailure")
    {
        auto test_connection {safe_alloc::make_shared<TestNetworkConnection>(server->Settings)};
        auto not_logged_in_player {CreatePreparedNotLoggedInPlayer(server, test_connection, "MissingRecord")};

        CHECK_THROWS_WITH(server->LoginPlayerToExistentRecord(not_logged_in_player, ident_t {999999}), Catch::Matchers::ContainsSubstring("Player data not found"));

        test_connection->Dispatch();

        CHECK(test_connection->GetSentInfoMessageCount() == 0);
        CHECK(test_connection->GetSentMessageCount(NetMessage::Disconnect) == 0);
        CHECK(test_connection->IsDisconnected());
    }

    SECTION("DetachPlayerCritterResendsPreviousChosenAsOrdinaryCritter")
    {
        auto test_connection {safe_alloc::make_shared<TestNetworkConnection>(server->Settings)};
        auto player {EntityLifecycleTests::CreateLoggedPlayer(server, test_connection, "ChosenDetach")};

        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto destroy_loc {scope_exit([&server, &loc]() noexcept {
            safe_call([&server, &loc] {
                if (!loc->IsDestroyed()) {
                    server->MapMngr.DestroyLocation(loc);
                }
            });
        })};

        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto cr {server->CreateCritter(fn("TestCritter"), true)};
        server->MapMngr.TransferToMap(cr, map, mpos {20, 20}, mdir {}, std::nullopt);
        server->SwitchPlayerCritter(player, cr);
        REQUIRE(player->GetControlledCritter() == cr.get());

        test_connection->Dispatch();
        test_connection->ResetSentPacketCount();
        server->SwitchPlayerCritter(player, nullptr);
        test_connection->Dispatch();

        CHECK_FALSE(static_cast<bool>(player->GetControlledCritter()));
        CHECK_FALSE(static_cast<bool>(cr->GetPlayer()));
        CHECK(test_connection->GetSentPacketCount() > 0);
        CHECK(test_connection->GetSentMessageCount(NetMessage::RemoveCritter) == 1);
        CHECK(test_connection->GetSentMessageCount(NetMessage::AddCritter) == 1);
        REQUIRE(test_connection->GetSentTrackedMessageCount() == 2);
        CHECK(test_connection->GetSentTrackedMessage(0) == NetMessage::RemoveCritter);
        CHECK(test_connection->GetSentTrackedMessage(1) == NetMessage::AddCritter);

        cr->UnmarkIsForPlayer();
        server->CrMngr.DestroyCritter(cr);
    }

    SECTION("PlayerAttachmentDrivesIsPlayerOffline")
    {
        auto test_connection {safe_alloc::make_shared<TestNetworkConnection>(server->Settings)};
        auto player {EntityLifecycleTests::CreateLoggedPlayer(server, test_connection, "OfflineFlag")};

        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto destroy_loc {scope_exit([&server, &loc]() noexcept {
            safe_call([&server, &loc] {
                if (!loc->IsDestroyed()) {
                    server->MapMngr.DestroyLocation(loc);
                }
            });
        })};

        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto npc {server->CreateCritter(fn("TestCritter"), false)};
        CHECK_FALSE(npc->GetIsPlayerOffline());

        // Marking a critter for a player without attaching one leaves it offline
        auto cr {server->CreateCritter(fn("TestCritter"), true)};
        CHECK(cr->GetIsPlayerOffline());

        server->MapMngr.TransferToMap(cr, map, mpos {20, 20}, mdir {}, std::nullopt);
        CHECK(cr->GetIsPlayerOffline());

        server->SwitchPlayerCritter(player, cr);
        REQUIRE(player->GetControlledCritter() == cr.get());
        CHECK_FALSE(cr->GetIsPlayerOffline());

        server->SwitchPlayerCritter(player, nullptr);
        REQUIRE_FALSE(static_cast<bool>(cr->GetPlayer()));
        CHECK(cr->GetIsPlayerOffline());

        // Reattaching the same player brings the critter back online
        server->SwitchPlayerCritter(player, cr);
        REQUIRE(player->GetControlledCritter() == cr.get());
        CHECK_FALSE(cr->GetIsPlayerOffline());

        server->SwitchPlayerCritter(player, nullptr);
        CHECK(cr->GetIsPlayerOffline());

        // An unmarked critter is an ordinary NPC again, so it no longer reports a missing player
        cr->UnmarkIsForPlayer();
        CHECK_FALSE(cr->GetIsPlayerOffline());

        server->CrMngr.DestroyCritter(cr);
        server->CrMngr.DestroyCritter(npc);
    }

    SECTION("StopMoveFailedReconciliationSendsAuthoritativePosition")
    {
        auto test_connection {safe_alloc::make_shared<TestNetworkConnection>(server->Settings)};
        auto player {EntityLifecycleTests::CreateLoggedPlayer(server, test_connection, "StopMoveCorrection")};

        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto destroy_loc {scope_exit([&server, &loc]() noexcept {
            safe_call([&server, &loc] {
                if (!loc->IsDestroyed()) {
                    // The wait loop unlocked/relocked the server and the later SyncEntities cover holds only
                    // the map subtree, so the caller re-establishes the location cover for the destroy
                    server->RequireCurrentSyncContext()->SyncEntity(loc);
                    server->MapMngr.DestroyLocation(loc);
                }
            });
        })};

        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto cr {server->CreateCritter(fn("TestCritter"), true)};
        mpos server_hex {20, 20};
        mpos blocked_client_hex {server_hex};
        REQUIRE(GeometryHelper::MoveHexByDir(blocked_client_hex, hdir::NorthWest, map->GetSize()));

        server->MapMngr.TransferToMap(cr, map, server_hex, mdir {}, std::nullopt);
        server->SwitchPlayerCritter(player, cr);
        REQUIRE(player->GetControlledCritter() == cr.get());
        REQUIRE(cr->GetPlayer() == player);

        map->SetHexManualBlock(blocked_client_hex, true, true);

        vector<mdir> move_steps {hdir::East, hdir::East, hdir::East};
        vector<uint16_t> control_steps {3};
        server->StartCritterMoving(cr.get(), uint16_t {1}, move_steps, control_steps, ipos16 {}, player);
        REQUIRE(cr->IsMoving());

        test_connection->ResetSentPacketCount();
        SendStopCritterMove(test_connection, server, map->GetId(), cr->GetId(), blocked_client_hex, ipos16 {}, mdir {});

        REQUIRE(EntityLifecycleTests::WaitForUnlockedServerCondition(server, server_locked, [&server, &cr] {
            auto ctx {server->RequireCurrentSyncContext()};
            ctx->SyncEntity(cr);
            return !cr->IsMoving();
        }));

        auto ctx {server->RequireCurrentSyncContext()};
        small_vector<ptr<ServerEntity>, 3> sync_entities {player, cr, map};
        ctx->SyncEntities(sync_entities);

        CHECK(cr->GetHex() == server_hex);
        CHECK(test_connection->GetSentPacketCount() > 0);

        server->SwitchPlayerCritter(player, nullptr);
        cr->UnmarkIsForPlayer();
        server->CrMngr.DestroyCritter(cr);
    }

    SECTION("StopMoveKeepsPassableHexWhenOffsetRoundsIntoBlockedNeighbour")
    {
        auto test_connection {safe_alloc::make_shared<TestNetworkConnection>(server->Settings)};
        auto player {EntityLifecycleTests::CreateLoggedPlayer(server, test_connection, "StopMoveBlockedOffset")};

        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto destroy_loc {scope_exit([&server, &loc]() noexcept {
            safe_call([&server, &loc] {
                if (!loc->IsDestroyed()) {
                    server->RequireCurrentSyncContext()->SyncEntity(loc);
                    server->MapMngr.DestroyLocation(loc);
                }
            });
        })};

        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto cr {server->CreateCritter(fn("TestCritter"), true)};
        mpos server_hex {20, 20};
        mpos blocked_neighbour {server_hex};
        REQUIRE(GeometryHelper::MoveHexByDir(blocked_neighbour, hdir::NorthWest, map->GetSize()));

        ipos32 full_offset {GeometryHelper::GetHexPos(blocked_neighbour) - GeometryHelper::GetHexPos(server_hex)};
        ipos16 client_offset {numeric_cast<int16_t>(full_offset.x), numeric_cast<int16_t>(full_offset.y)};
        ipos16 expected_offset {numeric_cast<int16_t>(std::clamp(client_offset.x, numeric_cast<int16_t>(-GameSettings::MAP_HEX_WIDTH / 2), numeric_cast<int16_t>(GameSettings::MAP_HEX_WIDTH / 2))), numeric_cast<int16_t>(std::clamp(client_offset.y, numeric_cast<int16_t>(-GameSettings::MAP_HEX_HEIGHT / 2), numeric_cast<int16_t>(GameSettings::MAP_HEX_HEIGHT / 2)))};
        REQUIRE(expected_offset != ipos16 {});

        server->MapMngr.TransferToMap(cr, map, server_hex, mdir {}, std::nullopt);
        server->SwitchPlayerCritter(player, cr);
        REQUIRE(player->GetControlledCritter() == cr.get());
        REQUIRE(cr->GetPlayer() == player);

        map->SetHexManualBlock(blocked_neighbour, true, true);

        vector<mdir> move_steps {hdir::East, hdir::East, hdir::East};
        vector<uint16_t> control_steps {3};
        server->StartCritterMoving(cr, uint16_t {1}, move_steps, control_steps, ipos16 {}, player);
        REQUIRE(cr->IsMoving());

        test_connection->ResetSentPacketCount();
        SendStopCritterMove(test_connection, server, map->GetId(), cr->GetId(), server_hex, client_offset, mdir {});

        REQUIRE(EntityLifecycleTests::WaitForUnlockedServerCondition(server, server_locked, [&server, &cr] {
            auto ctx {server->RequireCurrentSyncContext()};
            ctx->SyncEntity(cr);
            return !cr->IsMoving();
        }));

        auto ctx {server->RequireCurrentSyncContext()};
        small_vector<ptr<ServerEntity>, 3> sync_entities {player, cr, map};
        ctx->SyncEntities(sync_entities);

        CHECK(cr->GetHex() == server_hex);
        CHECK(cr->GetHexOffset() == expected_offset);
        CHECK(test_connection->GetSentPacketCount() == 0);

        server->SwitchPlayerCritter(player, nullptr);
        cr->UnmarkIsForPlayer();
        server->CrMngr.DestroyCritter(cr);
    }

    SECTION("StopMoveNormalizesOffsetIntoPassableNeighbour")
    {
        auto test_connection {safe_alloc::make_shared<TestNetworkConnection>(server->Settings)};
        auto player {EntityLifecycleTests::CreateLoggedPlayer(server, test_connection, "StopMovePassableOffset")};

        auto loc {server->MapMngr.CreateLocation(fn("TestLocation"), vector<hstring> {fn("TestMap")})};
        auto destroy_loc {scope_exit([&server, &loc]() noexcept {
            safe_call([&server, &loc] {
                if (!loc->IsDestroyed()) {
                    server->RequireCurrentSyncContext()->SyncEntity(loc);
                    server->MapMngr.DestroyLocation(loc);
                }
            });
        })};

        auto map {loc->GetMapByIndex(0)};
        REQUIRE(static_cast<bool>(map));

        auto cr {server->CreateCritter(fn("TestCritter"), true)};
        mpos server_hex {20, 20};
        mpos passable_neighbour {server_hex};
        REQUIRE(GeometryHelper::MoveHexByDir(passable_neighbour, hdir::East, map->GetSize()));

        server->MapMngr.TransferToMap(cr, map, server_hex, mdir {}, std::nullopt);
        server->SwitchPlayerCritter(player, cr);
        REQUIRE(player->GetControlledCritter() == cr.get());
        REQUIRE(cr->GetPlayer() == player);
        REQUIRE(map->IsHexMovable(passable_neighbour));

        ipos32 full_offset {GeometryHelper::GetHexPos(passable_neighbour) - GeometryHelper::GetHexPos(server_hex)};
        ipos16 client_offset {numeric_cast<int16_t>(full_offset.x), numeric_cast<int16_t>(full_offset.y)};

        vector<mdir> move_steps {hdir::East, hdir::East, hdir::East};
        vector<uint16_t> control_steps {3};
        server->StartCritterMoving(cr, uint16_t {1}, move_steps, control_steps, ipos16 {}, player);
        REQUIRE(cr->IsMoving());

        test_connection->ResetSentPacketCount();
        SendStopCritterMove(test_connection, server, map->GetId(), cr->GetId(), server_hex, client_offset, mdir {});

        REQUIRE(EntityLifecycleTests::WaitForUnlockedServerCondition(server, server_locked, [&server, &cr] {
            auto ctx {server->RequireCurrentSyncContext()};
            ctx->SyncEntity(cr);
            return !cr->IsMoving();
        }));

        auto ctx {server->RequireCurrentSyncContext()};
        small_vector<ptr<ServerEntity>, 3> sync_entities {player, cr, map};
        ctx->SyncEntities(sync_entities);

        CHECK(cr->GetHex() == passable_neighbour);
        CHECK(cr->GetHexOffset() == ipos16 {});
        CHECK(test_connection->GetSentPacketCount() == 0);

        server->SwitchPlayerCritter(player, nullptr);
        cr->UnmarkIsForPlayer();
        server->CrMngr.DestroyCritter(cr);
    }
}

TEST_CASE("PlayerPreLoginRunsBeforeEveryRegistrationRoute", "[player][admission]")
{
    int32_t route {GENERATE(0, 1, 2, 3)};
    int32_t refusal {GENERATE(0, 1, 2, 3, 4)};
    CAPTURE(route, refusal);

    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    REQUIRE(EntityLifecycleTests::WaitForStart(server).empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    bool locked {true};
    auto unlock {scope_exit([&]() noexcept {
        if (locked) {
            safe_call([&server] { server->Unlock(); });
        }
    })};

    refcount_nptr<Player> existing {};
    ident_t existing_id {999999};
    nptr<ServerConnection> existing_connection {};

    if (route == 2) {
        existing = EntityLifecycleTests::CreateLoggedPlayer(server, "ExistingSession").hold_ref();
        existing_id = existing->GetId();
        existing_connection = existing->GetConnection();
    }

    auto candidate {CreatePreparedNotLoggedInPlayer(server, "RejectedSession").hold_ref()};
    auto connection {candidate->GetConnection()};

    if (route == 1) {
        auto stored {PropertiesSerializer::SaveToDocument(candidate->GetProperties(), nullptr, server->Hashes, *server)};
        server->DbStorage.Insert(server->Hashes.to_hashed_string("Players"), existing_id, stored);
    }

    auto before_ids {server->DbStorage.GetAllIntIds(server->Hashes.to_hashed_string("Players"))};
    size_t before_count {server->EntityMngr.GetPlayersCount()};
    size_t gate_calls {0};
    size_t login_calls {0};

    Entity::EventCallbackData gate {};
    gate.SubscriptionPtr = reinterpret_cast<uintptr_t>(&gate_calls);
    gate.HasExplicitResult = true;
    gate.Callback = [&](FuncCallData&) {
        gate_calls++;
        CHECK(candidate->GetId() == ident_t {});
        CHECK_FALSE(candidate->GetLoggedIn());

        if (refusal == 1) {
            connection->GracefulDisconnect();
        }
        else if (refusal == 2) {
            connection->HardDisconnect(DisconnectReason::ScriptRequest);
        }
        else if (refusal == 3) {
            connection->HardDisconnect(DisconnectReason::ScriptRequest);
            candidate->MarkAsDestroyed();
        }
        else if (refusal == 4) {
            candidate->MarkAsDestroying();
        }

        return refusal == 0 ? Entity::EventResult::StopChain : Entity::EventResult::ContinueChain;
    };

    server->OnPlayerPreLogin.Subscribe(std::move(gate));

    Entity::EventCallbackData logged_in {};
    logged_in.SubscriptionPtr = reinterpret_cast<uintptr_t>(&login_calls);
    logged_in.Callback = [&](FuncCallData&) {
        login_calls++;
        return Entity::EventResult::ContinueChain;
    };

    server->OnPlayerLogin.Subscribe(std::move(logged_in));
    auto unsubscribe {scope_exit([&]() noexcept {
        server->OnPlayerPreLogin.Unsubscribe(reinterpret_cast<uintptr_t>(&gate_calls));
        server->OnPlayerLogin.Unsubscribe(reinterpret_cast<uintptr_t>(&login_calls));
    })};

    auto login {[&]() {
        if (route == 0) {
            return server->LoginPlayerToNewRecord(candidate);
        }
        if (route == 3) {
            return server->LoginPlayerToTempSession(candidate);
        }

        return server->LoginPlayerToExistentRecord(candidate, existing_id);
    }};

    auto has_connection_count {[&](size_t count) { return server->GetHealthInfo().find(strex("Connections: {}\n", count).str()) != string::npos; }};

    if (refusal >= 3 && route == 0) {
        // Observe the occupied slot before destruction, so a stale initial zero cannot satisfy cleanup
        REQUIRE(EntityLifecycleTests::WaitForUnlockedServerCondition(server, locked, [&]() { return has_connection_count(before_count + 1); }, std::chrono::milliseconds {3000}));
        server->RequireCurrentSyncContext()->SyncEntity(candidate);
    }

    CHECK_THROWS_AS(login(), BaseEngineException);
    CHECK(gate_calls == 1);
    CHECK(login_calls == 0);
    CHECK(candidate->GetId() == ident_t {});
    CHECK(server->EntityMngr.GetPlayersCount() == before_count);
    CHECK(server->DbStorage.GetAllIntIds(server->Hashes.to_hashed_string("Players")) == before_ids);

    if (refusal >= 3 && route == 0) {
        CHECK(EntityLifecycleTests::WaitForUnlockedServerCondition(server, locked, [&]() { return has_connection_count(before_count); }, std::chrono::milliseconds {3000}));
    }

    if (existing) {
        CHECK(server->EntityMngr.GetPlayer(existing_id) == existing);
        CHECK(existing->GetConnection() == existing_connection);
        CHECK_FALSE(existing_connection->IsHardDisconnected());
        CHECK_FALSE(existing_connection->IsGracefulDisconnected());
    }
}

TEST_CASE("PlayerPreLoginAllowsReconnectWithoutDuplicatingTheCritter", "[player][admission]")
{
    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    REQUIRE(EntityLifecycleTests::WaitForStart(server).empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto original {EntityLifecycleTests::CreateLoggedPlayer(server, "ReconnectSession").hold_ref()};
    auto cr {server->CreateCritter(server->Hashes.to_hashed_string("TestCritter"), true)};
    server->SwitchPlayerCritter(original, cr);
    auto incoming {CreatePreparedNotLoggedInPlayer(server, "ReconnectSession").hold_ref()};
    auto incoming_connection {incoming->GetConnection()};
    size_t gate_calls {0};
    Entity::EventCallbackData gate {};
    gate.SubscriptionPtr = reinterpret_cast<uintptr_t>(&gate_calls);
    gate.Callback = [&](FuncCallData&) {
        gate_calls++;
        CHECK(original->GetControlledCritter() == cr);
        CHECK_FALSE(incoming->GetLoggedIn());
        return Entity::EventResult::ContinueChain;
    };

    server->OnPlayerPreLogin.Subscribe(std::move(gate));
    auto unsubscribe {scope_exit([&]() noexcept { server->OnPlayerPreLogin.Unsubscribe(reinterpret_cast<uintptr_t>(&gate_calls)); })};

    auto reconnected {server->LoginPlayerToExistentRecord(incoming, original->GetId())};
    CHECK(gate_calls == 1);
    CHECK(reconnected == original);
    CHECK(reconnected->GetConnection() == incoming_connection);
    CHECK(reconnected->GetControlledCritter() == cr);
    CHECK(server->EntityMngr.GetPlayersCount() == 1);
    CHECK(server->EntityMngr.GetCrittersCount() == 1);
    CHECK(server->EntityMngr.GetCritter(cr->GetId()) == cr);
    CHECK(incoming->IsDestroyed());
}

TEST_CASE("PlayerPreProcessChecksEachQueuedMessageBeforeReadingIt", "[player][admission]")
{
    int32_t refusal {GENERATE(0, 1, 2, 3)};
    CAPTURE(refusal);

    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    REQUIRE(EntityLifecycleTests::WaitForStart(server).empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    bool locked {true};
    auto unlock {scope_exit([&]() noexcept {
        if (locked) {
            safe_call([&server] { server->Unlock(); });
        }
    })};

    auto transport {safe_alloc::make_shared<TestNetworkConnection>(server->Settings)};
    auto player {EntityLifecycleTests::CreateLoggedPlayer(server, transport, "QueuedInput").hold_ref()};
    auto connection {player->GetConnection()};
    size_t gate_calls {0};
    size_t refused_unread {0};
    Entity::EventCallbackData gate {};
    gate.SubscriptionPtr = reinterpret_cast<uintptr_t>(&gate_calls);
    gate.HasExplicitResult = true;
    gate.Callback = [&](FuncCallData&) {
        gate_calls++;

        if (gate_calls != 2) {
            return Entity::EventResult::ContinueChain;
        }

        refused_unread = ServerConnection::InBufAccessor {connection}->GetBufferedUnreadSize();

        if (refusal == 1) {
            connection->GracefulDisconnect();
        }
        else if (refusal == 2) {
            connection->HardDisconnect(DisconnectReason::ScriptRequest);
        }
        else if (refusal == 3) {
            connection->HardDisconnect(DisconnectReason::ScriptRequest);
            player->MarkAsDestroyed();
            server->EntityMngr.UnregisterPlayer(player);
        }

        return refusal == 0 ? Entity::EventResult::StopChain : Entity::EventResult::ContinueChain;
    };

    server->OnPlayerPreProcess.Subscribe(std::move(gate));
    auto unsubscribe {scope_exit([&]() noexcept { server->OnPlayerPreProcess.Unsubscribe(reinterpret_cast<uintptr_t>(&gate_calls)); })};

    server->Unlock();
    locked = false;
    coarse_sleep(std::chrono::milliseconds {25});
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    locked = true;
    server->RequireCurrentSyncContext()->SyncEntity(player);
    CHECK(gate_calls == 0);

    NetOutBuffer messages {256};

    for (int32_t i {0}; i < 3; i++) {
        messages.StartMsg(NetMessage::Ping);
        messages.Write<bool>(true);
        messages.Write<int64_t>(0);
        messages.EndMsg();
    }

    size_t one_message_size {messages.GetData().size() / 3};
    transport->Receive(messages.GetData());
    REQUIRE(EntityLifecycleTests::WaitForUnlockedServerCondition(server, locked, [&]() { return gate_calls >= 2; }));
    CHECK(gate_calls == 2);

    if (!player->IsDestroyed()) {
        server->RequireCurrentSyncContext()->SyncEntity(player);
    }

    CHECK(refused_unread == one_message_size * 2);
}

TEST_CASE("PlayerMalformedPingDisconnectsOnlyThatPlayerWithoutExceptionReport", "[player][admission]")
{
    // A ping body is the answer flag and the sender clock; the sizes cover a missing flag, a clock cut short (the
    // frame read in the field is the flag alone) and bytes left over after the clock
    size_t ping_body_size {GENERATE(size_t {0}, size_t {1}, size_t {5}, size_t {10})};
    CAPTURE(ping_body_size);

    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    REQUIRE(EntityLifecycleTests::WaitForStart(server).empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    bool locked {true};
    auto unlock {scope_exit([&]() noexcept {
        if (locked) {
            safe_call([&server] { server->Unlock(); });
        }
    })};

    auto previous_exception_callback {exceptions::get_callback()};
    std::atomic_int exception_reports {};
    exceptions::set_callback([&exception_reports](string_view, const stack_trace::catched_data&, bool) { exception_reports.fetch_add(1); });
    auto restore_exception_callback {scope_exit([previous = std::move(previous_exception_callback)]() mutable noexcept { exceptions::set_callback(std::move(previous)); })};

    auto faulty_transport {safe_alloc::make_shared<TestNetworkConnection>(server->Settings)};
    auto live_transport {safe_alloc::make_shared<TestNetworkConnection>(server->Settings)};
    auto faulty_player {EntityLifecycleTests::CreateLoggedPlayer(server, faulty_transport, "FaultyPing").hold_ref()};
    auto live_player {EntityLifecycleTests::CreateLoggedPlayer(server, live_transport, "LivePing").hold_ref()};
    auto faulty_connection {faulty_player->GetConnection()};
    auto live_connection {live_player->GetConnection()};

    auto make_ping {[](optional<size_t> body_size) {
        NetOutBuffer packet {64};
        packet.StartMsg(NetMessage::Ping);

        if (body_size) {
            vector<uint8_t> body {vector<uint8_t>(*body_size)};
            packet.Push(body);
        }
        else {
            packet.Write(false);
            packet.Write(nanotime::now().milliseconds());
        }

        packet.EndMsg();

        const_span<uint8_t> data {packet.GetData()};
        return vector<uint8_t>(data.begin(), data.end());
    }};

    // Each answered ping ends with a time sync, which only a processed ping produces
    auto wait_for_time_syncs {[](ptr<TestNetworkConnection> transport, size_t expected_count) {
        for (int32_t i {0}; i < 400; i++) {
            if (transport->GetSentMessageCount(NetMessage::TimeSync) >= expected_count) {
                return true;
            }

            coarse_sleep(std::chrono::milliseconds {5});
        }

        return false;
    }};

    server->Unlock();
    locked = false;

    live_transport->Receive(make_ping({}));
    REQUIRE(wait_for_time_syncs(live_transport, 1));

    faulty_transport->Receive(make_ping(ping_body_size));
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    locked = true;
    REQUIRE(EntityLifecycleTests::WaitForUnlockedServerCondition(server, locked, [&]() { return faulty_player->IsDestroyed(); }));

    CHECK(exception_reports.load() == 0);
    CHECK(faulty_connection->IsHardDisconnected());
    CHECK_FALSE(live_connection->IsHardDisconnected());
    CHECK_FALSE(live_player->IsDestroyed());
    CHECK(server->EntityMngr.GetPlayersCount() == 1);

    server->Unlock();
    locked = false;

    live_transport->Receive(make_ping({}));
    CHECK(wait_for_time_syncs(live_transport, 2));
    CHECK(exception_reports.load() == 0);
}

TEST_CASE("CritterRestoresOnItsStoredMap", "[player][persistence]")
{
    int32_t scenario {GENERATE(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11)};
    bool for_player {GENERATE(false, true)};
    CAPTURE(scenario, for_player);

    if (scenario == 2 && FO_PERSISTENT_CRITTER_POSITION == 0) {
        SKIP("The stored critter position is not persisted in this build");
    }

    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    REQUIRE(EntityLifecycleTests::WaitForStart(server).empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
    auto hash {[&](string_view value) { return server->Hashes.to_hashed_string(value); }};
    auto stored_map_id {[&](ident_t critter_id) {
        auto record {Server_Game_DbGetRecord(server, hash("Critters"), critter_id)};
        auto map_id_field {record.find("MapId")};
        return map_id_field != record.end() ? map_id_field->second : string {};
    }};

    auto loc {server->MapMngr.CreateLocation(hash("TestLocation"), vector<hstring> {hash("TestMap")})};
    auto map {loc->GetMapByIndex(0)};
    REQUIRE(map);
    auto cr {server->CreateCritter(hash("TestCritter"), for_player)};
    cr->SetLookDistance(10);
    auto item {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(hash("TestItem"), nullptr), true)};
    ident_t cr_id {cr->GetId()};
    ident_t item_id {item->GetId()};
    ident_t map_id {map->GetId()};
    mpos saved_hex {20, 20};
    mdir saved_dir {hdir::East};
    server->MapMngr.TransferToMap(cr, map, saved_hex, saved_dir, std::nullopt);
    server->EntityMngr.MakePersistent(loc, true, true);
    server->EntityMngr.MakePersistent(cr, true, true);
    server->DbStorage.WaitCommitChanges();
    CHECK(stored_map_id(cr_id) == strex("{}", map_id).str());
    server->UnloadCritter(cr);
    server->DbStorage.WaitCommitChanges();
    REQUIRE_FALSE(server->EntityMngr.GetCritter(cr_id));
    CHECK(stored_map_id(cr_id) == strex("{}", map_id).str());

    if (scenario == 1) {
        auto other_loc {server->MapMngr.CreateLocation(hash("TestLocation"), vector<hstring> {hash("TestMap")})};
        map = other_loc->GetMapByIndex(0);
        REQUIRE(map);
    }
    else if (scenario == 2) {
        auto props {server->GetProtoCritter(hash("TestCritter"))->GetProperties()->Copy()};
        CritterProperties(props).SetHex(mpos {200, 200});
        auto doc {PropertiesSerializer::SaveToDocument(&props, nullptr, server->Hashes, *server)};
        server->DbStorage.Update(hash("Critters"), cr_id, "Hex", doc["Hex"]);
    }

    refcount_nptr<Critter> observer {};
    refcount_nptr<Map> destination {};

    if (scenario >= 9) {
        auto other_loc {server->MapMngr.CreateLocation(hash("TestLocation"), vector<hstring> {hash("TestMap")})};
        destination = other_loc->GetMapByIndex(0).try_hold_ref();
        REQUIRE(destination);
    }

    if (scenario == 0 || scenario == 8) {
        observer = server->CreateCritter(hash("TestCritter"), false).hold_ref();
        // Without the stored position the restored critter stands at the default hex
        server->MapMngr.TransferToMap(observer, map, FO_PERSISTENT_CRITTER_POSITION != 0 ? mpos {21, 20} : mpos {1, 0}, mdir {}, std::nullopt);
    }

    vector<string> order {};
    refcount_nptr<Critter> visibility_owner {};
    Entity::EventCallbackData preload {};
    preload.SubscriptionPtr = reinterpret_cast<uintptr_t>(&order);
    preload.HasExplicitResult = true;
    preload.Callback = [&](FuncCallData&) {
        order.emplace_back("pre");
        auto restored {server->EntityMngr.GetCritter(cr_id)};
        REQUIRE(restored);
        CHECK(restored->GetControlledByPlayer() == for_player);
        CHECK(restored->GetMapId() == ident_t {});
        CHECK(restored->GetInvItems().size() == 1);

        if (scenario == 4) {
            if (for_player) {
                restored->UnmarkIsForPlayer();
            }

            server->CrMngr.DestroyCritter(restored);
        }

        return scenario == 3 ? Entity::EventResult::StopChain : Entity::EventResult::ContinueChain;
    };

    server->OnCritterPreLoad.Subscribe(std::move(preload));

    Entity::EventCallbackData entered {};
    entered.SubscriptionPtr = reinterpret_cast<uintptr_t>(&order);
    entered.Callback = [&](FuncCallData&) {
        auto restored {server->EntityMngr.GetCritter(cr_id)};
        REQUIRE(restored);

        if (restored->GetMapId() != map_id) {
            return Entity::EventResult::ContinueChain;
        }

        order.emplace_back("in");
        CHECK(restored->GetMapId() == map_id);
        CHECK(map->GetCritter(cr_id) == restored);
        CHECK(restored->IsExplicitlyPersistent());
        CHECK_FALSE(restored->IsInitCalled());

        if (scenario == 7) {
            if (for_player) {
                restored->UnmarkIsForPlayer();
            }

            server->CrMngr.DestroyCritter(restored);
        }
        else if (scenario == 9) {
            server->MapMngr.TransferToMap(restored, destination, mpos {30, 30}, mdir {}, std::nullopt);
        }

        return Entity::EventResult::ContinueChain;
    };

    server->OnMapCritterIn.Subscribe(std::move(entered));

    Entity::EventCallbackData init {};
    init.SubscriptionPtr = reinterpret_cast<uintptr_t>(&order);
    init.Callback = [&](FuncCallData&) {
        order.emplace_back("init");
        refcount_nptr<Critter> restored {server->EntityMngr.GetCritter(cr_id)};
        REQUIRE(restored);
        nptr<Map> expected_map {map};

        if (scenario == 9) {
            expected_map = destination;
        }

        CHECK(restored->GetMapId() == expected_map->GetId());
        CHECK(expected_map->GetCritter(cr_id) == restored);

        if (observer) {
            CHECK(restored->GetLookDistance() == 10);
            visibility_owner = restored;
            Entity::EventCallbackData appeared {};
            appeared.SubscriptionPtr = reinterpret_cast<uintptr_t>(&order);
            appeared.Callback = [&](FuncCallData&) {
                order.emplace_back("visible");
                CHECK(visibility_owner->IsInitCalled());

                if (scenario == 8) {
                    if (for_player) {
                        visibility_owner->UnmarkIsForPlayer();
                    }

                    server->CrMngr.DestroyCritter(visibility_owner);
                }

                return Entity::EventResult::ContinueChain;
            };

            restored->OnCritterAppeared.Subscribe(std::move(appeared));
        }

        if (scenario == 5) {
            if (for_player) {
                restored->UnmarkIsForPlayer();
            }

            server->CrMngr.DestroyCritter(restored);
        }
        else if (scenario == 10) {
            server->MapMngr.TransferToMap(restored, destination, mpos {30, 30}, mdir {}, std::nullopt);
        }

        return Entity::EventResult::ContinueChain;
    };

    server->OnCritterInit.Subscribe(std::move(init));

    Entity::EventCallbackData load {};
    load.SubscriptionPtr = reinterpret_cast<uintptr_t>(&order);
    load.Callback = [&](FuncCallData&) {
        order.emplace_back("load");
        auto restored {server->EntityMngr.GetCritter(cr_id)};
        REQUIRE(restored);
        nptr<Map> expected_map {map};

        if (scenario == 9 || scenario == 10) {
            expected_map = destination;
        }

        CHECK(restored->GetMapId() == expected_map->GetId());
        CHECK(expected_map->GetCritter(cr_id) == restored);

        if (scenario == 6) {
            if (for_player) {
                restored->UnmarkIsForPlayer();
            }

            server->CrMngr.DestroyCritter(restored);
        }
        else if (scenario == 11) {
            server->MapMngr.TransferToMap(restored, destination, mpos {30, 30}, mdir {}, std::nullopt);
        }

        return Entity::EventResult::ContinueChain;
    };

    server->OnCritterLoad.Subscribe(std::move(load));
    auto unsubscribe {scope_exit([&]() noexcept {
        if (visibility_owner && !visibility_owner->IsDestroyed()) {
            visibility_owner->OnCritterAppeared.Unsubscribe(reinterpret_cast<uintptr_t>(&order));
        }

        server->OnMapCritterIn.Unsubscribe(reinterpret_cast<uintptr_t>(&order));
        server->OnCritterPreLoad.Unsubscribe(reinterpret_cast<uintptr_t>(&order));
        server->OnCritterInit.Unsubscribe(reinterpret_cast<uintptr_t>(&order));
        server->OnCritterLoad.Unsubscribe(reinterpret_cast<uintptr_t>(&order));
    })};

    if (scenario == 0) {
        auto restored {server->LoadCritter(cr_id, for_player, map)};
        CHECK(restored->GetId() == cr_id);
        CHECK(restored->GetMapId() == map_id);
        CHECK(restored->GetHex() == (FO_PERSISTENT_CRITTER_POSITION != 0 ? saved_hex : mpos {}));
        CHECK(restored->GetDir() == (FO_PERSISTENT_CRITTER_POSITION != 0 ? saved_dir : mdir {}));
        CHECK(restored->GetControlledByPlayer() == for_player);
        CHECK_FALSE(restored->GetRawOffMapGroup());
        CHECK(restored->GetInvItems().size() == 1);
        CHECK(server->EntityMngr.GetItem(item_id));

        // Map::AddCritter buckets by the controlled flag observed at add time
        span<ptr<Critter>> player_critters {map->GetPlayerCritters()};
        span<ptr<Critter>> npc_critters {map->GetNonPlayerCritters()};
        CHECK((std::ranges::find(player_critters, restored) != player_critters.end()) == for_player);
        CHECK((std::ranges::find(npc_critters, restored) != npc_critters.end()) == !for_player);

        // MapManager::AddCritterToMap persists the id only for non-player critters and keeps it unique
        CHECK(std::ranges::count(map->GetCritterIds(), cr_id) == (for_player ? 0 : 1));

        CHECK_THROWS_AS(server->LoadCritter(cr_id, for_player, map), GenericException);
        CHECK(map->GetCritters().size() == 2);
    }
    else if (scenario >= 9) {
        CHECK_THROWS_WITH(server->LoadCritter(cr_id, for_player, map), Catch::Matchers::ContainsSubstring("Critter load event moved the restored critter"));
        auto restored {server->EntityMngr.GetCritter(cr_id)};
        REQUIRE(restored);
        CHECK(restored->GetMapId() == destination->GetId());
        CHECK(restored->GetHex() == mpos {30, 30});
        CHECK(destination->GetCritter(cr_id) == restored);
        CHECK_FALSE(map->GetCritter(cr_id));
        CHECK(restored->GetInvItems().size() == 1);
        CHECK(server->EntityMngr.GetItem(item_id));
        CHECK(server->DbStorage.Valid(hash("Critters"), cr_id));
        CHECK(stored_map_id(cr_id) == strex("{}", destination->GetId()).str());
    }
    else {
        CHECK_THROWS_AS(server->LoadCritter(cr_id, for_player, map), GenericException);
        CHECK_FALSE(server->EntityMngr.GetCritter(cr_id));
        CHECK_FALSE(server->EntityMngr.GetItem(item_id));
        CHECK_FALSE(map->GetCritter(cr_id));

        if (scenario <= 3) {
            CHECK(server->DbStorage.Valid(hash("Critters"), cr_id));
            CHECK(server->DbStorage.Valid(hash("Items"), item_id));
            CHECK(stored_map_id(cr_id) == strex("{}", map_id).str());
        }
        else {
            CHECK_FALSE(server->DbStorage.Valid(hash("Critters"), cr_id));
        }
    }

    vector<vector<string>> expected_orders {
        {"pre", "in", "init", "visible", "load"},
        {"pre"},
        {"pre"},
        {"pre"},
        {"pre"},
        {"pre", "in", "init"},
        {"pre", "in", "init", "load"},
        {"pre", "in"},
        {"pre", "in", "init", "visible"},
        {"pre", "in", "init", "load"},
        {"pre", "in", "init", "load"},
        {"pre", "in", "init", "load"},
    };
    CHECK(order == expected_orders[numeric_cast<size_t>(scenario)]);
}

TEST_CASE("LoadedCritterVisibilityStopsAfterItemCallbackDestroysIt", "[player][persistence]")
{
    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    REQUIRE(EntityLifecycleTests::WaitForStart(server).empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
    auto hash {[&](string_view value) { return server->Hashes.to_hashed_string(value); }};

    auto loc {server->MapMngr.CreateLocation(hash("TestLocation"), vector<hstring> {hash("TestMap")})};
    auto map {loc->GetMapByIndex(0)};
    REQUIRE(map);
    auto cr {server->CreateCritter(hash("TestCritter"), false)};
    cr->SetLookDistance(10);
    // Without the stored position the critter is restored at the default hex, so the items stay next to it
    mpos base_hex {FO_PERSISTENT_CRITTER_POSITION != 0 ? mpos {20, 20} : mpos {}};
    server->MapMngr.TransferToMap(cr, map, base_hex, mdir {}, std::nullopt);
    server->EntityMngr.MakePersistent(loc, true, true);
    server->EntityMngr.MakePersistent(cr, true, true);
    auto first_item {server->ItemMngr.CreateItemOnHex(map, mpos {static_cast<mcoord_t>(base_hex.x + 1), base_hex.y}, mdir {}, hash("TestItem"), nullptr)};
    auto second_item {server->ItemMngr.CreateItemOnHex(map, mpos {static_cast<mcoord_t>(base_hex.x + 2), base_hex.y}, mdir {}, hash("TestItem"), nullptr)};
    REQUIRE(map->GetItems().size() == 2);
    REQUIRE(cr->CanSeeItemOnMap(first_item));
    REQUIRE(cr->CanSeeItemOnMap(second_item));
    ident_t cr_id {cr->GetId()};
    server->UnloadCritter(cr);

    size_t visible_items {0};
    refcount_nptr<Critter> restored {};
    Entity::EventCallbackData init {};
    init.SubscriptionPtr = reinterpret_cast<uintptr_t>(&visible_items);
    init.Callback = [&](FuncCallData&) {
        restored = server->EntityMngr.GetCritter(cr_id);
        REQUIRE(restored);
        Entity::EventCallbackData appeared {};
        appeared.SubscriptionPtr = reinterpret_cast<uintptr_t>(&visible_items);
        appeared.Callback = [&](FuncCallData&) {
            visible_items++;
            server->CrMngr.DestroyCritter(restored);
            return Entity::EventResult::ContinueChain;
        };

        restored->OnItemOnMapAppeared.Subscribe(std::move(appeared));
        return Entity::EventResult::ContinueChain;
    };

    server->OnCritterInit.Subscribe(std::move(init));
    auto unsubscribe {scope_exit([&]() noexcept {
        server->OnCritterInit.Unsubscribe(reinterpret_cast<uintptr_t>(&visible_items));

        if (restored && !restored->IsDestroyed()) {
            restored->OnItemOnMapAppeared.Unsubscribe(reinterpret_cast<uintptr_t>(&visible_items));
        }
    })};

    CHECK_THROWS_WITH(server->LoadCritter(cr_id, false, map), Catch::Matchers::ContainsSubstring("Critter destroyed during loading"));
    CHECK(visible_items == 1);
    REQUIRE(restored);
    CHECK(restored->IsDestroyed());
    CHECK_FALSE(server->EntityMngr.GetCritter(cr_id));
    CHECK(map->GetItems().size() == 2);
}

TEST_CASE("CritterExplicitPersistenceRelease", "[persistence][entity]")
{
    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    REQUIRE(EntityLifecycleTests::WaitForStart(server).empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
    auto hash {[&](string_view name) { return server->Hashes.to_hashed_string(name); }};

    auto loc {server->MapMngr.CreateLocation(hash("TestLocation"), vector<hstring> {hash("TestMap")})};
    auto map {loc->GetMapByIndex(0)};
    REQUIRE(map);
    auto cr {server->CreateCritter(hash("TestCritter"), false)};
    auto item {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(hash("TestItem"), nullptr), true)};
    ident_t cr_id {cr->GetId()};
    ident_t item_id {item->GetId()};
    server->MapMngr.TransferToMap(cr, map, mpos {20, 20}, mdir {}, std::nullopt);

    SECTION("PersistentCurrentMapKeepsRecordsAndExplicitDescendant")
    {
        server->EntityMngr.MakePersistent(loc, true, true);
        server->EntityMngr.MakePersistent(cr, true, true);
        server->EntityMngr.MakePersistent(item, true, true);
        REQUIRE(cr->IsExplicitlyPersistent());
        REQUIRE(item->IsExplicitlyPersistent());

        Server_Critter_ReleaseExplicitPersistence(cr, map);
        Server_Critter_ReleaseExplicitPersistence(cr, map);
        server->DbStorage.WaitCommitChanges();
        CHECK_FALSE(cr->IsExplicitlyPersistent());
        CHECK(cr->IsPersistent());
        CHECK(item->IsPersistent());
        CHECK(item->IsExplicitlyPersistent());
        CHECK(server->DbStorage.Valid(hash("Critters"), cr_id));
        CHECK(server->DbStorage.Valid(hash("Items"), item_id));
        CHECK(cr->GetMapId() == map->GetId());
        CHECK(map->GetCritter(cr_id) == cr);
    }

    SECTION("TemporaryCurrentMapDemotesOnlyTheReleasedTree")
    {
        auto other_cr {server->CreateCritter(hash("TestCritter"), false)};
        server->MapMngr.TransferToMap(other_cr, map, mpos {25, 25}, mdir {}, std::nullopt);
        server->EntityMngr.MakePersistent(cr, true, true);
        server->EntityMngr.MakePersistent(other_cr, true, true);
        REQUIRE_FALSE(map->IsPersistent());
        REQUIRE(item->IsPersistent());
        REQUIRE_FALSE(item->IsExplicitlyPersistent());

        Server_Critter_ReleaseExplicitPersistence(cr, map);
        Server_Critter_ReleaseExplicitPersistence(cr, map);
        server->DbStorage.WaitCommitChanges();
        CHECK_FALSE(cr->IsExplicitlyPersistent());
        CHECK_FALSE(cr->IsPersistent());
        CHECK_FALSE(item->IsPersistent());
        CHECK_FALSE(server->DbStorage.Valid(hash("Critters"), cr_id));
        CHECK_FALSE(server->DbStorage.Valid(hash("Items"), item_id));
        CHECK(server->EntityMngr.GetCritter(cr_id) == cr);
        CHECK(server->EntityMngr.GetItem(item_id) == item);
        CHECK(cr->GetMapId() == map->GetId());
        CHECK(map->GetCritter(cr_id) == cr);
        CHECK(other_cr->IsExplicitlyPersistent());
        CHECK(other_cr->IsPersistent());
        CHECK(server->DbStorage.Valid(hash("Critters"), other_cr->GetId()));
        CHECK(map->GetCritterIds() == vector<ident_t> {other_cr->GetId()});
    }

    SECTION("TemporaryMapRejectsIndependentExplicitDescendantWithoutMutation")
    {
        server->EntityMngr.MakePersistent(cr, true, true);
        server->EntityMngr.MakePersistent(item, true, true);
        auto before_cr {Server_Game_DbGetRecord(server, hash("Critters"), cr_id)};
        auto before_item {Server_Game_DbGetRecord(server, hash("Items"), item_id)};

        CHECK_THROWS_WITH(Server_Critter_ReleaseExplicitPersistence(cr, map), Catch::Matchers::ContainsSubstring("independently persistent descendant"));
        server->DbStorage.WaitCommitChanges();
        CHECK(cr->IsExplicitlyPersistent());
        CHECK(cr->IsPersistent());
        CHECK(item->IsExplicitlyPersistent());
        CHECK(item->IsPersistent());
        CHECK(Server_Game_DbGetRecord(server, hash("Critters"), cr_id) == before_cr);
        CHECK(Server_Game_DbGetRecord(server, hash("Items"), item_id) == before_item);
        CHECK(map->GetCritter(cr_id) == cr);
    }

    SECTION("WrongMapRejectsWithoutMutation")
    {
        server->EntityMngr.MakePersistent(cr, true, true);
        auto other_loc {server->MapMngr.CreateLocation(hash("TestLocation"), vector<hstring> {hash("TestMap")})};
        auto other_map {other_loc->GetMapByIndex(0)};
        REQUIRE(other_map);
        auto before {Server_Game_DbGetRecord(server, hash("Critters"), cr_id)};

        CHECK_THROWS_WITH(Server_Critter_ReleaseExplicitPersistence(cr, other_map), Catch::Matchers::ContainsSubstring("actual current map"));
        CHECK(cr->IsExplicitlyPersistent());
        CHECK(cr->IsPersistent());
        CHECK(item->IsPersistent());
        CHECK(map->GetCritter(cr_id) == cr);
        CHECK(Server_Game_DbGetRecord(server, hash("Critters"), cr_id) == before);
    }

    SECTION("OffMapCritterRejectsWithoutMapFallback")
    {
        server->EntityMngr.MakePersistent(cr, true, true);
        server->MapMngr.TransferOffMap(cr, {});
        auto before {Server_Game_DbGetRecord(server, hash("Critters"), cr_id)};

        CHECK_THROWS_WITH(Server_Critter_ReleaseExplicitPersistence(cr, map), Catch::Matchers::ContainsSubstring("actual current map"));
        CHECK(cr->IsExplicitlyPersistent());
        CHECK(cr->IsPersistent());
        CHECK(item->IsPersistent());
        CHECK_FALSE(cr->GetMapId());
        CHECK(Server_Game_DbGetRecord(server, hash("Critters"), cr_id) == before);
    }

    SECTION("MissingMapCoverIsNotRepaired")
    {
        server->EntityMngr.MakePersistent(loc, true, true);
        server->EntityMngr.MakePersistent(cr, true, true);
        auto before {Server_Game_DbGetRecord(server, hash("Critters"), cr_id)};

        auto ctx {server->RequireCurrentSyncContext()};
        small_vector<ptr<ServerEntity>, 1> cr_only {cr};
        ctx->SyncEntities(cr_only);
        CHECK_THROWS_WITH(Server_Critter_ReleaseExplicitPersistence(cr, map), Catch::Matchers::ContainsSubstring("Entity access without sync"));
        small_vector<ptr<ServerEntity>, 4> full_cover {loc, map, cr, item};
        ctx->SyncEntities(full_cover);

        CHECK(cr->IsExplicitlyPersistent());
        CHECK(cr->IsPersistent());
        CHECK(item->IsPersistent());
        CHECK(Server_Game_DbGetRecord(server, hash("Critters"), cr_id) == before);
    }

    SECTION("PropertyCallbackRelocationIsRetainedAndSignalsIncompleteRelease")
    {
        auto destination_loc {server->MapMngr.CreateLocation(hash("TestLocation"), vector<hstring> {hash("TestMap")})};
        auto destination {destination_loc->GetMapByIndex(0)};
        REQUIRE(destination);
        server->EntityMngr.MakePersistent(loc, true, true);
        server->EntityMngr.MakePersistent(destination_loc, true, true);
        server->EntityMngr.MakePersistent(cr, true, true);
        auto prop {cr->GetProperties()->GetRegistrar()->FindProperty("ExplicitlyPersistent")};
        REQUIRE(prop);
        prop->AddPostSetter([cr_id, destination, server_ptr = server.as_ptr()](nptr<Entity> entity, ptr<const Property>) mutable {
            if (entity->GetId() == cr_id) {
                auto body {entity.dyn_cast<Critter>()};
                REQUIRE(body);
                server_ptr->MapMngr.TransferToMap(body, destination, mpos {30, 30}, mdir {}, std::nullopt);
            }
        });

        CHECK_THROWS_WITH(Server_Critter_ReleaseExplicitPersistence(cr, map), Catch::Matchers::ContainsSubstring("callback changed the actual current map"));
        CHECK_FALSE(cr->IsExplicitlyPersistent());
        CHECK(cr->GetMapId() == destination->GetId());
        CHECK(destination->GetCritter(cr_id) == cr);
        CHECK_FALSE(map->GetCritter(cr_id));
        CHECK(cr->IsPersistent());
        CHECK(item->IsPersistent());
        CHECK(server->DbStorage.Valid(hash("Critters"), cr_id));
    }

    SECTION("PropertyCallbackDestructionIsRetainedWithoutStaleAccess")
    {
        server->EntityMngr.MakePersistent(loc, true, true);
        server->EntityMngr.MakePersistent(cr, true, true);
        auto retained {cr.hold_ref()};
        auto prop {cr->GetProperties()->GetRegistrar()->FindProperty("ExplicitlyPersistent")};
        REQUIRE(prop);
        prop->AddPostSetter([cr_id, server_ptr = server.as_ptr()](nptr<Entity> entity, ptr<const Property>) mutable {
            if (entity->GetId() == cr_id) {
                auto body {entity.dyn_cast<Critter>()};
                REQUIRE(body);
                server_ptr->CrMngr.DestroyCritter(body);
            }
        });

        CHECK_THROWS_WITH(Server_Critter_ReleaseExplicitPersistence(cr, map), Catch::Matchers::ContainsSubstring("callback ended an entity lifetime"));
        CHECK(retained->IsDestroyed());
        CHECK_FALSE(server->EntityMngr.GetCritter(cr_id));
        CHECK_FALSE(map->GetCritter(cr_id));
        CHECK_FALSE(server->DbStorage.Valid(hash("Critters"), cr_id));
        CHECK_FALSE(server->DbStorage.Valid(hash("Items"), item_id));
    }

    SECTION("PropertyCallbackMayDestroyTheCurrentMapWithoutStaleAccess")
    {
        server->EntityMngr.MakePersistent(loc, true, true);
        server->EntityMngr.MakePersistent(cr, true, true);
        auto retained_cr {cr.hold_ref()};
        auto retained_map {map.hold_ref()};
        ident_t map_id {map->GetId()};
        auto prop {cr->GetProperties()->GetRegistrar()->FindProperty("ExplicitlyPersistent")};
        REQUIRE(prop);
        prop->AddPostSetter([cr_id, map, server_ptr = server.as_ptr()](nptr<Entity> entity, ptr<const Property>) mutable {
            if (entity->GetId() == cr_id) {
                server_ptr->MapMngr.DestroyMap(map);
            }
        });

        CHECK_THROWS_WITH(Server_Critter_ReleaseExplicitPersistence(cr, map), Catch::Matchers::ContainsSubstring("callback ended an entity lifetime"));
        CHECK(retained_cr->IsDestroyed());
        CHECK(retained_map->IsDestroyed());
        CHECK_FALSE(server->EntityMngr.GetMap(map_id));
        CHECK_FALSE(server->EntityMngr.GetCritter(cr_id));
        CHECK_FALSE(server->EntityMngr.GetItem(item_id));
        CHECK_FALSE(server->DbStorage.Valid(hash("Critters"), cr_id));
        CHECK_FALSE(server->DbStorage.Valid(hash("Items"), item_id));
    }

    SECTION("PostSetterCannotSilentlyKeepTheExplicitRequest")
    {
        server->EntityMngr.MakePersistent(cr, true, true);
        auto prop {cr->GetProperties()->GetRegistrar()->FindProperty("ExplicitlyPersistent")};
        REQUIRE(prop);
        bool restored {};
        prop->AddPostSetter([cr, cr_id, &restored, server_ptr = server.as_ptr()](nptr<Entity> entity, ptr<const Property>) mutable {
            if (entity->GetId() == cr_id && !restored) {
                restored = true;
                server_ptr->EntityMngr.MakePersistent(cr, true, true);
            }
        });

        CHECK_THROWS_WITH(Server_Critter_ReleaseExplicitPersistence(cr, map), Catch::Matchers::ContainsSubstring("callback retained the explicit request"));
        CHECK(restored);
        CHECK(cr->IsExplicitlyPersistent());
        CHECK(cr->IsPersistent());
        CHECK(item->IsPersistent());
        CHECK(server->DbStorage.Valid(hash("Critters"), cr_id));
        CHECK(server->DbStorage.Valid(hash("Items"), item_id));
    }
}

#if FO_DATABASE_JSON
TEST_CASE("CritterExplicitPersistenceReleaseSurvivesHolderRestart", "[persistence][entity]")
{
    string storage_dir {strex(BakerTests::GetTestCacheDir()).combine_path("explicit_release_json").str()};
    REQUIRE_FALSE(fs::exists(storage_dir));
    bool created {fs::create_directories(storage_dir)};
    REQUIRE(created);
    auto cleanup_storage {scope_exit([storage_dir]() noexcept { (void)fs::remove_dir_tree(storage_dir); })};
    string storage_option {strex("JSON {}", storage_dir).str()};
    ident_t map_id {};
    ident_t cr_id {};
    ident_t item_id {};

    {
        auto settings {EntityLifecycleTests::MakeSettings()};
        BakerTests::OverrideSetting(settings.Server.DbStorage, storage_option);
        auto server {EntityLifecycleTests::MakeServerEngine(settings)};
        auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
        REQUIRE(EntityLifecycleTests::WaitForStart(server).empty());
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
        auto hash {[&](string_view name) { return server->Hashes.to_hashed_string(name); }};

        auto loc {server->MapMngr.CreateLocation(hash("TestLocation"), vector<hstring> {hash("TestMap")})};
        auto map {loc->GetMapByIndex(0)};
        REQUIRE(map);
        auto cr {server->CreateCritter(hash("TestCritter"), false)};
        auto item {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(hash("TestItem"), nullptr), true)};
        server->MapMngr.TransferToMap(cr, map, mpos {20, 20}, mdir {}, std::nullopt);
        server->EntityMngr.MakePersistent(loc, true, true);
        server->EntityMngr.MakePersistent(cr, true, true);
        map_id = map->GetId();
        cr_id = cr->GetId();
        item_id = item->GetId();

        Server_Critter_ReleaseExplicitPersistence(cr, map);
        server->DbStorage.WaitCommitChanges();
        REQUIRE_FALSE(cr->IsExplicitlyPersistent());
        REQUIRE(cr->IsPersistent());
    }

    {
        auto settings {EntityLifecycleTests::MakeSettings()};
        BakerTests::OverrideSetting(settings.Server.DbStorage, storage_option);
        auto server {EntityLifecycleTests::MakeServerEngine(settings)};
        auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
        REQUIRE(EntityLifecycleTests::WaitForStart(server).empty());
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
        auto map {server->EntityMngr.GetMap(map_id)};
        auto cr {server->EntityMngr.GetCritter(cr_id)};
        auto item {server->EntityMngr.GetItem(item_id)};
        REQUIRE(map);
        REQUIRE(cr);
        REQUIRE(item);
        small_vector<ptr<ServerEntity>, 3> cover {map, cr, item};
        server->RequireCurrentSyncContext()->SyncEntities(cover);

        CHECK(cr->GetMapId() == map_id);
        CHECK(map->GetCritter(cr_id) == cr);
        CHECK(cr->IsPersistent());
        CHECK_FALSE(cr->IsExplicitlyPersistent());
        CHECK(item->IsPersistent());
        REQUIRE(cr->GetInvItems().size() == 1);
        CHECK(cr->GetInvItems().front()->GetId() == item_id);
        Server_Critter_ReleaseExplicitPersistence(cr, map);
        CHECK(cr->IsPersistent());
    }

    bool removed {fs::remove_dir_tree(storage_dir)};
    CHECK(removed);
    CHECK_FALSE(fs::exists(storage_dir));
}
#endif

TEST_CASE("MakePersistentPropertyCallbackDestruction", "[persistence][entity]")
{
    bool persistent {GENERATE(true, false)};
    CAPTURE(persistent);

    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    REQUIRE(EntityLifecycleTests::WaitForStart(server).empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
    auto hash {[&](string_view name) { return server->Hashes.to_hashed_string(name); }};

    auto loc {server->MapMngr.CreateLocation(hash("TestLocation"), vector<hstring> {hash("TestMap")})};
    auto map {loc->GetMapByIndex(0)};
    REQUIRE(map);
    auto cr {server->CreateCritter(hash("TestCritter"), false)};
    auto item {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(hash("TestItem"), nullptr), true)};
    ident_t cr_id {cr->GetId()};
    ident_t item_id {item->GetId()};
    ident_t map_id {map->GetId()};
    server->MapMngr.TransferToMap(cr, map, mpos {20, 20}, mdir {}, std::nullopt);
    REQUIRE_FALSE(cr->IsPersistent());
    REQUIRE_FALSE(cr->IsExplicitlyPersistent());
    REQUIRE_FALSE(server->DbStorage.Valid(hash("Critters"), cr_id));
    REQUIRE_FALSE(server->DbStorage.Valid(hash("Items"), item_id));

    if (!persistent) {
        server->EntityMngr.MakePersistent(cr, true, true);
        REQUIRE(cr->IsPersistent());
        REQUIRE(cr->IsExplicitlyPersistent());
        REQUIRE(server->DbStorage.Valid(hash("Critters"), cr_id));
        REQUIRE(server->DbStorage.Valid(hash("Items"), item_id));
    }

    auto retained_cr {cr.hold_ref()};
    auto retained_map {map.hold_ref()};
    auto prop {cr->GetProperties()->GetRegistrar()->FindProperty("ExplicitlyPersistent")};
    REQUIRE(prop);
    bool callback_fired {false};

    SECTION("DestroyingTheCritterKeepsDatabaseRecordsAbsent")
    {
        prop->AddPostSetter([cr_id, &callback_fired, server_ptr = server.as_ptr()](nptr<Entity> entity, ptr<const Property>) mutable {
            if (entity->GetId() == cr_id) {
                auto body {entity.dyn_cast<Critter>()};
                REQUIRE(body);
                callback_fired = true;
                server_ptr->CrMngr.DestroyCritter(body);
            }
        });

        CHECK_THROWS_AS(server->EntityMngr.MakePersistent(cr, persistent, true), EntityManagerException);
        CHECK(callback_fired);
        CHECK(retained_cr->IsDestroyed());
        CHECK_FALSE(server->EntityMngr.GetCritter(cr_id));
        CHECK_FALSE(map->GetCritter(cr_id));
        CHECK_FALSE(server->DbStorage.Valid(hash("Critters"), cr_id));
        CHECK_FALSE(server->DbStorage.Valid(hash("Items"), item_id));
    }

    SECTION("DestroyingTheCurrentMapKeepsCritterRecordsAbsent")
    {
        prop->AddPostSetter([cr_id, map, &callback_fired, server_ptr = server.as_ptr()](nptr<Entity> entity, ptr<const Property>) mutable {
            if (entity->GetId() == cr_id) {
                callback_fired = true;
                server_ptr->MapMngr.DestroyMap(map);
            }
        });

        CHECK_THROWS_AS(server->EntityMngr.MakePersistent(cr, persistent, true), EntityManagerException);
        CHECK(callback_fired);
        CHECK(retained_cr->IsDestroyed());
        CHECK(retained_map->IsDestroyed());
        CHECK_FALSE(server->EntityMngr.GetMap(map_id));
        CHECK_FALSE(server->EntityMngr.GetCritter(cr_id));
        CHECK_FALSE(server->EntityMngr.GetItem(item_id));
        CHECK_FALSE(server->DbStorage.Valid(hash("Critters"), cr_id));
        CHECK_FALSE(server->DbStorage.Valid(hash("Items"), item_id));
    }
}

TEST_CASE("MakePersistentRejectsADestroyingEntityBeforeChangingIt", "[persistence][entity]")
{
    bool persistent {GENERATE(true, false)};
    CAPTURE(persistent);

    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    REQUIRE(EntityLifecycleTests::WaitForStart(server).empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    hstring collection {server->Hashes.to_hashed_string("Critters")};
    auto cr {server->CreateCritter(server->Hashes.to_hashed_string("TestCritter"), false).hold_ref()};
    ident_t cr_id {cr->GetId()};

    // The request must be able to change something, so the critter starts from the opposite state
    if (!persistent) {
        server->EntityMngr.MakePersistent(cr, true, true);
    }

    string failure {};
    bool explicit_after_call {};
    Entity::EventCallbackData callback {};
    callback.Callback = [&](FuncCallData&) -> Entity::EventResult {
        try {
            server->EntityMngr.MakePersistent(cr, persistent, true);
        }
        catch (const std::exception& ex) {
            failure = ex.what();
        }

        explicit_after_call = cr->IsExplicitlyPersistent();
        return Entity::EventResult::ContinueChain;
    };
    callback.SubscriptionPtr = reinterpret_cast<uintptr_t>(&failure);
    server->OnCritterUnload.Subscribe(std::move(callback));
    auto unsubscribe {scope_exit([&server, &failure]() noexcept { server->OnCritterUnload.Unsubscribe(reinterpret_cast<uintptr_t>(&failure)); })};

    REQUIRE_NOTHROW(server->UnloadCritter(cr));

    CHECK(failure.find("Entity method called while the entity is being destroyed") != string::npos);
    CHECK(explicit_after_call == !persistent);
    CHECK(server->DbStorage.Valid(collection, cr_id) == !persistent);

    if (!persistent) {
        CHECK(server->DbStorage.Get(collection, cr_id)["ExplicitlyPersistent"].AsBool());
    }
}

enum class EventChainFault
{
    None,
    ReturnsStopChain,
    Throws,
};

struct EventChainRun
{
    vector<string> Order {};
    Entity::EventResult Result {Entity::EventResult::ContinueChain};
    size_t Reports {};
};

// Fires the event with three callbacks, the first of them faulting the given way, and records who ran and what was reported
template<typename EventType>
static auto RunEventChain(EventType& event, bool first_has_result, EventChainFault fault) -> EventChainRun
{
    EventChainRun run {};
    array<int32_t, 3> tokens {};

    // Server workers stay alive under the test lock, so only the reports this chain can produce are counted
    auto prev_callback {exceptions::get_callback()};
    exceptions::set_callback([&run](string_view message, const stack_trace::catched_data&, bool) {
        if (message.find("Event callback failed") != string_view::npos || message.find("Event callback without an explicit result returned StopChain") != string_view::npos) {
            run.Reports++;
        }
    });
    auto restore_callback {scope_exit([prev = std::move(prev_callback)]() mutable noexcept { exceptions::set_callback(std::move(prev)); })};

    // Armed before subscribing, so a refused later subscription cannot leave the earlier ones capturing this frame
    auto unsubscribe {scope_exit([&]() noexcept {
        for (int32_t& token : tokens) {
            event.Unsubscribe(reinterpret_cast<uintptr_t>(&token));
        }
    })};

    auto subscribe {[&](size_t index, string name, Entity::EventPriority priority, bool has_result, EventChainFault callback_fault) {
        Entity::EventCallbackData callback {};
        callback.Callback = [&run, name = std::move(name), callback_fault](FuncCallData&) -> Entity::EventResult {
            run.Order.emplace_back(name);

            if (callback_fault == EventChainFault::Throws) {
                throw InvalidCallException("Event callback failed");
            }

            return callback_fault == EventChainFault::ReturnsStopChain ? Entity::EventResult::StopChain : Entity::EventResult::ContinueChain;
        };
        callback.SubscriptionPtr = reinterpret_cast<uintptr_t>(&tokens[index]);
        callback.Priority = priority;
        callback.HasExplicitResult = has_result;
        event.Subscribe(std::move(callback));
    }};

    subscribe(0, "first", Entity::EventPriority::High, first_has_result, fault);
    subscribe(1, "second", Entity::EventPriority::Normal, false, EventChainFault::None);
    subscribe(2, "third", Entity::EventPriority::Lowest, false, EventChainFault::None);

    run.Result = event.Fire();
    return run;
}

TEST_CASE("EventChainStopsOnlyForCallbacksWithExplicitResult", "[events]")
{
    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {EntityLifecycleTests::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto cr {server->CreateCritter(server->Hashes.to_hashed_string("TestCritter"), false)};
    auto destroy {scope_exit([&]() noexcept { safe_call([&] { server->CrMngr.DestroyCritter(cr); }); })};

    struct Scenario
    {
        bool FirstHasResult {};
        EventChainFault Fault {};
        vector<string> Order {};
        Entity::EventResult Result {};
        size_t Reports {};
    };

    vector<string> whole_chain {"first", "second", "third"};
    vector<string> stopped_chain {"first"};
    vector<Scenario> scenarios {
        {false, EventChainFault::None, whole_chain, Entity::EventResult::ContinueChain, 0},
        // A callback without an explicit result never decides the chain, so StopChain from it is a reported contract violation
        {false, EventChainFault::ReturnsStopChain, stopped_chain, Entity::EventResult::StopChain, 1},
        {false, EventChainFault::Throws, whole_chain, Entity::EventResult::StopChain, 1},
        {true, EventChainFault::None, whole_chain, Entity::EventResult::ContinueChain, 0},
        // With an explicit result StopChain is the callback's own decision, and a throw means it failed to decide
        {true, EventChainFault::ReturnsStopChain, stopped_chain, Entity::EventResult::StopChain, 0},
        {true, EventChainFault::Throws, stopped_chain, Entity::EventResult::StopChain, 1},
    };

    // The engine event runs through ServerEngine::FireEvent and the critter event through ServerEntity::FireEvent, both over the one shared loop
    for (const Scenario& scenario : scenarios) {
        CAPTURE(scenario.FirstHasResult, static_cast<int32_t>(scenario.Fault));

        for (bool on_critter : {false, true}) {
            CAPTURE(on_critter);

            EventChainRun run {on_critter ? RunEventChain(cr->OnFinish, scenario.FirstHasResult, scenario.Fault) : RunEventChain(server->OnFinish, scenario.FirstHasResult, scenario.Fault)};

            CHECK(run.Order == scenario.Order);
            CHECK(run.Result == scenario.Result);
            CHECK(run.Reports == scenario.Reports);
        }
    }
}

// A restore index lists exactly the children that have their own records: critter and map demotion unlink the entity
// and its demoted children, promotion lists them again, and player-controlled critters stay outside the map list
TEST_CASE("CritterAndMapPersistenceKeepHolderRestoreIndexesConsistent", "[server][entity][database]")
{
    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    REQUIRE(EntityLifecycleTests::WaitForStart(server).empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
    auto hash {[&](string_view value) { return server->Hashes.to_hashed_string(value); }};
    auto stored_ids {[&](string_view collection, ident_t id, string_view key) -> size_t {
        server->DbStorage.WaitCommitChanges();
        auto doc {server->DbStorage.Get(hash(collection), id)};
        REQUIRE_FALSE(doc.Empty());
        return doc[string(key)].AsArray().Size();
    }};
    auto has_record {[&](string_view collection, ident_t id) -> bool {
        server->DbStorage.WaitCommitChanges();
        return !server->DbStorage.Get(hash(collection), id).Empty();
    }};

    auto loc {server->MapMngr.CreateLocation(hash("TestLocation"), vector<hstring> {hash("TestMap")})};
    auto map {loc->GetMapByIndex(0)};
    REQUIRE(map);
    auto npc {server->CreateCritter(hash("TestCritter"), false)};
    auto player_cr {server->CreateCritter(hash("TestCritter"), true)};
    server->MapMngr.TransferToMap(npc, map, mpos {20, 20}, mdir {}, std::nullopt);
    server->MapMngr.TransferToMap(player_cr, map, mpos {24, 20}, mdir {}, std::nullopt);
    ident_t loc_id {loc->GetId()};
    ident_t map_id {map->GetId()};
    ident_t npc_id {npc->GetId()};
    server->EntityMngr.MakePersistent(loc, true, true);
    REQUIRE(npc->IsPersistent());
    REQUIRE(player_cr->IsPersistent());
    REQUIRE(map->GetCritterIds() == vector<ident_t> {npc_id});

    server->EntityMngr.MakePersistent(npc, false, true);
    CHECK(map->GetCritterIds().empty());
    CHECK(stored_ids("Maps", map_id, "CritterIds") == 0);
    CHECK_FALSE(has_record("Critters", npc_id));

    server->EntityMngr.MakePersistent(player_cr, false, true);
    server->EntityMngr.MakePersistent(player_cr, true, true);
    server->EntityMngr.MakePersistent(npc, true, true);
    CHECK(map->GetCritterIds() == vector<ident_t> {npc_id});
    CHECK(stored_ids("Maps", map_id, "CritterIds") == 1);
    CHECK(has_record("Critters", npc_id));

    server->EntityMngr.MakePersistent(map, false, true);
    CHECK(loc->GetMapIds().empty());
    CHECK(stored_ids("Locations", loc_id, "MapIds") == 0);
    CHECK_FALSE(has_record("Maps", map_id));
    CHECK_FALSE(npc->IsPersistent());
    CHECK(map->GetCritterIds().empty());

    server->EntityMngr.MakePersistent(map, true, true);
    CHECK(loc->GetMapIds() == vector<ident_t> {map_id});
    CHECK(stored_ids("Locations", loc_id, "MapIds") == 1);
    CHECK(stored_ids("Maps", map_id, "CritterIds") == 1);
    CHECK(has_record("Critters", npc_id));

    // A persistent critter that leaves player control joins the list
    ident_t player_cr_id {player_cr->GetId()};
    player_cr->UnmarkIsForPlayer();
    CHECK(map->GetCritterIds() == vector<ident_t> {npc_id, player_cr_id});
    CHECK(stored_ids("Maps", map_id, "CritterIds") == 2);

    // Ordinary removal of an entity demoted on its own finds it already unlinked
    server->EntityMngr.MakePersistent(npc, false, true);
    REQUIRE_NOTHROW(server->CrMngr.DestroyCritter(npc));
    CHECK(map->GetCritterIds() == vector<ident_t> {player_cr_id});

    server->EntityMngr.MakePersistent(map, false, true);
    CHECK(map->GetCritterIds().empty());
    REQUIRE_NOTHROW(server->CrMngr.DestroyCritter(player_cr));
    REQUIRE_NOTHROW(server->MapMngr.DestroyLocation(loc));
}

FO_END_NAMESPACE
