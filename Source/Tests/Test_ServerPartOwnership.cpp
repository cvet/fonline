// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Test_ServerNetworkHelpers.h"

FO_BEGIN_NAMESPACE

using namespace ServerNetworkTests;

namespace
{
    // A stored location with one map
    struct StoredPlace
    {
        ident_t LocId {};
        ident_t MapId {};
    };

    // Runs the action on every fire of the event while the returned guard lives
    template<typename Event>
    auto OnFire(Event& event, copyable_function<void()> action)
    {
        static uintptr_t last_subscription {};
        uintptr_t subscription {++last_subscription};

        Entity::EventCallbackData callback_data {};
        callback_data.Callback = [action = std::move(action)](FuncCallData&) {
            action();
            return Entity::EventResult::ContinueChain;
        };
        callback_data.SubscriptionPtr = subscription;
        callback_data.HasExplicitResult = true;
        event.Subscribe(std::move(callback_data));

        return scope_exit([&event, subscription]() noexcept { event.Unsubscribe(subscription); });
    }

    auto CreatePlace(ptr<ServerEngine> engine) -> StoredPlace
    {
        auto loc {CreateTestLocation(engine)};
        engine->EntityMngr.MakePersistent(loc, true, true);
        return {.LocId = loc->GetId(), .MapId = loc->GetMaps().front()->GetId()};
    }

    // An NPC with a record of its own, on the global map without another one
    auto CreateSettler(ptr<ServerEngine> engine, ident_t map_id = {}) -> ident_t
    {
        auto settler {engine->CreateCritter(engine->Hashes.to_hashed_string("UnitTestRat"), false)};
        engine->EntityMngr.MakePersistent(settler, true, true);

        if (map_id) {
            SendCritter(engine, settler->GetId(), map_id);
        }

        return settler->GetId();
    }

    // The next starts of the server load no location on their own
    void StartEmpty(TestNetwork& network, string_view name)
    {
        network.SetPreparer(name, [](ptr<ServerEngine> engine) { ChooseLocations(engine, {}); });
    }

    // As a server has left it that did not write yet whether the critter comes back with its location. A crash could leave any map in it
    void ForgetPlacement(TestNetwork& network, ident_t cr_id, optional<ident_t> map_id = std::nullopt)
    {
        auto record {network.GetRecord("Critters", cr_id)};
        record.Erase("_InLocation");

        if (map_id) {
            record.Assign("MapId", map_id->underlying_value());
        }

        network.EraseRecord("Critters", cr_id);
        network.PutRecord("Critters", cr_id, record);
    }

    void PutIntoList(TestNetwork& network, ident_t map_id, ident_t cr_id)
    {
        auto record {network.GetRecord("Maps", map_id)};
        AnyData::Array ids {};
        ids.EmplaceBack(cr_id.underlying_value());
        record.Assign("CritterIds", std::move(ids));
        network.EraseRecord("Maps", map_id);
        network.PutRecord("Maps", map_id, record);
    }

    auto IsPlacementOf(ident_t cr_id) -> function<bool(const DataBaseWrite&)>
    {
        return [cr_id](const DataBaseWrite& write) { return write.CollectionName.as_str() == "Critters" && write.RecordId == DataBaseKey {cr_id} && write.Doc && write.Doc->Contains("_InLocation"); };
    }

    void WaitForOwners(const TestNetwork& network, const map<ident_t, string>& owners)
    {
        map<string, string> expected_owners {};

        for (const auto& [id, node] : owners) {
            expected_owners.emplace(strex("{}", id).str(), node);
        }

        (void)WaitUntil([&]() { return network.GetOwners() == expected_owners; });
        REQUIRE(network.GetOwners() == expected_owners);
    }
}

// The record of a critter tells that it is separate before its map forgets it, and a process that dies in between leaves a map with
// an old list. Nobody corrects the list until the location is loaded, while the critter goes on with its life
TEST_CASE("OldListOfAMapTakesNobodyAway")
{
    std::atomic_bool is_dead {};

    TestNetwork network {};
    BakerTests::OverrideSetting(network.GetSettings("Alpha")->DataBase.CommitBatchSize, int32_t {1});
    StartEmpty(network, "Alpha");
    StartEmpty(network, "Beta");
    auto first {network.Start("Alpha")};
    StoredPlace left {};
    StoredPlace entered {};
    ident_t cr_id {};
    RunLocked(first, [&]() {
        left = CreatePlace(first);
        entered = CreatePlace(first);
        cr_id = CreateSettler(first, left.MapId);
    });
    REQUIRE(first->DbStorage.WaitCommitChanges());

    network.SetWriteHook("Alpha", [&is_dead](const_span<DataBaseWrite> writes) {
        if (is_dead) {
            return DataBaseMemory::WriteFate::Vanish;
        }

        is_dead = std::ranges::any_of(writes, [](const DataBaseWrite& write) { return write.Doc && write.Doc->Contains("_InLocation"); });
        return DataBaseMemory::WriteFate::Apply;
    });
    RunCovered(first, [&]() { SendCritter(first, cr_id, {}); });
    REQUIRE(first->DbStorage.WaitCommitChanges());
    REQUIRE(is_dead);
    network.Kill("Alpha");
    network.SetWriteHook("Alpha", {});

    first = network.Start("Alpha");
    auto second {network.Start("Beta")};
    WaitForOwners(network, {});
    REQUIRE(TryLoadCritter(first, cr_id) == OwnershipResult::Granted);

    SECTION("ItLivesInAnotherLocation")
    {
        REQUIRE(TryLoadLocation(first, entered.LocId) == OwnershipResult::Granted);
        RunCovered(first, [&]() { SendCritter(first, cr_id, entered.MapId); });
        REQUIRE(first->DbStorage.WaitCommitChanges());

        auto loader {GENERATE(as<string> {}, "Beta", "Alpha")};
        CAPTURE(loader);
        CHECK(TryLoadLocation(network.GetEngine(loader), left.LocId) == OwnershipResult::Granted);
        CHECK(first->EntityMngr.GetCritter(cr_id));
        CHECK_FALSE(second->EntityMngr.GetCritter(cr_id));
        CHECK(network.FindOwnershipFaults() == "");

        // It comes back with the location where it went
        CHECK(network.GetRecord("Critters", cr_id)["MapId"].AsInt64() == entered.MapId.underlying_value());
        UnloadLocation(first, entered.LocId);
        WaitForOwners(network, {{left.LocId, loader}});
        CHECK(TryLoadLocation(second, entered.LocId) == OwnershipResult::Granted);
        CHECK(second->EntityMngr.GetCritter(cr_id));
    }
    SECTION("ItIsDead")
    {
        RunCovered(first, [&]() { first->CrMngr.DestroyCritter(FindCritter(first, cr_id)); });
        REQUIRE(first->DbStorage.WaitCommitChanges());
        CHECK(TryLoadLocation(second, left.LocId) == OwnershipResult::Granted);
        CHECK(second->EntityMngr.GetCrittersCount() == 0);
    }
}

// Another node can have had the part after the question whether it is free. What counts is the record at the moment of the claim
TEST_CASE("PartIsReadAgainAfterItsClaim")
{
    std::atomic_bool is_reached {};
    std::atomic_bool is_open {};
    auto wait_here {[&]() {
        is_reached = true;
        (void)WaitUntil([&is_open]() -> bool { return is_open; });
    }};

    TestNetwork network {};
    auto first {network.Start("Alpha")};
    StoredPlace place {};
    ident_t cr_id {};
    RunLocked(first, [&]() {
        place = CreatePlace(first);
        cr_id = CreateSettler(first);
    });
    UnloadLocation(first, place.LocId);
    UnloadCritter(first, cr_id);
    WaitForOwners(network, {});
    auto open_gate {scope_exit([&is_open]() noexcept { is_open = true; })};

    SECTION("CritterThatIsLoadedAlone")
    {
        StartEmpty(network, "Beta");
        auto second {network.Start("Beta")};
        network.SetWriteHook("Beta", [&is_reached, &wait_here, cr_id](const_span<DataBaseWrite> writes) {
            if (!is_reached && std::ranges::any_of(writes, [cr_id](const DataBaseWrite& write) { return write.CollectionName.as_str() == PARTS_COLLECTION && write.RecordId == DataBaseKey {cr_id}; })) {
                wait_here();
            }

            return DataBaseMemory::WriteFate::Apply;
        });
        auto late_job {std::async(std::launch::async, [&]() { return TryLoadCritter(second, cr_id); })};
        REQUIRE(WaitUntil([&is_reached]() -> bool { return is_reached; }));

        REQUIRE(TryLoadCritter(first, cr_id) == OwnershipResult::Granted);
        SetScaleFactor(first, cr_id, 7);
        UnloadCritter(first, cr_id);
        REQUIRE(WaitForRest(first));

        is_open = true;
        CHECK(late_job.get() == OwnershipResult::Granted);
        CHECK(GetScaleFactor(second, cr_id) == 7);
    }
    SECTION("LocationOfAStart")
    {
        network.SetPreparer("Beta", [&](ptr<ServerEngine> engine) {
            Subscribe(engine->OnLocationStartupLoad, [&](FuncCallData&) {
                wait_here();
                return Entity::EventResult::ContinueChain;
            });
        });
        auto second {network.Launch("Beta")};
        REQUIRE(WaitUntil([&is_reached]() -> bool { return is_reached; }));

        REQUIRE(TryLoadLocation(first, place.LocId) == OwnershipResult::Granted);
        RunCovered(first, [&]() { (void)first->MapMngr.CreateMap(first->Hashes.to_hashed_string("UnitTestMap"), FindLocation(first, place.LocId)); });
        UnloadLocation(first, place.LocId);
        REQUIRE(WaitForRest(first));

        is_open = true;
        REQUIRE(network.WaitForStart("Beta"));
        CHECK(second->EntityMngr.GetMapsCount() == 2);
    }

    CHECK(network.FindOwnershipFaults() == "");
}

// A critter of a stored location has no claim of its own, and it needs one as soon as it keeps its record on the way out
TEST_CASE("CritterMadePersistentOnItsWayOutIsClaimed")
{
    TestNetwork network {};
    auto first {network.Start("Alpha")};
    auto second {network.Start("Beta")};
    StoredPlace place {};
    ident_t cr_id {};
    RunLocked(first, [&]() {
        place = CreatePlace(first);
        cr_id = first->CrMngr.CreateCritterOnMap(first->Hashes.to_hashed_string("UnitTestRat"), nullptr, FindMap(first, place.MapId), mpos {20, 21}, mdir {})->GetId();
    });
    REQUIRE(first->DbStorage.WaitCommitChanges());
    WaitForOwners(network, {{place.LocId, "Alpha"}});

    RunCovered(first, [&]() {
        auto on_out {OnFire(first->OnMapCritterOut, [&]() { first->EntityMngr.MakePersistent(FindCritter(first, cr_id), true, true); })};
        SendCritter(first, cr_id, {});
        CHECK(FindCritter(first, cr_id)->IsPersistent());
    });
    REQUIRE(first->DbStorage.WaitCommitChanges());

    CHECK(network.GetPartOwner(cr_id) == "Alpha");
    CHECK(TryLoadCritter(second, cr_id) == OwnershipResult::OtherNode);
    CHECK_FALSE(second->EntityMngr.GetCritter(cr_id));
}

// Another node can have the claim of one of them by mistake, and nobody may stay behind alone for that
TEST_CASE("GroupLeavesItsLocationTogetherOrNotAtAll")
{
    TestNetwork network {};
    auto first {network.Start("Alpha")};
    network.Start("Beta");
    StoredPlace left {};
    StoredPlace entered {};
    ident_t master_id {};
    ident_t rider_id {};
    RunLocked(first, [&]() {
        left = CreatePlace(first);
        entered = CreatePlace(first);
        master_id = CreateSettler(first, left.MapId);
        rider_id = CreateSettler(first, left.MapId);
    });
    UnloadLocation(first, left.LocId);
    WaitForOwners(network, {{entered.LocId, "Alpha"}});
    REQUIRE(TryLoadLocation(first, left.LocId) == OwnershipResult::Granted);
    WaitForOwners(network, {{left.LocId, "Alpha"}, {entered.LocId, "Alpha"}});
    network.PutRecord(PARTS_COLLECTION, rider_id, network.MakeClaim("Beta"));

    RunCovered(first, [&]() {
        auto master {FindCritter(first, master_id)};
        auto rider {FindCritter(first, rider_id)};
        rider->AttachToCritter(master);
        CHECK_THROWS_WITH(SendCritter(first, master_id, entered.MapId), Catch::Matchers::ContainsSubstring("its claim is refused"));
        CHECK(master->GetMapId() == left.MapId);
        CHECK(rider->GetMapId() == left.MapId);
        CHECK(rider->GetAttachMaster() == master_id);
    });
}

// The location is about to be forgotten with everybody who is in it, so nobody can be taken out of it any more
TEST_CASE("CritterLeavesTheMemoryWithItsLocation")
{
    TestNetwork network {};
    auto node {network.Start("Alpha")};
    StoredPlace place {};
    ident_t cr_id {};
    RunLocked(node, [&]() {
        place = CreatePlace(node);
        cr_id = CreateSettler(node, place.MapId);
    });

    int32_t unload_events {0};

    {
        auto on_unload {OnFire(node->OnCritterUnload, [&]() {
            CHECK_THROWS_WITH(SendCritter(node, cr_id, {}), Catch::Matchers::ContainsSubstring("Critter transfers locked"));
            unload_events++;
        })};
        UnloadLocation(node, place.LocId);
    }

    CHECK(unload_events == 1);
    CHECK_FALSE(node->EntityMngr.GetCritter(cr_id));
    WaitForOwners(network, {});

    CHECK(TryLoadLocation(node, place.LocId) == OwnershipResult::Granted);
    CHECK(node->EntityMngr.GetCritter(cr_id));
}

// The critter has no place any more when its own turn comes, and a half-unloaded one would stay in memory for ever
TEST_CASE("CritterIsUnloadedWhenItsMapGoesFirst")
{
    auto name {GENERATE(as<string> {}, "", "Alpha")};
    bool goes_with_location {GENERATE(false, true)};
    CAPTURE(name, goes_with_location);
    TestNetwork network {};
    auto engine {network.Start(name)};
    StoredPlace place {};
    ident_t cr_id {};
    RunLocked(engine, [&]() {
        place = CreatePlace(engine);
        cr_id = CreateSettler(engine, place.MapId);
    });

    {
        auto on_unload {OnFire(engine->OnCritterUnload, [&]() {
            if (goes_with_location) {
                engine->MapMngr.DestroyLocation(FindLocation(engine, place.LocId));
            }
            else {
                engine->MapMngr.DestroyMap(FindMap(engine, place.MapId));
            }
        })};
        CHECK_NOTHROW(UnloadCritter(engine, cr_id));
    }

    CHECK_FALSE(engine->EntityMngr.GetMap(place.MapId));
    CHECK_FALSE(engine->EntityMngr.GetCritter(cr_id));
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(TryLoadCritter(engine, cr_id) == OwnershipResult::Granted);
}

// The companions of a critter get off before the events of its way out, and a handler of these events can attach somebody once more.
// Whoever is unloaded with the old map would leave a pointer to nowhere behind
TEST_CASE("NobodyIsAttachedAcrossMaps")
{
    bool is_rider {GENERATE(false, true)};
    bool goes_off_map {GENERATE(false, true)};
    CAPTURE(is_rider, goes_off_map);
    TestNetwork network {};
    auto engine {network.Start("Alpha")};
    StoredPlace place {};
    StoredPlace camp {};
    ident_t cr_id {};
    ident_t other_id {};
    RunLocked(engine, [&]() {
        place = CreatePlace(engine);
        camp = CreatePlace(engine);
        cr_id = CreateSettler(engine, place.MapId);
        other_id = CreateSettler(engine, place.MapId);
    });

    {
        auto on_out {OnFire(engine->OnMapCritterOut, [&]() {
            auto cr {FindCritter(engine, cr_id)};
            auto other {FindCritter(engine, other_id)};

            if (is_rider) {
                cr->AttachToCritter(other);
            }
            else {
                other->AttachToCritter(cr);
            }
        })};
        RunCovered(engine, [&]() { SendCritter(engine, cr_id, goes_off_map ? ident_t {} : camp.MapId); });
    }

    RunCovered(engine, [&]() {
        for (ident_t id : {cr_id, other_id}) {
            auto cr {FindCritter(engine, id)};
            REQUIRE(cr->GetMapId() == (id == other_id ? place.MapId : goes_off_map ? ident_t {} : camp.MapId));
            REQUIRE_FALSE(cr->GetIsAttached());
            REQUIRE_FALSE(cr->HasAttachedCritters());
        }
    });
    UnloadLocation(engine, place.LocId);
    UnloadCritter(engine, cr_id);
    CHECK(engine->EntityMngr.GetCrittersCount() == 0);
    CHECK(network.FindOwnershipFaults() == "");
}

// The content of a map goes one by one. Whom a handler sends elsewhere before his turn stays in the game, and nothing of him is
// destroyed by halves, when the caller has no cover for his new place either
TEST_CASE("DyingMapTakesNobodyAlongWhoHasLeftIt")
{
    auto name {GENERATE(as<string> {}, "", "Alpha")};
    bool goes_with_location {GENERATE(false, true)};
    bool is_camp_covered {GENERATE(false, true)};
    bool are_of_players {GENERATE(false, true)};
    CAPTURE(name, goes_with_location, is_camp_covered, are_of_players);
    TestNetwork network {};
    auto engine {network.Start(name)};
    StoredPlace place {};
    StoredPlace camp {};
    array<ident_t, 2> cr_ids {};
    array<ident_t, 2> item_ids {};
    RunLocked(engine, [&]() {
        place = CreatePlace(engine);
        camp = CreatePlace(engine);

        for (size_t i {0}; i < 2; i++) {
            cr_ids[i] = CreateSettler(engine, place.MapId);

            if (are_of_players) {
                FindCritter(engine, cr_ids[i])->MarkIsForPlayer();
            }

            item_ids[i] = engine->ItemMngr.CreateItemOnHex(FindMap(engine, place.MapId), mpos {20, 20}, mdir {}, engine->Hashes.to_hashed_string("TestItem"), nullptr)->GetId();
        }
    });

    ident_t saved_cr_id {};
    ident_t saved_item_id {};
    Subscribe(engine->OnMapCritterOut, [&](FuncCallData& call) {
        if (!saved_cr_id) {
            saved_cr_id = cr_ids[GetEventEntity<Critter>(call, 1)->GetId() == cr_ids[0] ? 1 : 0];
            ScopedSyncContext handler_sync {};
            handler_sync.Sync(FindLocation(engine, camp.LocId));
            SendCritter(engine, saved_cr_id, camp.MapId);
        }

        return Entity::EventResult::ContinueChain;
    });
    Subscribe(engine->OnItemFinish, [&](FuncCallData& call) {
        if (!saved_item_id) {
            saved_item_id = item_ids[GetEventEntity<Item>(call, 0)->GetId() == item_ids[0] ? 1 : 0];
            ScopedSyncContext handler_sync {};
            handler_sync.Sync(FindLocation(engine, camp.LocId));
            (void)engine->ItemMngr.MoveItem(require_refcount_ptr(engine->EntityMngr.GetItem(saved_item_id)), FindMap(engine, camp.MapId), mpos {20, 20}, mdir {});
        }

        return Entity::EventResult::ContinueChain;
    });

    RunLocked(engine, [&]() {
        auto loc {FindLocation(engine, place.LocId)};
        auto camp_loc {FindLocation(engine, camp.LocId)};
        vector<ptr<ServerEntity>> cover {loc};

        if (is_camp_covered) {
            cover.emplace_back(camp_loc);
        }

        engine->RequireCurrentSyncContext()->SyncEntities(cover);

        if (goes_with_location) {
            engine->MapMngr.DestroyLocation(loc);
        }
        else {
            engine->MapMngr.DestroyMap(FindMap(engine, place.MapId));
        }
    });

    CHECK_FALSE(engine->EntityMngr.GetMap(place.MapId));
    CHECK(engine->EntityMngr.GetCrittersCount() == (are_of_players ? 2 : 1));
    CHECK(engine->EntityMngr.GetItemsCount() == 1);
    RunCovered(engine, [&]() {
        auto camp_map {FindMap(engine, camp.MapId)};
        CHECK(camp_map->GetCritter(saved_cr_id));
        CHECK(camp_map->GetItem(saved_item_id));

        for (auto& entity : engine->EntityMngr.GetEntities()) {
            CHECK_FALSE(entity->IsDestroying());
        }
    });

    if (!are_of_players) {
        CHECK_NOTHROW(UnloadLocation(engine, camp.LocId));
    }

    CHECK(network.FindOwnershipFaults() == "");
}

// Its end goes on after the handlers, and without a cover for the new map it would stay there half destroyed for ever
TEST_CASE("DyingCritterEntersNoOtherMap")
{
    auto name {GENERATE(as<string> {}, "", "Alpha")};
    bool is_rider {GENERATE(false, true)};
    CAPTURE(name, is_rider);
    TestNetwork network {};
    auto engine {network.Start(name)};
    StoredPlace place {};
    StoredPlace camp {};
    ident_t cr_id {};
    ident_t master_id {};
    RunLocked(engine, [&]() {
        place = CreatePlace(engine);
        camp = CreatePlace(engine);
        cr_id = CreateSettler(engine, place.MapId);
        master_id = CreateSettler(engine, place.MapId);

        if (is_rider) {
            FindCritter(engine, cr_id)->AttachToCritter(FindCritter(engine, master_id));
        }
    });

    {
        auto on_finish {OnFire(engine->OnCritterFinish, [&]() {
            ScopedSyncContext handler_sync {};
            handler_sync.Sync(FindLocation(engine, camp.LocId));

            if (is_rider) {
                CHECK_NOTHROW(SendCritter(engine, master_id, camp.MapId));
            }
            else {
                CHECK_THROWS_WITH(SendCritter(engine, cr_id, camp.MapId), Catch::Matchers::ContainsSubstring("Critter that is being unloaded or destroyed can't enter another map"));
            }
        })};
        RunLocked(engine, [&]() {
            engine->RequireCurrentSyncContext()->SyncEntity(FindLocation(engine, place.LocId));
            CHECK_NOTHROW(engine->CrMngr.DestroyCritter(FindCritter(engine, cr_id)));
        });
    }

    CHECK_FALSE(engine->EntityMngr.GetCritter(cr_id));
    CHECK(RunCovered(engine, [&]() { return FindCritter(engine, master_id)->GetMapId(); }) == (is_rider ? camp.MapId : place.MapId));
    CHECK_NOTHROW(UnloadLocation(engine, camp.LocId));
    CHECK(network.FindOwnershipFaults() == "");
}

// Nothing can take a critter out of the world before it is there, and a half-unloaded one would stay in memory for ever
TEST_CASE("CritterThatIsBeingLoadedIsNotUnloaded")
{
    auto name {GENERATE(as<string> {}, "", "Alpha")};
    CAPTURE(name);
    TestNetwork network {};
    auto engine {network.Start(name)};
    ident_t cr_id {RunLocked(engine, [&]() { return CreateSettler(engine); })};
    UnloadCritter(engine, cr_id);
    WaitForOwners(network, {});

    int32_t refusals {0};

    {
        auto on_pre_load {OnFire(engine->OnCritterPreLoad, [&]() {
            CHECK_THROWS_WITH(engine->UnloadCritter(FindCritter(engine, cr_id)), Catch::Matchers::ContainsSubstring("still being loaded"));
            refusals++;
        })};
        CHECK(TryLoadCritter(engine, cr_id) == OwnershipResult::Granted);
    }

    CHECK(refusals == 1);
    CHECK(network.FindOwnershipFaults() == "");
    UnloadCritter(engine, cr_id);
    CHECK_FALSE(engine->EntityMngr.GetCritter(cr_id));
    WaitForOwners(network, {});
}

// Handlers have contexts of their own, as scripts have, and the cover of a location that comes back ends where they send a critter
TEST_CASE("LoadedCritterIsInitializedWhereverHandlersSendIt")
{
    bool is_start {GENERATE(false, true)};
    bool goes_off_map {GENERATE(false, true)};
    auto cause {GENERATE(as<string> {}, "LookOfAnother", "InitOfItsMap", "InitOfAnother", "ItsInit")};
    CAPTURE(is_start, goes_off_map, cause);
    string name {is_start ? "" : "Alpha"};
    TestNetwork network {};
    auto creator {network.Start(name)};
    StoredPlace place {};
    StoredPlace camp {};
    ident_t other_id {};
    ident_t cr_id {};
    RunLocked(creator, [&]() {
        place = CreatePlace(creator);
        camp = CreatePlace(creator);
        other_id = CreateSettler(creator, place.MapId);
        cr_id = CreateSettler(creator, place.MapId);
    });
    network.Stop(name);

    map<ident_t, int32_t> init_events {};
    bool is_before_its_map {};
    int32_t sent_times {0};
    network.SetPreparer(name, [&](ptr<ServerEngine> engine) {
        if (!is_start) {
            ChooseLocations(engine, {camp.LocId});
        }

        copyable_function<void(string_view)> send_on {[&, engine](string_view event) mutable {
            if (event == cause && sent_times == 0) {
                sent_times++;
                ScopedSyncContext handler_sync {};
                handler_sync.Sync(FindLocation(engine, camp.LocId));
                SendCritter(engine, cr_id, goes_off_map ? ident_t {} : camp.MapId);
            }
        }};

        Subscribe(engine->OnMapInit, [&, send_on](FuncCallData& call) {
            auto map {GetEventEntity<Map>(call, 0)};
            init_events[map->GetId()]++;

            if (map->GetId() == place.MapId) {
                send_on("InitOfItsMap");
            }

            return Entity::EventResult::ContinueChain;
        });
        Subscribe(engine->OnCritterInit, [&, send_on](FuncCallData& call) {
            auto cr {GetEventEntity<Critter>(call, 0)};
            is_before_its_map |= cr->GetMapId() && !init_events.contains(cr->GetMapId());
            init_events[cr->GetId()]++;

            if (cr->GetId() == other_id) {
                Subscribe(cr->OnCritterAppeared, [send_on](FuncCallData&) {
                    send_on("LookOfAnother");
                    return Entity::EventResult::ContinueChain;
                });
            }

            send_on(cr->GetId() == cr_id ? "ItsInit" : "InitOfAnother");
            return Entity::EventResult::ContinueChain;
        });
    });

    auto engine {network.Start(name)};

    if (!is_start) {
        CHECK(TryLoadLocation(engine, place.LocId) == OwnershipResult::Granted);
    }

    CHECK(sent_times == 1);
    CHECK(init_events == map<ident_t, int32_t> {{place.MapId, 1}, {camp.MapId, 1}, {other_id, 1}, {cr_id, 1}});
    CHECK((cause != "InitOfItsMap" || !is_before_its_map));
    CHECK(engine->EntityMngr.GetLocation(place.LocId));
    CHECK(RunCovered(engine, [&]() { return FindCritter(engine, cr_id)->GetMapId(); }) == (goes_off_map ? ident_t {} : camp.MapId));
    CHECK(network.FindOwnershipFaults() == "");
}

// The same for items, of a critter that comes back alone too
TEST_CASE("LoadedItemIsInitializedWhereverHandlersSendIt")
{
    bool is_alone {GENERATE(false, true)};
    CAPTURE(is_alone);
    TestNetwork network {};
    auto engine {network.Start("Alpha")};
    StoredPlace place {};
    ident_t keeper_id {};
    ident_t cr_id {};
    RunLocked(engine, [&]() {
        place = CreatePlace(engine);
        keeper_id = CreateSettler(engine);
        auto cr {CreateCritterWithItems(engine)};
        cr_id = cr->GetId();
        engine->EntityMngr.MakePersistent(cr, true, true);

        if (!is_alone) {
            SendCritter(engine, cr_id, place.MapId);
        }
    });

    if (is_alone) {
        UnloadCritter(engine, cr_id);
    }
    else {
        UnloadLocation(engine, place.LocId);
    }

    map<ident_t, int32_t> init_events {};
    Subscribe(engine->OnItemInit, [&](FuncCallData& call) {
        auto item {GetEventEntity<Item>(call, 0)};
        init_events[item->GetId()]++;

        ScopedSyncContext handler_sync {};
        auto keeper {FindCritter(engine, keeper_id)};
        handler_sync.Sync(keeper);
        (void)engine->ItemMngr.MoveItem(item, keeper);
        return Entity::EventResult::ContinueChain;
    });

    CHECK((is_alone ? TryLoadCritter(engine, cr_id) : TryLoadLocation(engine, place.LocId)) == OwnershipResult::Granted);
    CHECK(init_events.size() == 4);
    CHECK(std::ranges::all_of(init_events, [](const auto& events) { return events.second == 1; }));
    CHECK(RunCovered(engine, [&]() { return FindCritter(engine, keeper_id)->GetInvItems().size(); }) == 4);
    CHECK(network.FindOwnershipFaults() == "");
}

// Whoever waits while the answer is `Busy` would wait for ever
TEST_CASE("IdOfAnotherEntityIsNotFound")
{
    auto name {GENERATE(as<string> {}, "", "Alpha")};
    CAPTURE(name);
    TestNetwork network {};
    auto engine {network.Start(name)};
    StoredPlace place {};
    ident_t cr_id {};
    RunLocked(engine, [&]() {
        place = CreatePlace(engine);
        cr_id = CreateSettler(engine);
    });

    CHECK(TryLoadLocation(engine, cr_id) == OwnershipResult::NotFound);
    CHECK(TryLoadCritter(engine, place.LocId) == OwnershipResult::NotFound);
    CHECK(TryLoadLocation(engine, place.LocId) == OwnershipResult::AlreadyLoaded);
    CHECK(TryLoadCritter(engine, cr_id) == OwnershipResult::AlreadyLoaded);
}

// An older record leaves the question to its map, and a single server with everything in memory answers it from there. The location
// may come back between the first look and the answer
TEST_CASE("OlderCritterThatHasJustComeBackIsAlreadyLoaded")
{
    TestNetwork network {};
    auto server {network.Start("")};
    StoredPlace place {};
    ident_t cr_id {};
    RunLocked(server, [&]() {
        place = CreatePlace(server);
        cr_id = CreateSettler(server, place.MapId);
    });
    UnloadLocation(server, place.LocId);
    REQUIRE(server->DbStorage.WaitCommitChanges());
    ForgetPlacement(network, cr_id);

    RunLocked(server, [&]() {
        // The line comes after the first look, and nothing else can stop there
        auto location_result {OwnershipResult::None};
        string log_key {strex("Ownership-{}", cr_id).str()};
        logging::set_callback(log_key, [&](logging::type, string_view message, nptr<const stack_trace::catched_data>) {
            if (location_result == OwnershipResult::None && message.find(strex("Load critter {}", cr_id).str()) != string::npos) {
                (void)server->TryLoadLocation(place.LocId, location_result);
            }
        });
        auto restore_logger {scope_exit([&log_key]() noexcept { safe_call([&log_key]() { logging::set_callback(log_key, {}); }); })};

        auto result {OwnershipResult::None};
        CHECK_FALSE(server->TryLoadCritter(cr_id, false, result));
        CHECK(location_result == OwnershipResult::Granted);
        CHECK(result == OwnershipResult::AlreadyLoaded);
        CHECK(server->EntityMngr.GetCritter(cr_id));

        // Whoever destroys a stored critter deletes its record with this claim
        AnyData::Document stored_record {};
        CHECK(server->EntityMngr.ClaimStoredCritter(cr_id, stored_record, nullptr) == EntityLoadResult::AlreadyHeld);
    });
}

// An older record leaves the question to its map. When the location of this map has no record, nobody brings the map back and the
// critter with it
TEST_CASE("OlderCritterOutlivesAMapWithoutAStoredLocation")
{
    TestNetwork network {};
    auto server {network.Start("")};
    ident_t cr_id {RunLocked(server, [&]() { return CreateSettler(server); })};
    UnloadCritter(server, cr_id);
    REQUIRE(server->DbStorage.WaitCommitChanges());
    ForgetPlacement(network, cr_id);

    REQUIRE(TryLoadCritter(server, cr_id) == OwnershipResult::Granted);
    RunCovered(server, [&]() {
        auto map {CreateTestLocation(server)->GetMaps().front()};
        server->EntityMngr.MakePersistent(map, true, true);
        SendCritter(server, cr_id, map->GetId());
    });
    network.Stop("");

    auto node {network.Start("Alpha")};
    CHECK(TryLoadCritter(node, cr_id) == OwnershipResult::Granted);
}

// A crash of an older server can leave a map that lists a critter whose record names another place. Whoever loads him alone and whoever
// loads the map can't see each other in it before the first of them has written, so his claim decides
TEST_CASE("OlderCritterWithTwoPlacesHasOneOwner")
{
    auto stored_map {GENERATE(ident_t {}, ident_t {123456})};
    CAPTURE(stored_map);
    TestNetwork network {};
    StartEmpty(network, "Alpha");
    StartEmpty(network, "Beta");
    auto creator {network.Start("")};
    StoredPlace place {};
    ident_t cr_id {};
    RunLocked(creator, [&]() {
        place = CreatePlace(creator);
        cr_id = CreateSettler(creator, place.MapId);
    });
    network.Stop("");
    ForgetPlacement(network, cr_id, stored_map);
    auto alpha {network.Start("Alpha")};
    auto beta {network.Start("Beta")};
    StorageGate placement_gate {};

    SECTION("HeIsLoadedAloneFirst")
    {
        placement_gate.HoldWrite(network, "Alpha", IsPlacementOf(cr_id));
        CHECK(TryLoadCritter(alpha, cr_id) == OwnershipResult::Granted);
        REQUIRE(placement_gate.WaitForArrival());
        CHECK(TryLoadLocation(beta, place.LocId) == OwnershipResult::Granted);
        CHECK(beta->EntityMngr.GetCrittersCount() == 0);
        placement_gate.Open();

        WaitForOwners(network, {{place.LocId, "Beta"}, {cr_id, "Alpha"}});
        CHECK(beta->DbStorage.WaitCommitChanges());
        CHECK(network.GetRecord("Maps", place.MapId)["CritterIds"].AsArray().Empty());
    }
    SECTION("HisLocationIsLoadedFirst")
    {
        placement_gate.HoldWrite(network, "Beta", IsPlacementOf(cr_id));
        CHECK(TryLoadLocation(beta, place.LocId) == OwnershipResult::Granted);
        CHECK(beta->EntityMngr.GetCritter(cr_id));
        REQUIRE(placement_gate.WaitForArrival());
        CHECK(TryLoadCritter(alpha, cr_id) == OwnershipResult::OtherNode);
        placement_gate.Open();

        WaitForOwners(network, {{place.LocId, "Beta"}});
        CHECK(TryLoadCritter(alpha, cr_id) == OwnershipResult::Rejected);
        CHECK(network.GetRecord("Critters", cr_id)["MapId"].AsInt64() == place.MapId.underlying_value());
    }

    CHECK(network.FindOwnershipFaults() == "");
}

// The same on a server that works alone, where his own load holds the claim and the location comes without him
TEST_CASE("OlderCritterThatIsLoadedAloneLeavesTheListOfAMap")
{
    TestNetwork network {};
    StartEmpty(network, "");
    auto creator {network.Start("")};
    StoredPlace place {};
    ident_t cr_id {};
    RunLocked(creator, [&]() {
        place = CreatePlace(creator);
        cr_id = CreateSettler(creator, place.MapId);
    });
    network.Stop("");
    ForgetPlacement(network, cr_id, ident_t {});

    auto server {network.Start("")};
    CHECK(TryLoadCritter(server, cr_id) == OwnershipResult::Granted);
    CHECK(TryLoadLocation(server, place.LocId) == OwnershipResult::Granted);
    RunCovered(server, [&]() {
        CHECK(server->EntityMngr.GetMap(place.MapId)->GetCritters().empty());
        CHECK_FALSE(FindCritter(server, cr_id)->GetMapId());
    });
    CHECK(network.FindOwnershipFaults() == "");
}

// Two maps list him, and he belongs to the one that his record names, whichever location comes first
TEST_CASE("OlderCritterOnTwoListsStaysWhereHisRecordIs")
{
    auto name {GENERATE(as<string> {}, "", "Alpha")};
    bool is_named_first {GENERATE(false, true)};
    CAPTURE(name, is_named_first);
    TestNetwork network {};
    StartEmpty(network, "");
    StartEmpty(network, name);
    auto creator {network.Start("")};
    StoredPlace named {};
    StoredPlace other {};
    ident_t cr_id {};
    RunLocked(creator, [&]() {
        named = CreatePlace(creator);
        other = CreatePlace(creator);
        cr_id = CreateSettler(creator, named.MapId);
    });
    network.Stop("");
    ForgetPlacement(network, cr_id);
    PutIntoList(network, other.MapId, cr_id);

    auto server {network.Start(name)};
    CHECK(TryLoadLocation(server, is_named_first ? named.LocId : other.LocId) == OwnershipResult::Granted);
    CHECK(static_cast<bool>(server->EntityMngr.GetCritter(cr_id)) == is_named_first);
    CHECK(TryLoadLocation(server, is_named_first ? other.LocId : named.LocId) == OwnershipResult::Granted);
    RunCovered(server, [&]() {
        CHECK(FindCritter(server, cr_id)->GetMapId() == named.MapId);
        CHECK(server->EntityMngr.GetMap(other.MapId)->GetCritters().empty());
    });
    CHECK(network.FindOwnershipFaults() == "");
}

// The number tells whether an older record needs a look at its map, and whether a snapshot would miss a part of the world
TEST_CASE("LocationThatTheStartBringsBackIsNotCounted")
{
    TestNetwork network {};
    auto first_server {network.Start("")};
    StoredPlace place {RunLocked(first_server, [&]() { return CreatePlace(first_server); })};
    network.Stop("");

    std::atomic_size_t count_in_init {};
    network.SetPreparer("", [&](ptr<ServerEngine> engine) {
        Subscribe(engine->OnInit, [&, engine](FuncCallData&) mutable {
            auto result {OwnershipResult::None};

            if (auto loc {engine->TryLoadLocation(place.LocId, result)}) {
                engine->UnloadLocation(loc);
                count_in_init = engine->EntityMngr.GetUnloadedLocationsCount();
            }

            return Entity::EventResult::ContinueChain;
        });
    });

    auto server {network.Start("")};
    CHECK(count_in_init == 1);
    CHECK(server->EntityMngr.GetLocation(place.LocId));
    CHECK(server->EntityMngr.GetUnloadedLocationsCount() == 0);
}

// The start asks with the record in its hand, and before it answers the handler can do to the location what it likes
TEST_CASE("LocationComesBackAsTheStartupHandlerHasLeftIt")
{
    auto name {GENERATE(as<string> {}, "", "Alpha")};
    auto action {GENERATE(as<string> {}, "Change", "Destroy", "DestroyAndLeave")};
    CAPTURE(name, action);
    TestNetwork network {};
    auto creator {network.Start(name)};
    StoredPlace place {RunLocked(creator, [&]() { return CreatePlace(creator); })};
    network.Stop(name);

    network.SetPreparer(name, [&](ptr<ServerEngine> engine) {
        Subscribe(engine->OnLocationStartupLoad, [&, engine](FuncCallData& call) mutable {
            auto result {OwnershipResult::None};
            auto loc {engine->TryLoadLocation(place.LocId, result)};

            if (loc && action == "Change") {
                (void)engine->MapMngr.CreateMap(engine->Hashes.to_hashed_string("UnitTestMap"), loc);
                engine->UnloadLocation(loc);
            }
            else if (loc) {
                engine->MapMngr.DestroyLocation(loc);
                GetEventValue<bool>(call, 2) = action == "Destroy";
            }

            return Entity::EventResult::ContinueChain;
        });
    });

    auto engine {network.Start(name)};
    CHECK(engine->EntityMngr.GetMapsCount() == (action == "Change" ? 2 : 0));
    CHECK(engine->EntityMngr.GetUnloadedLocationsCount() == 0);
    CHECK(network.FindOwnershipFaults() == "");
}

// Whoever gets the location gets its critters with it, and a claim that the last owner still has would keep them there
TEST_CASE("LocationIsGivenBackAfterItsCritters")
{
    mutex released_locker {};
    vector<ident_t> released {};

    TestNetwork network {};
    auto node {network.Start("Alpha")};
    StoredPlace place {};
    ident_t cr_id {};
    RunLocked(node, [&]() {
        place = CreatePlace(node);
        cr_id = CreateSettler(node, place.MapId);
    });
    WaitForOwners(network, {{place.LocId, "Alpha"}, {cr_id, "Alpha"}});

    network.SetWriteHook("Alpha", [&](const_span<DataBaseWrite> writes) {
        scoped_lock locker {released_locker};

        for (const auto& write : writes) {
            if (write.CollectionName.as_str() == PARTS_COLLECTION && write.Type == DataBaseChangeType::Delete) {
                released.emplace_back(std::get<ident_t>(write.RecordId));
            }
        }

        return DataBaseMemory::WriteFate::Apply;
    });
    UnloadLocation(node, place.LocId);
    WaitForOwners(network, {});

    scoped_lock locker {released_locker};
    CHECK(released == vector<ident_t> {cr_id, place.LocId});
}

namespace
{
    // One node of a random life and what its current step has done
    struct Actor
    {
        string Name;
        random_generator Random;
        ptr<TestNetwork> Network;
        nptr<ServerEngine> Engine {};
        int32_t Interferences {}; // How many events of the step may act on their own
        int32_t Depth {};
        bool HasInterfered {};
        bool CheckResults {};
        optional<size_t> FirstKind {}; // What the step begins with instead of something at random
        vector<refcount_ptr<ServerEntity>> EventEntities {}; // Handlers act on what their event is about more often than on anything else
        set<ident_t> Doomed {}; // Critters that the step itself destroys or makes temporary
        vector<string> Trace {};
        map<string, int32_t> Refusals {};
    };

    // One change as the storage has received it
    struct StoredChange
    {
        DataBaseChangeType Type {};
        pair<string, int64_t> Record {};
        AnyData::Document Doc {};
    };

    // Nodes, or one single server, whose scripts do at random what scripts can do with the parts of the world, also in events, while
    // processes stop and die. After every step memory, records and claims agree, and after every change each stored critter can be found
    class RandomLife final
    {
    public:
        RandomLife(uint64_t seed, const vector<string>& names) :
            _random {seed}
        {
            for (const string& name : names) {
                int32_t index {numeric_cast<int32_t>(_actors.size())};
                BakerTests::OverrideSetting(_network.GetSettings(name)->DataBase.CommitBatchSize, int32_t {1});
                StartEmpty(_network, name);
                _network.SetWriteHook(name, [this, index](const_span<DataBaseWrite> writes) { return DecideWrite(index, writes); });
                StartNode(_actors.emplace_back(safe_alloc::make_unique<Actor>(Actor {.Name = name, .Random = random_generator {_random.next()}, .Network = &_network})));
            }

            for (auto& actor : _actors) {
                ptr<ServerEngine> engine {actor->Engine.as_ptr()};

                RunLocked(engine, [&]() {
                    StoredPlace place {CreatePlace(engine)};

                    for (int32_t i {0}; i < 2; i++) {
                        FindCritter(engine, CreateSettler(engine, place.MapId))->SetLookDistance(50);
                        engine->CrMngr.CreateCritterOnMap(engine->Hashes.to_hashed_string("UnitTestRat"), nullptr, FindMap(engine, place.MapId), mpos {20, 21}, mdir {})->SetLookDistance(50);
                    }
                });
            }

            Check();
        }

        RandomLife(const RandomLife&) = delete;
        RandomLife(RandomLife&&) noexcept = delete;
        auto operator=(const RandomLife&) = delete;
        auto operator=(RandomLife&&) noexcept = delete;
        ~RandomLife() = default;

        void Step()
        {
            vector<ptr<Actor>> live {};
            vector<ptr<Actor>> others {};

            for (auto& actor : _actors) {
                (actor->Engine ? live : others).emplace_back(actor);
            }

            size_t kind {Pick(_random, 100)};
            _steps++;

            if (!others.empty() && (live.empty() || kind < 12)) {
                ptr<Actor> actor {others[Pick(_random, others.size())]};
                Remember(actor, "starts");
                StartNode(actor);
            }
            else if (kind < 15 && live.size() > 1) {
                ptr<Actor> actor {live[Pick(_random, live.size())]};
                Remember(actor, "stops");
                actor->Engine = nullptr;
                _network.Stop(actor->Name);
            }
            else if (kind < 27) {
                ptr<Actor> actor {live[Pick(_random, live.size())]};
                int32_t changes {numeric_cast<int32_t>(Pick(_random, Chance(_random, 80) ? 12 : 60))};
                Remember(actor, strex("dies after {} changes", changes));
                _changesLeft = changes;
                _dyingNode = FindIndex(actor);

                // The order of the changes matters most when somebody moves
                if (Chance(_random, 60)) {
                    actor->FirstKind = FIRST_MOVE + Pick(_random, LAST_MOVE - FIRST_MOVE);
                }

                RunStep(actor, numeric_cast<int32_t>(Pick(_random, 3)), false);
                actor->Engine = nullptr;
                _network.Kill(actor->Name);
                _dyingNode = -1;
            }
            else if (kind < 45 && live.size() > 1) {
                vector<thread> threads {};

                for (ptr<Actor> actor : live) {
                    int32_t interferences {numeric_cast<int32_t>(Pick(_random, 2))};
                    threads.emplace_back(run_thread(actor->Name, [actor, interferences]() mutable { RunStep(actor, interferences, false); }));
                }
                for (auto& actor_thread : threads) {
                    actor_thread.join();
                }
            }
            else if (kind < 47) {
                StopAll();
                ApplyChanges();
                ForgetPlacements();
                ptr<Actor> actor {_actors[Pick(_random, _actors.size())]};
                Remember(actor, "starts in an older world");
                StartNode(actor);
            }
            else {
                RunStep(live[Pick(_random, live.size())], numeric_cast<int32_t>(Chance(_random, 50) ? 0 : 1 + Pick(_random, 3)), true);
            }

            Check();
        }

        // Nobody runs any more, and one node takes over everything that is left
        void Finish()
        {
            StopAll();
            CHECK(_network.GetOwners().empty());

            StartEmpty(_network, "Omega");
            auto engine {_network.Start("Omega")};
            RunLocked(engine, [&]() {
                for (ident_t id : _network.GetIds("Locations")) {
                    CAPTURE(id);
                    auto result {OwnershipResult::None};
                    (void)engine->TryLoadLocation(id, result);
                    CHECK(result == OwnershipResult::Granted);
                }

                for (ident_t id : _network.GetIds("Critters")) {
                    if (!IsInLocation(engine, _network.GetRecord("Critters", id), id)) {
                        CAPTURE(id);
                        auto result {OwnershipResult::None};
                        (void)engine->TryLoadCritter(id, false, result);
                        CHECK(result == OwnershipResult::Granted);
                    }
                }

                for (ident_t id : _settlers) {
                    if (!engine->EntityMngr.GetCritter(id)) {
                        auto record {_network.GetRecord("Critters", id)};
                        ident_t map_id {ReadNumber(record, "MapId")};
                        auto map_record {_network.GetRecord("Maps", map_id)};
                        FAIL_CHECK(strex("Nobody brings critter {} back, which belongs to map {} of location {}\n{}\n{}", id, map_id, ReadNumber(map_record, "LocId"), AnyData::ValueToString(record.Copy()), AnyData::ValueToString(map_record.Copy())).str());
                    }
                }
            });

            logging::write("Random life, {} changes checked", _checkedChanges);

            for (auto& actor : _actors) {
                for (const auto& [text, count] : actor->Refusals) {
                    logging::write("Random life, {} refusals of {}: {}", count, actor->Name, text);
                }
            }
        }

    private:
        static constexpr size_t FIRST_MOVE {18};
        static constexpr size_t LAST_MOVE {40};

        static auto Pick(random_generator& random, size_t count) -> size_t { return numeric_cast<size_t>(random.next() % count); }
        static auto Chance(random_generator& random, size_t percent) -> bool { return Pick(random, 100) < percent; }

        template<typename T>
        static auto PickEntity(ptr<Actor> actor, vector<refcount_ptr<T>> entities) -> refcount_nptr<T>
        {
            if (entities.empty()) {
                return nullptr;
            }

            std::ranges::sort(entities, std::less<>(), [](const auto& entity) { return entity->GetId(); });

            if (!actor->EventEntities.empty() && Chance(actor->Random, 70)) {
                for (const auto& event_entity : actor->EventEntities) {
                    if (auto it {std::ranges::find(entities, event_entity->GetId(), [](const auto& entity) { return entity->GetId(); })}; it != entities.end()) {
                        return *it;
                    }
                }
            }

            return entities[Pick(actor->Random, entities.size())];
        }

        // With the places of its critters, also with the ones that they still wait for
        static void AddEventEntity(ptr<Actor> actor, nptr<ServerEntity> entity)
        {
            if (!entity || entity->IsDestroyed()) {
                return;
            }

            actor->EventEntities.emplace_back(entity.try_hold_ref().take_not_null());

            if (auto cr {entity.dyn_cast<Critter>()}) {
                auto pending_map {cr->GetPendingMap()};
                AddEventEntity(actor, pending_map ? nptr<ServerEntity> {pending_map} : nptr<ServerEntity> {cr->GetParent<Map>().as_nptr()});
            }
            else if (auto map {entity.dyn_cast<Map>()}) {
                AddEventEntity(actor, nptr<ServerEntity> {map->GetLocation()});
            }
        }

        static void Remember(ptr<Actor> actor, string_view text)
        {
            constexpr size_t TRACE_LENGTH {30};
            actor->Trace.emplace_back(text);

            if (actor->Trace.size() > TRACE_LENGTH) {
                actor->Trace.erase(actor->Trace.begin());
            }
        }

        static void CoverWorld(ptr<ServerEngine> engine)
        {
            vector<refcount_ptr<ServerEntity>> entities {engine->EntityMngr.GetEntities()};
            vector<ptr<ServerEntity>> cover {};

            for (auto& entity : entities) {
                cover.emplace_back(entity);
            }

            engine->RequireCurrentSyncContext()->SyncEntities(cover);
        }

        // Everybody who is in the location or on the map, or waits for a place there
        static void Doom(ptr<Actor> actor, ptr<ServerEntity> root, bool with_pending)
        {
            for (auto& entity : actor->Engine->EntityMngr.GetEntityTree(root)) {
                if (entity.dyn_cast<Critter>()) {
                    actor->Doomed.emplace(entity->GetId());
                }
            }

            if (!with_pending) {
                return;
            }

            for (auto& cr : actor->Engine->EntityMngr.GetCritters()) {
                auto map {cr->GetPendingMap()};
                nptr<ServerEntity> pending_map {map};
                nptr<ServerEntity> pending_loc {map ? map->GetLocation() : nptr<Location> {}};
                nptr<ServerEntity> doomed_root {root};

                if (map && (pending_map == doomed_root || pending_loc == doomed_root)) {
                    actor->Doomed.emplace(cr->GetId());
                }
            }
        }

        static void Interfere(ptr<Actor> actor, string_view event, const vector<ptr<ServerEntity>>& entities)
        {
            constexpr int32_t MAX_DEPTH {3};

            if (actor->Interferences <= 0 || actor->Depth >= MAX_DEPTH || !Chance(actor->Random, 30)) {
                return;
            }

            actor->Interferences--;
            actor->HasInterfered = true;
            Remember(actor, strex("  in {}", event));

            auto outer_entities {std::move(actor->EventEntities)};
            auto restore_entities {scope_exit([actor, &outer_entities]() mutable noexcept { actor->EventEntities = std::move(outer_entities); })};
            actor->EventEntities.clear();

            // Whatever a script covers, its caller keeps his own cover, and that one may miss the place of the critter of the event
            ScopedSyncContext handler_sync {};
            CoverWorld(actor->Engine.as_ptr());

            for (const auto& entity : entities) {
                AddEventEntity(actor, entity);
            }

            Act(actor);
        }

        static void Act(ptr<Actor> actor)
        {
            actor->Depth++;
            auto leave {scope_exit([actor]() mutable noexcept { actor->Depth--; })};

            try {
                ActUnsafe(actor);
            }
            catch (const std::exception& ex) {
                string text {ex.what()};
                text = text.substr(0, text.find('\n'));
                Remember(actor, strex("  refused: {}", text));
                actor->Refusals[text]++;
            }
        }

        static void ActUnsafe(ptr<Actor> actor)
        {
            constexpr size_t MAX_LOCATIONS {6};
            constexpr size_t MAX_CRITTERS {14};
            constexpr size_t MAX_ITEMS {14};

            ptr<ServerEngine> engine {actor->Engine.as_ptr()};
            CoverWorld(engine);

            auto fn {[engine](string_view name) mutable { return engine->Hashes.to_hashed_string(name); }};
            auto stored_ids {[engine, &fn](string_view collection) mutable {
                auto ids {engine->DbStorage.GetAllIntIds(fn(collection))};
                std::ranges::sort(ids, std::less<>());
                return ids;
            }};
            auto pick_hex {[actor]() mutable { return mpos {numeric_cast<int16_t>(20 + Pick(actor->Random, 12)), numeric_cast<int16_t>(20 + Pick(actor->Random, 12))}; }};
            auto loc {PickEntity(actor, engine->EntityMngr.GetLocations())};
            auto map {PickEntity(actor, engine->EntityMngr.GetMaps())};
            auto cr {PickEntity(actor, engine->EntityMngr.GetCritters())};
            auto item {PickEntity(actor, engine->EntityMngr.GetItems())};
            bool checks_result {actor->CheckResults && actor->Depth == 1};
            size_t kind {std::exchange(actor->FirstKind, std::nullopt).value_or(Pick(actor->Random, 100))};

            if (kind < 6) {
                if (stored_ids("Locations").size() + engine->EntityMngr.GetLocationsCount() < MAX_LOCATIONS * 2) {
                    vector<hstring> map_pids {fn("UnitTestMap"), fn("UnitTestMap")};
                    map_pids.resize(1 + Pick(actor->Random, 2));
                    auto new_loc {engine->MapMngr.CreateLocation(fn("UnitTestLocation"), map_pids)};
                    Remember(actor, strex("creates location {}", new_loc->GetId()));

                    if (Chance(actor->Random, 80)) {
                        engine->EntityMngr.MakePersistent(new_loc, true, true);
                    }
                    else if (Chance(actor->Random, 50)) {
                        Remember(actor, "  with a persistent map");
                        actor->Network->SetUnowned(new_loc->GetId());
                        engine->EntityMngr.MakePersistent(new_loc->GetMaps().front(), true, true);
                    }
                }
            }
            else if (kind < 14) {
                if (engine->EntityMngr.GetCrittersCount() < MAX_CRITTERS && stored_ids("Critters").size() < MAX_CRITTERS) {
                    if (map && Chance(actor->Random, 50)) {
                        auto new_cr {engine->CrMngr.CreateCritterOnMap(fn("UnitTestRat"), nullptr, map.as_ptr(), pick_hex(), mdir {})};
                        Remember(actor, strex("creates critter {} on map {}", new_cr->GetId(), map->GetId()));
                        new_cr->SetLookDistance(50);
                    }
                    else {
                        auto new_cr {engine->CreateCritter(fn("UnitTestRat"), false)};
                        Remember(actor, strex("creates critter {}", new_cr->GetId()));
                        new_cr->SetLookDistance(50);

                        if (Chance(actor->Random, 70)) {
                            engine->EntityMngr.MakePersistent(new_cr, true, true);
                        }
                    }
                }
            }
            else if (kind < FIRST_MOVE) {
                if (cr) {
                    static std::atomic_int32_t last_number {};
                    cr->SetScaleFactor(++last_number);
                    Remember(actor, strex("changes critter {}", cr->GetId()));
                }
            }
            else if (kind < LAST_MOVE) {
                if (cr && map && Chance(actor->Random, 75)) {
                    Remember(actor, strex("moves critter {} to map {}", cr->GetId(), map->GetId()));
                    engine->MapMngr.TransferToMap(cr.as_ptr(), map.as_ptr(), pick_hex(), mdir {}, std::nullopt);
                }
                else if (cr) {
                    Remember(actor, strex("moves critter {} off the map", cr->GetId()));
                    engine->MapMngr.TransferOffMap(cr.as_ptr(), {});
                }
            }
            else if (kind < 46) {
                if (cr && cr->GetMapId()) {
                    for (ptr<Critter> other : copy_hold_ref(require_refcount_ptr(cr->GetParent<Map>())->GetCritters())) {
                        if (other != cr.as_ptr() && !other->GetIsAttached() && !cr->GetIsAttached() && !cr->HasAttachedCritters()) {
                            Remember(actor, strex("attaches critter {} to {}", cr->GetId(), other->GetId()));
                            cr->AttachToCritter(other);
                        }
                    }
                }
            }
            else if (kind < 58) {
                if (auto ids {stored_ids("Locations")}; !ids.empty()) {
                    ident_t id {ids[Pick(actor->Random, ids.size())]};
                    auto expected {OwnershipResult::Granted};

                    if (checks_result) {
                        string owner {engine->Node.GetOwner(DataBaseKey {id})};
                        expected = engine->EntityMngr.GetLocation(id) ? OwnershipResult::AlreadyLoaded : !owner.empty() && owner != actor->Name ? OwnershipResult::OtherNode : OwnershipResult::Granted;
                    }

                    auto result {OwnershipResult::None};
                    Remember(actor, strex("loads location {}", id));
                    (void)engine->TryLoadLocation(id, result);
                    Remember(actor, strex("  with result {}", static_cast<int32_t>(result)));

                    if (checks_result && !actor->HasInterfered) {
                        REQUIRE(result == expected);
                    }
                }
            }
            else if (kind < 66) {
                if (auto ids {stored_ids("Critters")}; !ids.empty()) {
                    ident_t id {ids[Pick(actor->Random, ids.size())]};
                    auto expected {OwnershipResult::Granted};

                    if (checks_result) {
                        string owner {engine->Node.GetOwner(DataBaseKey {id})};
                        bool in_location {IsInLocation(engine, engine->DbStorage.Get(fn("Critters"), id), id)};
                        expected = engine->EntityMngr.GetCritter(id) ? OwnershipResult::AlreadyLoaded : in_location ? OwnershipResult::Rejected : !owner.empty() && owner != actor->Name ? OwnershipResult::OtherNode : OwnershipResult::Granted;
                    }

                    auto result {OwnershipResult::None};
                    bool for_player {Chance(actor->Random, 15)};
                    Remember(actor, strex("loads critter {}{}", id, for_player ? " for a player" : ""));
                    (void)engine->TryLoadCritter(id, for_player, result);
                    Remember(actor, strex("  with result {}", static_cast<int32_t>(result)));

                    if (checks_result && !actor->HasInterfered) {
                        REQUIRE(result == expected);
                    }
                }
            }
            else if (kind < 74) {
                if (loc) {
                    Remember(actor, strex("unloads location {}", loc->GetId()));
                    engine->UnloadLocation(loc.as_ptr());
                }
            }
            else if (kind < 79) {
                if (cr) {
                    Remember(actor, strex("unloads critter {}", cr->GetId()));
                    engine->UnloadCritter(cr.as_ptr());
                }
            }
            else if (kind < 83) {
                if (loc && Chance(actor->Random, 20)) {
                    Remember(actor, strex("destroys location {}", loc->GetId()));
                    Doom(actor, loc.as_ptr(), true);
                    engine->MapMngr.DestroyLocation(loc.as_ptr());
                }
                else if (map && Chance(actor->Random, 20)) {
                    Remember(actor, strex("destroys map {}", map->GetId()));
                    Doom(actor, map.as_ptr(), true);
                    engine->MapMngr.DestroyMap(map.as_ptr());
                }
                else if (cr) {
                    Remember(actor, strex("destroys critter {}", cr->GetId()));
                    actor->Doomed.emplace(cr->GetId());
                    engine->CrMngr.DestroyCritter(cr.as_ptr());
                }
            }
            else if (kind < 89) {
                if (cr) {
                    bool persistent {Chance(actor->Random, 75)};
                    Remember(actor, strex("makes critter {} {}", cr->GetId(), persistent ? "persistent" : "temporary"));

                    if (!persistent) {
                        actor->Doomed.emplace(cr->GetId());
                    }

                    engine->EntityMngr.MakePersistent(cr.as_ptr(), persistent, true);
                }
            }
            else if (kind < 92) {
                if (loc) {
                    bool persistent {Chance(actor->Random, 60)};
                    Remember(actor, strex("makes location {} {}", loc->GetId(), persistent ? "persistent" : "temporary"));

                    if (!persistent) {
                        Doom(actor, loc.as_ptr(), false);
                    }

                    engine->EntityMngr.MakePersistent(loc.as_ptr(), persistent, true);
                }
            }
            else if (kind < 94) {
                if (cr && !cr->GetControlledByPlayer()) {
                    Remember(actor, strex("gives critter {} to a player", cr->GetId()));
                    cr->MarkIsForPlayer();
                }
                else if (cr) {
                    Remember(actor, strex("takes critter {} from its player", cr->GetId()));
                    cr->UnmarkIsForPlayer();
                }
            }
            else if (kind < 96) {
                if (cr && engine->EntityMngr.GetItemsCount() < MAX_ITEMS) {
                    auto new_item {engine->ItemMngr.CreateItem(fn("TestItem"), nullptr)};
                    Remember(actor, strex("gives item {} to critter {}", new_item->GetId(), cr->GetId()));
                    (void)engine->CrMngr.AddItemToCritter(cr.as_ptr(), new_item, false);
                }
            }
            else {
                if (item && cr && Chance(actor->Random, 60)) {
                    Remember(actor, strex("moves item {} to critter {}", item->GetId(), cr->GetId()));
                    (void)engine->ItemMngr.MoveItem(item.as_ptr(), cr.as_ptr());
                }
                else if (item && map) {
                    Remember(actor, strex("moves item {} to map {}", item->GetId(), map->GetId()));
                    (void)engine->ItemMngr.MoveItem(item.as_ptr(), map.as_ptr(), pick_hex(), mdir {});
                }
            }
        }

        static void RunStep(ptr<Actor> actor, int32_t interferences, bool check_results)
        {
            ptr<ServerEngine> engine {actor->Engine.as_ptr()};

            if (!engine->Lock(std::nullopt)) {
                return;
            }

            auto unlock {scope_exit([engine]() mutable noexcept { safe_call([&engine]() { engine->Unlock(); }); })};

            constexpr size_t MAX_ACTIONS {5};
            actor->CheckResults = check_results;

            for (size_t i {0}, count {1 + Pick(actor->Random, MAX_ACTIONS)}; i < count; i++) {
                actor->Interferences = interferences;
                actor->HasInterfered = false;
                Act(actor);
            }

            actor->Interferences = 0;
        }

        auto FindIndex(ptr<const Actor> actor) const -> int32_t
        {
            for (size_t i {0}; i < _actors.size(); i++) {
                if (_actors[i].as_ptr() == actor) {
                    return numeric_cast<int32_t>(i);
                }
            }

            return -1;
        }

        auto DecideWrite(int32_t index, const_span<DataBaseWrite> writes) -> DataBaseMemory::WriteFate
        {
            if (writes.empty()) {
                return DataBaseMemory::WriteFate::Apply;
            }
            if (_dyingNode == index && _changesLeft.fetch_sub(1) <= 0) {
                return DataBaseMemory::WriteFate::Vanish;
            }

            scoped_lock locker {_changesLocker};

            for (const auto& write : writes) {
                if (std::holds_alternative<ident_t>(write.RecordId)) {
                    _changes.emplace_back(StoredChange {.Type = write.Type, .Record = {string {write.CollectionName.as_str()}, std::get<ident_t>(write.RecordId).underlying_value()}, .Doc = write.Doc ? write.Doc->Copy() : AnyData::Document {}});
                }
            }

            return DataBaseMemory::WriteFate::Apply;
        }

        // Any of these changes can have been the last one of its process, and whoever keeps its record has to be found again
        void ApplyChanges()
        {
            vector<StoredChange> changes {};

            {
                scoped_lock locker {_changesLocker};

                changes = std::exchange(_changes, {});
            }

            for (auto& change : changes) {
                switch (change.Type) {
                case DataBaseChangeType::Insert:
                    _records[change.Record] = std::move(change.Doc);
                    break;
                case DataBaseChangeType::Update:
                    for (const auto& [key, value] : change.Doc) {
                        _records[change.Record].Assign(key, value.Copy());
                    }

                    break;
                case DataBaseChangeType::Delete:
                    _records.erase(change.Record);
                    break;
                }

                _checkedChanges++;

                for (ident_t id : _settlers) {
                    if (!CanBeFound(id)) {
                        FAIL(strex("Nobody finds critter {} after the change of {} {}", id, change.Record.first, change.Record.second).str());
                    }
                }
            }
        }

        // Alone or with the location and the map that its record names
        auto CanBeFound(ident_t cr_id) const -> bool
        {
            auto cr_it {_records.find({"Critters", cr_id.underlying_value()})};

            if (cr_it == _records.end()) {
                return false;
            }
            if (!cr_it->second.Contains("_InLocation") || !cr_it->second["_InLocation"].AsBool()) {
                return true;
            }

            int64_t map_id {ReadNumber(cr_it->second, "MapId")};
            auto map_it {_records.find({"Maps", map_id})};

            if (map_it == _records.end() || !ReadIds(map_it->second, "CritterIds").contains(cr_id)) {
                return false;
            }

            auto loc_it {_records.find({"Locations", ReadNumber(map_it->second, "LocId")})};
            return loc_it != _records.end() && ReadIds(loc_it->second, "MapIds").contains(ident_t {map_id});
        }

        // Everybody has stopped as intended, the dead ones after another start
        void StopAll()
        {
            for (auto& actor : _actors) {
                if (!actor->Engine) {
                    StartNode(actor);
                }

                actor->Engine = nullptr;
                _network.Stop(actor->Name);
            }
        }

        // The records of critters in an older world leave the place to the lists of the maps, which are never behind there
        void ForgetPlacements()
        {
            for (ident_t map_id : _network.GetIds("Maps")) {
                for (ident_t cr_id : ReadIds(_network.GetRecord("Maps", map_id), "CritterIds")) {
                    auto record {_network.GetRecord("Critters", cr_id)};

                    if (ReadNumber(record, "MapId") != map_id.underlying_value() || !IsListed(record, cr_id)) {
                        return;
                    }
                }
            }

            for (ident_t id : _network.GetIds("Critters")) {
                auto record {_network.GetRecord("Critters", id)};
                record.Erase("_InLocation");
                _network.EraseRecord("Critters", id);
                _network.PutRecord("Critters", id, record);
                _records[{"Critters", id.underlying_value()}] = std::move(record);
            }
        }

        void StartNode(ptr<Actor> actor)
        {
            auto engine {_network.Start(actor->Name)};
            actor->Engine = engine;

            auto listen {[actor](auto& event, string_view name, size_t entities_count = 1) mutable {
                Entity::EventCallbackData callback_data {};
                callback_data.Callback = [actor, name, entities_count](FuncCallData& call) mutable {
                    vector<ptr<ServerEntity>> entities {};

                    for (size_t i {0}; i < entities_count; i++) {
                        ptr<void> entity_data {call.ArgsData[i]};

                        if (auto entity {make_nptr(*cast_from_void<Entity**>(entity_data.get())).dyn_cast<ServerEntity>()}) {
                            entities.emplace_back(entity.as_ptr());
                        }
                    }

                    Interfere(actor, name, entities);

                    // Such an answer refuses a load
                    if (actor->Interferences > 0 && Chance(actor->Random, 5)) {
                        actor->HasInterfered = true;
                        return Entity::EventResult::StopChain;
                    }

                    return Entity::EventResult::ContinueChain;
                };
                callback_data.SubscriptionPtr = 1;
                callback_data.HasExplicitResult = true;
                event.Subscribe(std::move(callback_data));
            }};

            RunLocked(engine, [&]() {
                listen(engine->OnCritterTransfer, "OnCritterTransfer", 2);
                listen(engine->OnOffMapCritterIn, "OnOffMapCritterIn");
                listen(engine->OnOffMapCritterOut, "OnOffMapCritterOut");
                listen(engine->OnLocationInit, "OnLocationInit");
                listen(engine->OnLocationFinish, "OnLocationFinish");
                listen(engine->OnLocationLoad, "OnLocationLoad");
                listen(engine->OnLocationUnload, "OnLocationUnload");
                listen(engine->OnMapInit, "OnMapInit");
                listen(engine->OnMapFinish, "OnMapFinish");
                listen(engine->OnMapCritterIn, "OnMapCritterIn", 2);
                listen(engine->OnMapCritterOut, "OnMapCritterOut", 2);
                listen(engine->OnCritterPreLoad, "OnCritterPreLoad");
                listen(engine->OnCritterInit, "OnCritterInit");
                listen(engine->OnCritterFinish, "OnCritterFinish");
                listen(engine->OnCritterLoad, "OnCritterLoad");
                listen(engine->OnCritterUnload, "OnCritterUnload");
                listen(engine->OnCritterSendInitialInfo, "OnCritterSendInitialInfo");
                listen(engine->OnCritterItemMoved, "OnCritterItemMoved");
            });
        }

        void Check()
        {
            string trace {};

            for (auto& actor : _actors) {
                trace += strex("{}:\n  {}\n", actor->Name, strex("\n  ").join(actor->Trace)).str();
            }

            CAPTURE(_steps, trace);
            REQUIRE(_network.FindOwnershipFaults() == "");

            for (auto& actor : _actors) {
                for (ident_t id : std::exchange(actor->Doomed, {})) {
                    _settlers.erase(id);
                }
            }

            ApplyChanges();

            set<ident_t> loaded {};
            set<ident_t> settlers {};

            for (auto& actor : _actors) {
                if (actor->Engine) {
                    ptr<ServerEngine> engine {actor->Engine.as_ptr()};
                    RunLocked(engine, [&]() { CheckMemory(actor, loaded, settlers); });
                }
            }

            // The others wait for somebody who loads them
            for (ident_t id : _settlers) {
                if (!loaded.contains(id)) {
                    settlers.emplace(id);
                }
            }

            _settlers = std::move(settlers);
        }

        // The helpers of the network compare the owners. This is about the records and what they have to say
        void CheckMemory(ptr<Actor> actor, set<ident_t>& loaded, set<ident_t>& settlers)
        {
            ptr<ServerEngine> engine {actor->Engine.as_ptr()};
            CoverWorld(engine);

            if (actor->Name.empty()) {
                auto unloaded_count {std::ranges::count_if(_network.GetIds("Locations"), [&engine](ident_t id) { return !engine->EntityMngr.GetLocation(id); })};
                REQUIRE(engine->EntityMngr.GetUnloadedLocationsCount() == numeric_cast<size_t>(unloaded_count));
            }

            for (auto& entity : engine->EntityMngr.GetEntities()) {
                ident_t id {entity->GetId()};
                CAPTURE(actor->Name, entity->GetTypeName(), id);
                REQUIRE_FALSE(entity->IsDestroying());
                loaded.emplace(id);

                auto record {_network.GetRecord(entity->GetTypeNamePlural().as_str(), id)};
                REQUIRE(record.Empty() != entity->IsPersistent());

                if (record.Empty() || !entity->IsPersistent()) {
                    continue;
                }

                if (auto loc {entity.dyn_cast<Location>()}) {
                    REQUIRE(ReadIds(record, "MapIds") == CollectIds(loc->GetMaps()));
                }
                else if (auto map {entity.dyn_cast<Map>()}) {
                    REQUIRE(ReadIds(record, "CritterIds") == CollectIds(map->GetCritters()));
                    REQUIRE(ReadIds(record, "ItemIds") == CollectIds(map->GetItems()));
                }
                else if (auto cr {entity.dyn_cast<Critter>()}) {
                    REQUIRE(ReadNumber(record, "ScaleFactor") == cr->GetScaleFactor());
                    REQUIRE(ReadIds(record, "ItemIds") == CollectIds(cr->GetInvItems()));

                    // Off the map the record may still name the last one, and says that this counts for nothing
                    if (auto cr_map {cr->GetParent<Map>()}) {
                        REQUIRE(ReadNumber(record, "MapId") == cr_map->GetId().underlying_value());
                    }

                    if (cr->IsExplicitlyPersistent()) {
                        settlers.emplace(id);
                    }
                }
                else if (auto item {entity.dyn_cast<Item>()}) {
                    REQUIRE(ReadNumber(record, "CritterId") == item->GetCritterId().underlying_value());
                    REQUIRE(ReadNumber(record, "MapId") == item->GetMapId().underlying_value());
                }
            }

            CheckCompanions(engine);
        }

        // They share their map, and nobody keeps a pointer to one that has gone
        static void CheckCompanions(ptr<ServerEngine> engine)
        {
            auto critters {engine->EntityMngr.GetCritters()};

            for (ptr<Critter> cr : critters) {
                CAPTURE(cr->GetId());

                for (ptr<Critter> rider : cr->GetAttachedCritters()) {
                    REQUIRE(std::ranges::any_of(critters, [rider](ptr<const Critter> other) { return other == rider; }));
                    REQUIRE(rider->GetAttachMaster() == cr->GetId());
                    REQUIRE(rider->GetMapId() == cr->GetMapId());
                }

                if (cr->GetIsAttached()) {
                    REQUIRE(FindCritter(engine, cr->GetAttachMaster())->HasAttachedCritters());
                }
            }
        }

        // What the record says, or the lists of the map and its location when it says nothing
        static auto IsInLocation(ptr<ServerEngine> engine, const AnyData::Document& cr_doc, ident_t cr_id) -> bool
        {
            if (cr_doc.Contains("_InLocation")) {
                return cr_doc["_InLocation"].AsBool();
            }

            auto get_record {[engine](string_view collection, ident_t id) mutable { return id ? engine->DbStorage.Get(engine->Hashes.to_hashed_string(collection), id) : AnyData::Document {}; }};
            ident_t map_id {ReadNumber(cr_doc, "MapId")};
            auto map_doc {get_record("Maps", map_id)};
            return ReadIds(map_doc, "CritterIds").contains(cr_id) && ReadIds(get_record("Locations", ident_t {ReadNumber(map_doc, "LocId")}), "MapIds").contains(map_id);
        }

        // The location and the map of the record bring the critter back
        auto IsListed(const AnyData::Document& cr_doc, ident_t cr_id) const -> bool
        {
            ident_t map_id {ReadNumber(cr_doc, "MapId")};
            auto map_doc {map_id ? _network.GetRecord("Maps", map_id) : AnyData::Document {}};
            ident_t loc_id {ReadNumber(map_doc, "LocId")};
            return ReadIds(map_doc, "CritterIds").contains(cr_id) && loc_id && ReadIds(_network.GetRecord("Locations", loc_id), "MapIds").contains(map_id);
        }

        // Whoever has a record and comes back with its holder
        template<typename T>
        static auto CollectIds(T&& entities) -> set<ident_t>
        {
            set<ident_t> ids {};

            for (auto entity : entities) {
                bool is_listed {entity->IsPersistent()};

                if constexpr (std::is_same_v<decltype(entity), ptr<Critter>>) {
                    is_listed &= !entity->GetControlledByPlayer();
                }

                if (is_listed) {
                    ids.emplace(entity->GetId());
                }
            }

            return ids;
        }

        static auto ReadIds(const AnyData::Document& doc, const string& key) -> set<ident_t>
        {
            set<ident_t> ids {};

            if (doc.Contains(key)) {
                for (const auto& value : doc[key].AsArray()) {
                    ids.emplace(value.AsInt64());
                }
            }

            return ids;
        }

        static auto ReadNumber(const AnyData::Document& doc, const string& key) -> int64_t { return doc.Contains(key) ? doc[key].AsInt64() : 0; }

        std::atomic_int32_t _dyingNode {-1}; // The hook of the network uses these two
        std::atomic_int32_t _changesLeft {};
        mutex _changesLocker {};
        vector<StoredChange> _changes FO_TSA_GUARDED_BY(_changesLocker) {}; // Since the last check
        map<pair<string, int64_t>, AnyData::Document> _records {}; // As the storage has them after the changes that are checked
        random_generator _random;
        vector<unique_ptr<Actor>> _actors {};
        TestNetwork _network {};
        set<ident_t> _settlers {}; // Critters that keep their records whatever happens
        int32_t _steps {};
        int32_t _checkedChanges {};
    };
}

// Seconds of a random life in the default set
TEST_CASE("PartsHaveOneOwnerInARandomLife")
{
    uint64_t seed {GENERATE(as<uint64_t> {}, 1, 2)};
    vector<string> names {GENERATE(as<vector<string>> {}, vector<string> {"Alpha", "Beta", "Gamma"}, vector<string> {""})};
    CAPTURE(seed, names.size());
    RandomLife life {seed, names};

    for (int32_t i {0}; i < 60; i++) {
        life.Step();
    }

    life.Finish();
}

// Minutes of it. FO_TEST_LIFE_SEED tells where to begin, so several processes can live different lives at the same time
TEST_CASE("PartsHaveOneOwnerInALongRandomLife", "[.]")
{
    nptr<const char> first_seed {std::getenv("FO_TEST_LIFE_SEED")};
    uint64_t seed {GENERATE(range(uint64_t {0}, uint64_t {20})) + (first_seed ? numeric_cast<uint64_t>(strvex(first_seed.get()).to_int64()) : 100)};
    vector<string> names {GENERATE(as<vector<string>> {}, vector<string> {"Alpha", "Beta", "Gamma"}, vector<string> {"Alpha", "Beta"}, vector<string> {""})};
    CAPTURE(seed, names.size());
    RandomLife life {seed, names};

    for (int32_t i {0}; i < 400; i++) {
        life.Step();
    }

    life.Finish();
}

FO_END_NAMESPACE
