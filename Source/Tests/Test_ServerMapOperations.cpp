// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Item.h"
#include "Location.h"
#include "Test_ServerMapOperationsHelpers.h"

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
auto Server_Game_GetStaticItemsForProtoMap(ptr<ServerEngine> server, ptr<ProtoMap> proto) -> vector<refcount_ptr<StaticItem>>;
auto Server_Game_GetDynamicItemBilletsForProtoMap(ptr<ServerEngine> server, ptr<ProtoMap> proto) -> vector<refcount_ptr<StaticItem>>;
auto Server_Game_CallStaticItemFunction(ptr<ServerEngine> server, ptr<Critter> cr, ptr<StaticItem> staticItem, nptr<Item> usedItem, any_t param) -> bool;
auto Server_Item_AddItem(ptr<Item> self, hstring pid) -> ptr<Item>;
auto Server_Item_AddItem(ptr<Item> self, ptr<ProtoItem> proto) -> ptr<Item>;
auto Server_Item_SetupScriptEx(ptr<Item> self, hstring initFunc) -> void;
auto Server_Item_GetFootprintHexes(ptr<Item> self) -> vector<mpos>;
auto Server_Map_GetStaticItemFootprintHexes(ptr<Map> self, ptr<StaticItem> staticItem) -> vector<mpos>;
auto Server_Map_GetItemFootprintHexes(ptr<Map> self, ptr<ProtoItem> proto, mpos hex, mdir dir) -> vector<mpos>;
auto Common_Game_GetSpriteAngles(ptr<BaseEngine> engine, hstring picMap) -> vector<int16_t>;
auto Common_Game_ResolveSpriteAngle(ptr<BaseEngine> engine, hstring picMap, mdir dir) -> mdir;
auto Server_Map_IsMoveDestination(ptr<Map> self, mpos hex, CritterFindType findType, nptr<Critter> ignoreCr) -> bool;
auto Server_Location_Regenerate(ptr<Location> self) -> void;
auto Server_Map_RemoveStaticItem(ptr<Map> self, ptr<StaticItem> staticItem) -> bool;
auto Server_Item_SetupScriptEx(ptr<Item> self, hstring initFunc) -> void;
auto Server_Item_AddItem(ptr<Item> self, hstring pid) -> ptr<Item>;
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
    CHECK(critter_billets.front().Id == ident_t {11});
    CHECK(critter_billets.front().Proto->GetProtoId() == static_critter_pid);
    CHECK(critter_billets.front().Hex == mpos {10, 11});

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
    CHECK(std::ranges::find(visible_field.StaticItems, visible_item.as_ptr()) != visible_field.StaticItems.end());
    CHECK(visible_field.MoveBlocked);
    CHECK(visible_field.ShootBlocked);

    const auto& hidden_field {static_map->GetField(mpos {14, 15})};
    CHECK(std::ranges::find(hidden_field.StaticItems, hidden_item.as_ptr()) != hidden_field.StaticItems.end());
    CHECK(hidden_field.MoveBlocked);
    CHECK(hidden_field.ShootBlocked);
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
            MakeMutableScriptHandle(static_item.as_ptr())->TriggerScriptFunc = ScriptFunc<void, ptr<Critter>, ptr<StaticItem>, bool, mdir> {&scripts[i]};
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

TEST_CASE("MapGenerateFiltersBilletsAndAddsStaticItemsBeforeSpawning", "[map]")
{
    string extra_items {"[$Name/Item]\n$Id = 34\n$Proto = TestItem\nOwnership = CritterInventory\nCritterId = 11\n"
                        "[$Name/Item]\n$Id = 35\n$Proto = TestItem\nOwnership = ItemContainer\nContainerId = 33\n"};
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources(msize {200, 200}, false, extra_items))};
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

    hstring loc_pid {server->Hashes.to_hashed_string("TestLocation")};
    hstring map_pid {server->Hashes.to_hashed_string("ContentMap")};
    hstring donor_pid {server->Hashes.to_hashed_string("StaticMap")};
    auto destination {server->MapMngr.CreateLocation(loc_pid, vector<hstring> {server->Hashes.to_hashed_string("TestMap")})};
    REQUIRE(destination->GetMaps().size() == 1);
    ptr<Map> target {destination->GetMaps().front()};

    auto donor_proto {server->GetProtoMap(donor_pid)};
    REQUIRE(donor_proto);
    auto donor_items {server->MapMngr.GetStaticMap(donor_proto)->GetStaticItems()};
    auto donor {std::ranges::find_if(donor_items, [](ptr<const StaticItem> item) { return item->GetId() == ident_t {21}; })};
    REQUIRE(donor != donor_items.end());

    int32_t calls {};
    vector<ident_t> live_ids {};
    vector<ident_t> static_ids {};
    vector<ident_t> dynamic_ids {};
    Entity::EventCallbackData callback {};
    callback.SubscriptionPtr = reinterpret_cast<uintptr_t>(&calls);
    callback.Callback = [&calls, &live_ids, &static_ids, &dynamic_ids, addition = MakeMutableScriptHandle(ptr<const StaticItem> {*donor})](FuncCallData& call) {
        calls++;
        auto map {NativeDataProvider::ReadTypedHandleSlot<Entity>(call.ArgsData[0]).dyn_cast<Map>()};
        FO_VERIFY_AND_THROW(map, "Map generation event carries no map");
        live_ids.clear();

        for (ptr<Critter> cr : map->GetCritters()) {
            live_ids.emplace_back(cr->GetId());
        }
        for (ptr<Item> item : map->GetItems()) {
            live_ids.emplace_back(item->GetId());
        }

        using Items = vector<ptr<StaticItem>>;
        optional<Items> static_storage {};
        optional<Items> dynamic_storage {};
        auto& statics {NativeDataCaller::ConvertArg<Items&>(call.ArgsData[1], *call.Accessor, static_storage)};
        auto& dynamics {NativeDataCaller::ConvertArg<Items&>(call.ArgsData[2], *call.Accessor, dynamic_storage)};

        static_ids.clear();
        dynamic_ids.clear();

        for (auto item : statics) {
            static_ids.emplace_back(item->GetId());
        }
        for (auto item : dynamics) {
            dynamic_ids.emplace_back(item->GetId());
        }

        if (calls == 1) {
            // Leave a container child in the list without its parent. It must not be spawned loose
            statics.erase(std::ranges::remove_if(statics, [](ptr<StaticItem> item) { return item->GetId() == ident_t {31}; }).begin(), statics.end());
            statics.emplace_back(addition);
            dynamics.erase(std::ranges::remove_if(dynamics, [](ptr<StaticItem> item) { return item->GetId() != ident_t {35}; }).begin(), dynamics.end());
            NativeDataCaller::ReturnArg<Items&>(call.ArgsData[1], *call.Accessor, static_storage);
            NativeDataCaller::ReturnArg<Items&>(call.ArgsData[2], *call.Accessor, dynamic_storage);
        }
        else if (calls == 3) {
            statics.clear();
            NativeDataCaller::ReturnArg<Items&>(call.ArgsData[1], *call.Accessor, static_storage);
        }

        return Entity::EventResult::ContinueChain;
    };
    server->OnMapGenerate.Subscribe(std::move(callback));
    auto unsubscribe {scope_exit([&server, &calls]() noexcept { server->OnMapGenerate.Unsubscribe(reinterpret_cast<uintptr_t>(&calls)); })};

    auto location {server->MapMngr.CreateLocation(loc_pid, vector<hstring> {map_pid})};
    REQUIRE(location->GetMaps().size() == 1);
    ptr<Map> map {location->GetMaps().front()};
    vector<ident_t> original_static {ident_t {31}, ident_t {32}};
    vector<ident_t> original_dynamic {ident_t {33}, ident_t {34}, ident_t {35}};
    REQUIRE(calls == 1);
    CHECK(live_ids.empty());
    CHECK(std::ranges::is_permutation(static_ids, original_static));
    CHECK(std::ranges::is_permutation(dynamic_ids, original_dynamic));

    // A script reads the same placements from the prototype: a map item, a critter's item and a container's item
    ptr<ProtoMap> script_proto {make_ptr(const_cast<ProtoMap*>(std::addressof(*map->GetProtoMap())))};
    vector<ident_t> proto_dynamic_ids {vec_transform(Server_Game_GetDynamicItemBilletsForProtoMap(server, script_proto), [](const refcount_ptr<StaticItem>& item) { return item->GetId(); })};
    CHECK(std::ranges::is_permutation(proto_dynamic_ids, original_dynamic));
    CHECK(map->GetItems().empty());
    REQUIRE(map->GetCritters().size() == 1);
    CHECK_FALSE(map->GetCritters().front()->HasItems());

    CHECK(map->GetRemovedStaticItemIds() == vector<ident_t> {ident_t {31}});
    CHECK_FALSE(map->GetStaticItem(ident_t {31}));
    CHECK(map->IsHexMovable(mpos {2, 3}));
    CHECK_FALSE(map->IsHexMovable(mpos {15, 15}));

    ident_t added_id {21};
    auto added {map->GetStaticItem(added_id)};
    REQUIRE(added);
    CHECK(map->IsRuntimeStaticItem(added_id));
    CHECK(added->GetHex() == mpos {12, 13});
    CHECK_FALSE(map->IsHexMovable(mpos {12, 13}));

    // Explicit placement bypasses the event and resolves both kinds of owner in the source map
    auto placed {server->MapMngr.GenerateContent(target, map->GetProtoMap(), mpos {50, 60})};
    CHECK(calls == 1);
    REQUIRE(placed.size() == 2);
    auto imported_critter {target->GetCritter(placed[0])};
    auto imported_item {target->GetItem(placed[1])};
    REQUIRE(imported_critter);
    REQUIRE(imported_item);
    CHECK(imported_critter->GetInvItems().size() == 1);
    CHECK(imported_item->HasInnerItems());

    // Unloading the event addition must leave an independently placed copy intact
    vector<ident_t> other_ids {server->MapMngr.LoadRuntimeStaticItems(map, donor_proto, mpos {8, 8}, mpos {12, 13}, msize {1, 1}, 1000)};
    REQUIRE(other_ids.size() == 1);

    vector<ident_t> event_ids {added_id};
    server->MapMngr.UnloadRuntimeStaticItems(map, event_ids);
    CHECK_FALSE(map->HasStaticItem(added_id));
    CHECK(map->IsHexMovable(mpos {12, 13}));
    CHECK(map->IsRuntimeStaticItem(other_ids.front()));
    CHECK_FALSE(map->IsHexMovable(mpos {8, 8}));

    // An unchanged selection on regeneration sees only the surviving baked placement
    server->MapMngr.RegenerateMap(map);
    REQUIRE(calls == 2);
    CHECK(static_ids == vector<ident_t> {ident_t {32}});
    CHECK(map->GetRemovedStaticItemIds() == vector<ident_t> {ident_t {31}});
    CHECK(map->GetStaticItem(ident_t {32}));
    CHECK(map->IsRuntimeStaticItem(other_ids.front()));

    // Clearing that selection removes only the survivor and preserves the independent layer
    server->MapMngr.RegenerateMap(map);
    REQUIRE(calls == 3);
    CHECK(static_ids == vector<ident_t> {ident_t {32}});
    CHECK(std::ranges::is_permutation(map->GetRemovedStaticItemIds(), original_static));
    CHECK(map->IsRuntimeStaticItem(other_ids.front()));

    REQUIRE(map->GetCritters().size() == 1);
    REQUIRE(map->GetItems().size() == 1);
    vector<ident_t> replaced_ids {map->GetCritters().front()->GetId(), map->GetItems().front()->GetId()};
    server->MapMngr.RegenerateMap(map);
    REQUIRE(calls == 4);

    // The old critters and items leave only after the selection is accepted
    CHECK(live_ids == replaced_ids);
    CHECK_FALSE(map->GetCritter(replaced_ids[0]));
    CHECK_FALSE(map->GetItem(replaced_ids[1]));
    CHECK(static_ids.empty());
    CHECK(std::ranges::is_permutation(dynamic_ids, original_dynamic));
    CHECK(std::ranges::is_permutation(map->GetRemovedStaticItemIds(), original_static));
    CHECK_FALSE(map->GetStaticItem(ident_t {31}));
    CHECK_FALSE(map->GetStaticItem(ident_t {32}));
    CHECK_FALSE(map->HasStaticItem(added_id));
    CHECK(map->IsHexMovable(mpos {2, 3}));
    CHECK(map->IsHexMovable(mpos {12, 13}));
    CHECK(map->IsHexMovable(mpos {15, 15}));
    CHECK(map->IsRuntimeStaticItem(other_ids.front()));
    CHECK_FALSE(map->IsHexMovable(mpos {8, 8}));

    server->MapMngr.UnloadRuntimeStaticItems(map, other_ids);
    CHECK(map->IsHexMovable(mpos {8, 8}));

    REQUIRE(map->GetItems().size() == 1);
    CHECK(map->GetItems().front()->HasInnerItems());
    REQUIRE(map->GetCritters().size() == 1);
    CHECK(map->GetCritters().front()->GetInvItems().size() == 1);
}

TEST_CASE("MapGenerateRejectsSelectionBeforeChangingTheMap", "[map]")
{
    string extra_items {"[$Name/Item]\n$Id = 34\n$Proto = TestItem\nHex = 8 9\n"
                        "[$Name/Item]\n$Id = 35\n$Proto = TestStaticItem\nHex = 12 3\n"};
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources(msize {200, 200}, false, extra_items))};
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

    hstring loc_pid {server->Hashes.to_hashed_string("TestLocation")};
    hstring map_pid {server->Hashes.to_hashed_string("ContentMap")};
    auto map_proto {server->GetProtoMap(map_pid)};
    auto donor_proto {server->GetProtoMap(server->Hashes.to_hashed_string("StaticMap"))};
    auto wide_proto {server->GetProtoMap(server->Hashes.to_hashed_string("TriggerMap"))};
    REQUIRE(map_proto);
    REQUIRE(donor_proto);
    REQUIRE(wide_proto);
    ptr<StaticItem> donor_item {MakeMutableScriptHandle(server->MapMngr.GetStaticMap(donor_proto)->GetStaticItem(ident_t {21}).as_ptr())};
    ptr<StaticItem> removed_item {MakeMutableScriptHandle(server->MapMngr.GetStaticMap(map_proto)->GetStaticItem(ident_t {31}).as_ptr())};
    ptr<StaticItem> far_static {MakeMutableScriptHandle(ptr<const StaticItem> {server->MapMngr.GetStaticMap(wide_proto)->GetStaticItems().front()})};
    REQUIRE(far_static->GetHex().x >= 16);

    // A dynamic placement of a larger map than the destination
    auto item_proto {server->GetProtoItem(server->Hashes.to_hashed_string("TestItem"))};
    REQUIRE(item_proto);
    Properties far_props {item_proto->GetProperties()->Copy()};
    ItemProperties far_view {far_props};
    far_view.SetHex(mpos {40, 40});
    auto far_dynamic {safe_alloc::make_refcounted<StaticItem>(server.get(), ident_t {77}, item_proto, make_nptr(&far_props), wide_proto->GetProtoId())};
    far_dynamic->SetEntityLock(nullptr);

    using Items = vector<ptr<StaticItem>>;
    function<void(Items&, Items&)> edit {};
    vector<ident_t> offered_ids {};
    uintptr_t subscription_id {reinterpret_cast<uintptr_t>(&edit)};
    Entity::EventCallbackData callback {};
    callback.SubscriptionPtr = subscription_id;
    callback.Callback = [&edit, &offered_ids](FuncCallData& call) {
        optional<Items> static_storage {};
        optional<Items> dynamic_storage {};
        auto& statics {NativeDataCaller::ConvertArg<Items&>(call.ArgsData[1], *call.Accessor, static_storage)};
        auto& dynamics {NativeDataCaller::ConvertArg<Items&>(call.ArgsData[2], *call.Accessor, dynamic_storage)};
        offered_ids.clear();

        for (auto item : statics) {
            offered_ids.emplace_back(item->GetId());
        }

        if (edit) {
            edit(statics, dynamics);
            NativeDataCaller::ReturnArg<Items&>(call.ArgsData[1], *call.Accessor, static_storage);
            NativeDataCaller::ReturnArg<Items&>(call.ArgsData[2], *call.Accessor, dynamic_storage);
        }

        return Entity::EventResult::ContinueChain;
    };
    server->OnMapGenerate.Subscribe(std::move(callback));
    auto unsubscribe {scope_exit([&]() noexcept { server->OnMapGenerate.Unsubscribe(subscription_id); })};

    edit = [&](Items& statics, Items&) {
        std::erase_if(statics, [](ptr<StaticItem> item) { return item->GetId() == ident_t {31}; });
        statics.emplace_back(donor_item);
    };
    auto location {server->MapMngr.CreateLocation(loc_pid, vector<hstring> {map_pid})};
    ptr<Map> map {location->GetMaps().front()};

    auto take_state {[&map] {
        vector<vector<ident_t>> state {map->GetRemovedStaticItemIds(), {}, {}, {}};

        for (ptr<const StaticItem> item : map->GetStaticItems()) {
            state[1].emplace_back(item->GetId());
        }
        for (ptr<Critter> cr : map->GetCritters()) {
            state[2].emplace_back(cr->GetId());
        }
        for (ptr<Item> item : map->GetItems()) {
            state[3].emplace_back(item->GetId());
        }

        return state;
    }};
    vector<vector<ident_t>> state {take_state()};
    REQUIRE(state[0] == vector<ident_t> {ident_t {31}});
    REQUIRE(state[1] == vector<ident_t> {ident_t {32}, ident_t {35}, ident_t {21}});
    REQUIRE(state[2].size() == 1);
    REQUIRE(state[3].size() == 2);

    SECTION("a wrong list leaves the regenerated map as it was")
    {
        auto check_rejected {[&](string_view what, auto wrong_edit) {
            INFO(what);

            // Each wrong entry comes together with an omission that is right on its own
            edit = [&wrong_edit](Items& statics, Items& dynamics) {
                std::erase_if(statics, [](ptr<StaticItem> item) { return item->GetId() == ident_t {35}; });
                wrong_edit(statics, dynamics);
            };
            CHECK_THROWS(server->MapMngr.RegenerateMap(map));
            CHECK(offered_ids == vector<ident_t> {ident_t {32}, ident_t {35}});
            CHECK(take_state() == state);
        }};

        // A script list hands its empty entry over the same way, past the constructors that refuse null
        nptr<StaticItem> empty {};
        ptr<ptr<StaticItem>> empty_entry {cast_from_void<ptr<StaticItem>*>(make_ptr(&empty).void_cast())};
        check_rejected("null among dynamic items", [&](Items&, Items& dynamics) { dynamics.emplace_back(*empty_entry); });
        check_rejected("null among static items", [&](Items& statics, Items&) { statics.emplace_back(*empty_entry); });
        check_rejected("dynamic item twice", [](Items&, Items& dynamics) { dynamics.emplace_back(dynamics.front()); });
        check_rejected("static item among dynamic ones", [&](Items&, Items& dynamics) { dynamics.emplace_back(donor_item); });
        check_rejected("dynamic item outside the map", [&](Items&, Items& dynamics) { dynamics.emplace_back(far_dynamic); });
        check_rejected("static item twice", [](Items& statics, Items&) { statics.emplace_back(statics.front()); });
        check_rejected("dynamic item among static ones", [](Items& statics, Items& dynamics) { statics.emplace_back(dynamics.front()); });
        check_rejected("static item outside the map", [&](Items& statics, Items&) { statics.emplace_back(far_static); });
        check_rejected("static item already added", [&](Items& statics, Items&) { statics.emplace_back(donor_item); });
        check_rejected("static item removed for good", [&](Items& statics, Items&) { statics.emplace_back(removed_item); });

        edit = {};
        server->MapMngr.RegenerateMap(map);
        vector<vector<ident_t>> regenerated {take_state()};
        CHECK(regenerated[0] == state[0]);
        CHECK(regenerated[1] == state[1]);
        CHECK(regenerated[2].size() == 1);
        CHECK(regenerated[2] != state[2]);
        CHECK(regenerated[3].size() == 2);
        CHECK(regenerated[3] != state[3]);
    }

    SECTION("a wrong list at creation leaves the map without content")
    {
        edit = [](Items& statics, Items&) {
            std::erase_if(statics, [](ptr<StaticItem> item) { return item->GetId() == ident_t {35}; });
            statics.emplace_back(statics.front());
        };
        CHECK_THROWS_WITH(server->MapMngr.CreateMap(map_pid, location), Catch::Matchers::ContainsSubstring("Duplicate static map placement"));

        REQUIRE(location->GetMaps().size() == 2);
        ptr<Map> unfinished {location->GetMaps().back()};
        CHECK_FALSE(unfinished->HasCritters());
        CHECK_FALSE(unfinished->HasItems());
        CHECK(unfinished->GetRemovedStaticItemIds().empty());
        CHECK(take_state() == state);
    }

    SECTION("a wrong list for the second map of a new location keeps the first one filled but not initialized")
    {
        int32_t selections {};
        int32_t inits {};
        edit = [&selections](Items& statics, Items&) {
            if (++selections == 2) {
                statics.emplace_back(statics.front());
            }
        };
        Entity::EventCallbackData init_callback {};
        init_callback.SubscriptionPtr = reinterpret_cast<uintptr_t>(&inits);
        init_callback.Callback = [&inits](FuncCallData&) {
            inits++;
            return Entity::EventResult::ContinueChain;
        };
        server->OnMapInit.Subscribe(std::move(init_callback));
        auto init_unsubscribe {scope_exit([&]() noexcept { server->OnMapInit.Unsubscribe(reinterpret_cast<uintptr_t>(&inits)); })};

        vector<hstring> map_pids {map_pid, map_pid, map_pid};
        CHECK_THROWS_WITH(server->MapMngr.CreateLocation(loc_pid, map_pids), Catch::Matchers::ContainsSubstring("Duplicate static map placement"));
        CHECK(selections == 2);
        CHECK(inits == 0);

        auto locations {server->EntityMngr.GetLocations()};
        auto leftover {std::ranges::find_if(locations, [location](const refcount_ptr<Location>& entry) { return entry->GetId() != location->GetId(); })};
        REQUIRE(locations.size() == 2);
        REQUIRE(leftover != locations.end());
        auto leftover_maps {(*leftover)->GetMaps()};
        REQUIRE(leftover_maps.size() == 2);
        CHECK(leftover_maps[0]->GetCritters().size() == 1);
        CHECK(leftover_maps[0]->GetItems().size() == 2);
        CHECK_FALSE(leftover_maps[1]->HasCritters());
        CHECK_FALSE(leftover_maps[1]->HasItems());
    }

    SECTION("a runtime copy that leaves its map during the event lives until the event ends")
    {
        edit = {};
        auto other_location {server->MapMngr.CreateLocation(loc_pid, vector<hstring> {donor_proto->GetProtoId()})};
        ptr<Map> other_map {other_location->GetMaps().front()};
        auto load_copy {[&](ptr<Map> owner) { return server->MapMngr.LoadRuntimeStaticItems(owner, donor_proto, mpos {8, 8}, mpos {12, 13}, msize {1, 1}, 1000).front(); }};
        auto unload_copy {[&](ident_t id) { server->MapMngr.UnloadRuntimeStaticItems(map, vector<ident_t> {id}); }};

        // The sync context keeps a destroyed map and its copies longer than the event, so only the event's own reference is counted
        auto check_held {[&](string_view what, ptr<Map> owner, auto choose_copy, auto take_off) {
            INFO(what);
            refcount_nptr<const StaticItem> copy {};
            int32_t refs_during_event {};
            edit = [&](Items& statics, Items&) {
                ident_t copy_id {choose_copy()};
                copy = owner->GetStaticItem(copy_id).as_ptr().hold_ref();
                take_off(copy_id);
                refs_during_event = copy->GetRefCount();
                statics.emplace_back(MakeMutableScriptHandle(copy.as_ptr()));
            };
            CHECK_THROWS_WITH(server->MapMngr.RegenerateMap(map), Catch::Matchers::ContainsSubstring("Expected a static map placement"));
            CHECK(copy->GetRefCount() == refs_during_event - 1);
            CHECK(map->GetItems().size() == 2);
        }};
        check_held("copy that stood on the map", map, [] { return ident_t {21}; }, unload_copy);
        CHECK_FALSE(map->HasStaticItem(ident_t {21}));
        check_held("copy loaded by the handler", map, [&] { return load_copy(map); }, unload_copy);
        check_held("copy of a map destroyed by the handler", other_map, [&] { return load_copy(other_map); }, [&](ident_t) { server->MapMngr.DestroyMap(other_map); });

        // Without a running event the map alone keeps its copy
        auto copy {map->GetStaticItem(load_copy(map)).as_ptr().hold_ref()};
        unload_copy(copy->GetId());
        CHECK(copy->GetRefCount() == 1);
    }

    SECTION("a shared placement takes no script, no inner item and no persistence")
    {
        CHECK_THROWS_WITH(Server_Item_SetupScriptEx(donor_item, map_pid), Catch::Matchers::ContainsSubstring("Static item is shared between maps"));
        CHECK_THROWS_WITH(Server_Item_AddItem(donor_item, item_proto->GetProtoId()), Catch::Matchers::ContainsSubstring("Static item is shared between maps"));
        CHECK_FALSE(donor_item->GetInitScript());
        CHECK_FALSE(donor_item->HasInnerItems());
        CHECK_THROWS_WITH(server->EntityMngr.MakePersistent(donor_item, true, true), Catch::Matchers::ContainsSubstring("Can't change persistence of static item"));
        CHECK_FALSE(donor_item->IsExplicitlyPersistent());
    }

    SECTION("a restored map hides its removed items before any script runs on it")
    {
        edit = {};
        auto saved {server->MapMngr.CreateLocation(loc_pid, vector<hstring> {donor_proto->GetProtoId()})};
        ptr<Map> saved_map {saved->GetMaps().front()};
        server->CrMngr.DestroyCritter(saved_map->GetCritters().front());
        REQUIRE(saved_map->RemoveStaticItem(ident_t {21}));
        server->EntityMngr.MakePersistent(saved, true, true);
        server->DbStorage.WaitCommitChanges();

        hstring loc_collection {server->Hashes.to_hashed_string("Locations")};
        hstring map_collection {server->Hashes.to_hashed_string("Maps")};
        ident_t saved_loc_id {saved->GetId()};
        ident_t saved_map_id {saved_map->GetId()};
        auto loc_doc {server->DbStorage.Get(loc_collection, saved_loc_id)};
        auto map_doc {server->DbStorage.Get(map_collection, saved_map_id)};
        server->MapMngr.DestroyLocation(saved);
        server->DbStorage.WaitCommitChanges();
        server->DbStorage.Insert(loc_collection, saved_loc_id, loc_doc);
        server->DbStorage.Insert(map_collection, saved_map_id, map_doc);
        server->DbStorage.WaitCommitChanges();

        bool is_error {};
        auto restored {server->EntityMngr.LoadLocation(saved_loc_id, is_error)};
        REQUIRE(restored);
        CHECK_FALSE(is_error);
        ptr<Map> restored_map {restored->GetMaps().front()};
        CHECK_FALSE(restored_map->IsInitCalled());
        CHECK_FALSE(restored_map->GetStaticItem(ident_t {21}));
        CHECK(restored_map->IsHexMovable(mpos {12, 13}));

        server->MapMngr.RegenerateMap(restored_map);
        CHECK(offered_ids == vector<ident_t> {ident_t {22}});
        CHECK(restored_map->GetRemovedStaticItemIds() == vector<ident_t> {ident_t {21}});
        server->MapMngr.DestroyLocation(restored);
    }

    SECTION("a location goes on past the maps its handlers destroy")
    {
        edit = {};
        auto doomed {server->MapMngr.CreateMap(map_pid, location).hold_ref()};
        auto last {server->MapMngr.CreateMap(map_pid, location)};
        ident_t last_item_id {last->GetItems().front()->GetId()};
        edit = [&](Items&, Items&) {
            if (!doomed->IsDestroyed()) {
                server->MapMngr.DestroyMap(doomed);
            }
        };

        Server_Location_Regenerate(location);
        CHECK(doomed->IsDestroyed());
        REQUIRE(location->GetMaps().size() == 2);
        REQUIRE(last->GetItems().size() == 2);
        CHECK_FALSE(last->GetItem(last_item_id));
    }

    SECTION("whatever a handler puts on the map itself goes with the old content")
    {
        int32_t calls {};
        edit = [&](Items&, Items&) {
            ptr<Map> current {location->GetMaps().back()};
            REQUIRE(server->MapMngr.GenerateContent(current, map_proto, mpos {1, 1}).size() == 3);
            CHECK_THROWS_WITH(server->MapMngr.RegenerateMap(current), Catch::Matchers::ContainsSubstring("Map generation is already running"));
            calls++;
        };
        auto created {server->MapMngr.CreateMap(map_pid, location)};
        CHECK(calls == 1);
        CHECK(created->GetCritters().size() == 1);
        CHECK(created->GetItems().size() == 2);

        server->MapMngr.RegenerateMap(created);
        CHECK(calls == 2);
        CHECK(created->GetCritters().size() == 1);
        CHECK(created->GetItems().size() == 2);
    }

    SECTION("a donor map stays loaded until its placements are taken")
    {
        bool unloaded {true};
        edit = [&](Items& statics, Items&) {
            statics.emplace_back(donor_item);
            unloaded = server->MapMngr.UnloadStaticMap(donor_proto);
        };
        auto created {server->MapMngr.CreateMap(map_pid, location)};
        CHECK_FALSE(unloaded);
        CHECK(created->IsRuntimeStaticItem(ident_t {21}));
        CHECK(server->MapMngr.UnloadStaticMap(donor_proto));
    }
}

TEST_CASE("MapRegenerationNeedsLocationCoverOnlyForHandlers", "[map][sync]")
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

    refcount_nptr<Location> created_location {};
    refcount_nptr<Map> created_map {};
    {
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
        auto new_location {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("TestLocation"), vector<hstring> {server->Hashes.to_hashed_string("ContentMap")})};
        created_location = new_location.hold_ref();
        created_map = new_location->GetMaps().front().hold_ref();
    }
    auto location {require_refcount_ptr(created_location)};
    auto map {require_refcount_ptr(created_map)};

    int32_t calls {};
    uintptr_t subscription_id {reinterpret_cast<uintptr_t>(&calls)};
    auto unsubscribe {scope_exit([&]() noexcept { server->OnMapGenerate.Unsubscribe(subscription_id); })};

    server->RunScriptContext([&] {
        small_vector<ptr<ServerEntity>, 1> map_cover {map};
        server->RequireCurrentSyncContext()->SyncEntities(map_cover);
        REQUIRE(IsEntityAccessValid(map));
        REQUIRE_FALSE(IsEntityAccessValid(location));
        ident_t first_id {map->GetItems().front()->GetId()};
        server->MapMngr.RegenerateMap(map);
        REQUIRE(map->GetItems().size() == 1);
        ident_t second_id {map->GetItems().front()->GetId()};
        CHECK(second_id != first_id);

        Entity::EventCallbackData callback {};
        callback.SubscriptionPtr = subscription_id;
        callback.Callback = [&calls](FuncCallData&) {
            calls++;
            return Entity::EventResult::ContinueChain;
        };
        server->OnMapGenerate.Subscribe(std::move(callback));
        CHECK_THROWS_WITH(server->MapMngr.RegenerateMap(map), Catch::Matchers::ContainsSubstring("Entity access without sync"));
        CHECK(calls == 0);
        REQUIRE(map->GetItems().size() == 1);
        CHECK(map->GetItems().front()->GetId() == second_id);

        small_vector<ptr<ServerEntity>, 1> location_cover {location};
        server->RequireCurrentSyncContext()->SyncEntities(location_cover);
        server->MapMngr.RegenerateMap(map);
        CHECK(calls == 1);
        REQUIRE(map->GetItems().size() == 1);
        CHECK(map->GetItems().front()->GetId() != second_id);
    });
}

TEST_CASE("MapRegenerationToleratesFinishHandlers", "[map]")
{
    string extra_items {"[$Name/Item]\n$Id = 34\n$Proto = TestItem\nHex = 8 9\n"};
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources(msize {200, 200}, false, extra_items))};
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

    hstring map_pid {server->Hashes.to_hashed_string("ContentMap")};
    auto map_proto {server->GetProtoMap(map_pid)};
    REQUIRE(map_proto);
    auto location {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("TestLocation"), vector<hstring> {map_pid, map_pid})};
    ptr<Map> map {location->GetMaps().front()};
    ptr<Map> other_map {location->GetMaps().back()};

    // Three critters and six items stand on the first map
    REQUIRE(server->MapMngr.GenerateContent(map, map_proto, mpos {1, 1}).size() == 3);
    REQUIRE(server->MapMngr.GenerateContent(map, map_proto, mpos {2, 2}).size() == 3);
    REQUIRE(map->GetCritters().size() == 3);
    REQUIRE(map->GetItems().size() == 6);

    auto on_finish {[](auto& event, auto action) {
        uintptr_t subscription_id {reinterpret_cast<uintptr_t>(&event)};
        Entity::EventCallbackData callback {};
        callback.SubscriptionPtr = subscription_id;
        callback.Callback = [action](FuncCallData&) {
            action();
            return Entity::EventResult::ContinueChain;
        };
        event.Subscribe(std::move(callback));
        return scope_exit([&event, subscription_id]() noexcept { event.Unsubscribe(subscription_id); });
    }};

    SECTION("a handler destroys the map")
    {
        auto check_stopped {[&](ptr<Map> doomed, auto& event) {
            auto doomed_holder {doomed.hold_ref()};
            auto finish {on_finish(event, [&server, doomed] { server->MapMngr.DestroyMap(doomed); })};

            CHECK_THROWS_WITH(server->MapMngr.RegenerateMap(doomed), Catch::Matchers::ContainsSubstring("Map destroyed during generation"));
            CHECK(doomed_holder->IsDestroyed());
        }};
        check_stopped(map, server->OnCritterFinish);
        CHECK(location->GetMaps().size() == 1);

        // Here the map goes while one of its items is being destroyed
        check_stopped(other_map, server->OnItemFinish);
        CHECK_FALSE(location->HasMaps());
    }

    SECTION("a handler destroys or moves away what is still to go")
    {
        auto destroyed_cr {map->GetCritters()[1].hold_ref()};
        auto moved_cr {map->GetCritters()[2].hold_ref()};
        auto destroyed_item {map->GetItems()[1].hold_ref()};
        auto moved_item {map->GetItems()[2].hold_ref()};
        bool critters_taken {};
        bool items_taken {};
        auto critter_finish {on_finish(server->OnCritterFinish, [&] {
            if (!std::exchange(critters_taken, true)) {
                server->CrMngr.DestroyCritter(destroyed_cr);
                server->MapMngr.TransferToMap(moved_cr, other_map, mpos {9, 9}, moved_cr->GetDir(), std::nullopt);
            }
        })};
        auto item_finish {on_finish(server->OnItemFinish, [&] {
            if (!std::exchange(items_taken, true)) {
                server->ItemMngr.DestroyItem(destroyed_item);
                (void)Server_Game_MoveItem(server, moved_item, other_map, mpos {9, 10});
            }
        })};

        server->MapMngr.RegenerateMap(map);
        CHECK(destroyed_cr->IsDestroyed());
        CHECK(destroyed_item->IsDestroyed());
        CHECK(other_map->GetCritter(moved_cr->GetId()) == moved_cr);
        CHECK(other_map->GetItem(moved_item->GetId()) == moved_item);
        CHECK(map->GetCritters().size() == 1);
        CHECK(map->GetItems().size() == 2);
    }

    SECTION("a handler keeps filling the map")
    {
        {
            auto finish {on_finish(server->OnItemFinish, [&] { (void)server->MapMngr.GenerateContent(map, map_proto, mpos {3, 3}); })};
            CHECK_THROWS_WITH(server->MapMngr.RegenerateMap(map), Catch::Matchers::ContainsSubstring("Map content destruction made no progress"));
        }

        CHECK_FALSE(map->IsDestroyed());
        CHECK(map->HasItems());

        server->MapMngr.RegenerateMap(map);
        CHECK(map->GetCritters().size() == 1);
        CHECK(map->GetItems().size() == 2);
    }

    SECTION("a handler asks for a new generation of the map")
    {
        int32_t calls {};
        auto regenerate {[&] {
            calls++;
            server->MapMngr.RegenerateMap(map);
        }};
        auto check_generated_once {[&](int32_t expected_calls) {
            CHECK(std::exchange(calls, 0) == expected_calls);
            CHECK(map->GetCritters().size() == 1);
            CHECK(map->GetItems().size() == 2);
        }};

        {
            auto finish {on_finish(server->OnItemFinish, regenerate)};
            server->MapMngr.RegenerateMap(map);
            check_generated_once(6);

            // One of two items goes on its own, and only its handler gets a new generation
            server->ItemMngr.DestroyItem(map->GetItems().front());
            check_generated_once(2);
        }

        // The generation takes the leaving critter off the map first, and its handler runs again
        auto leave {on_finish(server->OnMapCritterOut, regenerate)};
        server->CrMngr.DestroyCritter(map->GetCritters().front());
        check_generated_once(2);
    }
}

TEST_CASE("MapRemovesOnlyItsOwnStaticItems", "[map]")
{
    // The id 21 is taken on both maps
    string extra_items {"[$Name/Item]\n$Id = 21\n$Proto = TestStaticItem\nHex = 8 9\n"};
    auto settings {ServerMapOperationsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerMapOperationsTests::MakeResources(msize {200, 200}, false, extra_items))};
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

    vector<hstring> map_pids {server->Hashes.to_hashed_string("ContentMap"), server->Hashes.to_hashed_string("StaticMap")};
    auto location {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("TestLocation"), map_pids)};
    ptr<Map> map {location->GetMaps().front()};
    ptr<Map> other_map {location->GetMaps().back()};
    auto own_item {map->GetStaticItem(ident_t {21})};
    auto other_item {other_map->GetStaticItem(ident_t {21})};
    REQUIRE(own_item);
    REQUIRE(other_item);
    REQUIRE(own_item != other_item);

    CHECK_THROWS_WITH(Server_Map_RemoveStaticItem(map, MakeMutableScriptHandle(other_item.as_ptr())), Catch::Matchers::ContainsSubstring("Static item belongs to another map"));
    CHECK(map->GetStaticItem(ident_t {21}) == own_item);
    CHECK(map->GetRemovedStaticItemIds().empty());

    vector<ident_t> runtime_ids {server->MapMngr.LoadRuntimeStaticItems(map, other_map->GetProtoMap(), mpos {1, 1}, mpos {12, 13}, msize {1, 1}, 1000)};
    REQUIRE(runtime_ids.size() == 1);
    CHECK_THROWS_WITH(Server_Map_RemoveStaticItem(map, MakeMutableScriptHandle(map->GetStaticItem(runtime_ids.front()).as_ptr())), Catch::Matchers::ContainsSubstring("unload it with UnloadRuntimeStaticItems"));

    ptr<StaticItem> own_handle {MakeMutableScriptHandle(own_item.as_ptr())};
    CHECK(Server_Map_RemoveStaticItem(map, own_handle));
    CHECK_FALSE(map->GetStaticItem(ident_t {21}));
    CHECK(other_map->GetStaticItem(ident_t {21}) == other_item);
    CHECK_FALSE(Server_Map_RemoveStaticItem(map, own_handle));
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
    CHECK(item->GetMultihexMesh() == vector<mpos> {mpos {59, 65}});
    CHECK(item->GetInnerItems().size() == 1);

    // A place outside the map, of a critter or of a further hex of an item, is found before the first entity exists
    size_t entities_count {server->EntityMngr.GetEntitiesCount()};
    CHECK_THROWS(server->MapMngr.GenerateContent(map, content_proto, mpos {195, 0}));
    CHECK_THROWS(server->MapMngr.GenerateContent(map, content_proto, mpos {191, 0}));
    CHECK(server->EntityMngr.GetEntitiesCount() == entities_count);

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
    vector<shared_ptr<const StaticMap>> results(request_count);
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

        // A saved map whose content cannot be read is an error of the restore and does not stop the server
        ident_t map_id {ident_t {1000000}};
        AnyData::Document map_doc {};
        map_doc.Emplace("_Proto", string {"TestMap"});
        server->DbStorage.Insert(server->Hashes.to_hashed_string("Maps"), map_id, map_doc);
        bool is_error {false};
        CHECK_FALSE(server->EntityMngr.LoadMap(map_id, is_error));
        CHECK(is_error);
        CHECK_FALSE(server->EntityMngr.GetMap(map_id));
    }
}

template<typename T>
concept callable_as_constant = requires(const T& func) { func.Call(); };

// Native code reads the static content of a map and has no handle through which it could write
static_assert(std::is_same_v<decltype(std::declval<Map&>().GetStaticMap()), ptr<const StaticMap>>);
static_assert(std::is_same_v<decltype(std::declval<Map&>().GetStaticItem(ident_t {})), nptr<const StaticItem>>);
static_assert(std::is_same_v<decltype(std::declval<Map&>().GetStaticItems()), const_span<refcount_ptr<const StaticItem>>>);
static_assert(std::is_same_v<decltype(StaticMap::Field::StaticItems), vector<refcount_ptr<const StaticItem>>>);
static_assert(std::is_same_v<decltype(std::declval<const StaticMap&>().GetCritterBillets()), const_span<StaticMap::CritterBillet>>);
static_assert(std::is_same_v<decltype(std::declval<const StaticMap&>().GetDynamicItemBillets()), const_span<refcount_ptr<const StaticItem>>>);

// A result stays in the function object, so only a function without one runs through a constant object
static_assert(callable_as_constant<ScriptFunc<void>>);
static_assert(!callable_as_constant<ScriptFunc<bool>>);

// Every copy of a map and every thread read the same static content, so a map keeps it in memory and nobody may change it
TEST_CASE("StaticContentStaysWithItsMapsAndRefusesEveryChange", "[server][map][lifetime]")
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

    hstring map_pid {server->Hashes.to_hashed_string("StaticMap")};
    auto map_proto {server->GetProtoMap(map_pid)};
    REQUIRE(map_proto);
    ident_t item_id {ident_t {21}};
    mpos item_hex {12, 13};

    SECTION("AMapKeepsTheContentThatTheCacheHasDropped")
    {
        auto location {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("TestLocation"), vector<hstring> {map_pid})};
        ptr<Map> map {location->GetMaps().front()};
        auto found {map->GetStaticItem(item_id)};
        REQUIRE(found);
        auto item {found.as_ptr().hold_ref()};
        int32_t item_refs {item->GetRefCount()};

        CHECK_FALSE(server->MapMngr.UnloadStaticMap(map_proto));
        server->MapMngr.ClearStaticMaps();
        CHECK_FALSE(server->MapMngr.IsStaticMapLoaded(map_proto));

        CHECK(item->GetRefCount() == item_refs);
        CHECK(map->GetStaticItem(item_id) == item);
        CHECK(map->GetStaticItems().size() == 2);
        CHECK_FALSE(map->IsHexMovable(item_hex));
        server->MapMngr.DestroyLocation(location);
    }

    SECTION("AMapThatIsBeingCreatedKeepsItsContentToo")
    {
        auto map {safe_alloc::make_refcounted<Map>(server, ident_t {}, map_proto, server->MapMngr.GetStaticMap(map_proto))};
        auto found {map->GetStaticItem(item_id)};
        REQUIRE(found);
        auto item {found.as_ptr().hold_ref()};
        int32_t item_refs {item->GetRefCount()};

        // Nobody has listed the map yet, so another thread may drop the content now
        CHECK(server->MapMngr.UnloadStaticMap(map_proto));
        CHECK(item->GetRefCount() == item_refs);
        CHECK(map->GetStaticItems().size() == 2);
    }

    SECTION("ScriptsOwnTheItemsOfAPrototypeMap")
    {
        ptr<ProtoMap> script_proto {make_ptr(const_cast<ProtoMap*>(std::addressof(*map_proto)))};
        vector<refcount_ptr<StaticItem>> items {Server_Game_GetStaticItemsForProtoMap(server, script_proto)};
        REQUIRE(items.size() == 2);
        CHECK(server->MapMngr.UnloadStaticMap(map_proto));

        for (auto& item : items) {
            CHECK(item->GetRefCount() == 1);
            CHECK(item->GetStatic());
        }
    }

    SECTION("NothingChangesAStaticItem")
    {
        auto location {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("TestLocation"), vector<hstring> {map_pid})};
        ptr<Map> map {location->GetMaps().front()};
        auto found {map->GetStaticItem(item_id)};
        REQUIRE(found);
        ptr<StaticItem> static_item {MakeMutableScriptHandle(found.as_ptr())};
        hstring item_pid {server->Hashes.to_hashed_string("TestItem")};
        auto item_proto {server->GetProtoItem(item_pid)};
        REQUIRE(item_proto);
        auto item {server->ItemMngr.CreateItemOnHex(map, mpos {30, 30}, mdir {}, item_pid, nullptr)};
        size_t items_count {server->EntityMngr.GetItemsCount()};
        auto refused {Catch::Matchers::ContainsSubstring("shared by all threads and cannot be changed")};
        auto refused_to_scripts {Catch::Matchers::ContainsSubstring("Static item is shared between maps and cannot be changed")};

        // An empty item holds nothing back, so these would end or fill the item of every copy of the map
        CHECK_THROWS_WITH(server->EntityMngr.DestroyEntity(static_item), refused);
        CHECK_THROWS_WITH(server->ItemMngr.DestroyItem(static_item), refused);
        CHECK_THROWS_WITH(server->ItemMngr.MoveItem(item, ptr<Item> {static_item}), refused);
        CHECK_THROWS_WITH(Server_Item_AddItem(static_item, item_pid), refused_to_scripts);
        CHECK_THROWS_WITH(Server_Item_AddItem(static_item, make_ptr(const_cast<ProtoItem*>(std::addressof(*item_proto)))), refused_to_scripts);
        CHECK_THROWS_WITH(Server_Item_SetupScriptEx(static_item, server->Hashes.to_hashed_string("Missing::Init")), refused_to_scripts);
        CHECK_THROWS_WITH(server->EntityMngr.MakePersistent(static_item, true, true), Catch::Matchers::ContainsSubstring("Can't change persistence of static item"));

        CHECK_FALSE(static_item->IsDestroying());
        CHECK_FALSE(static_item->HasInnerItems());
        CHECK_FALSE(static_item->IsPersistent());
        CHECK_FALSE(static_item->IsExplicitlyPersistent());
        CHECK(map->GetStaticItem(item_id) == static_item);
        CHECK(map->GetItem(item->GetId()) == item);
        CHECK(server->EntityMngr.GetItemsCount() == items_count);
        server->MapMngr.DestroyLocation(location);
    }
}

// Only the lists of its map hold a static item that was made at run time, and the function of the item may unload it
TEST_CASE("StaticItemOutlivesItsFunctionThatUnloadsIt", "[server][map][lifetime]")
{
    // The server keeps a plain pointer to the description of a function
    ScriptFuncDesc item_func {};

    MAKE_SERVER;

    vector<hstring> map_pids {get_func("TestMap")};
    auto location {server->MapMngr.CreateLocation(get_func("TestLocation"), map_pids)};
    ptr<Map> map {location->GetMaps().front()};
    ptr<Critter> cr {server->CrMngr.CreateCritterOnMap(get_func("TestCritter"), nullptr, map, mpos {20, 20}, mdir {})};
    ident_t item_id {ident_t {1001}};
    mpos item_hex {30, 30};
    int32_t calls {0};
    int32_t map_refs {0};
    int32_t call_refs {0};
    mpos hex_after_unload {};

    auto add_static_item {[&](hstring pid, const function<void(ptr<StaticItem>)>& bind_func) {
        auto proto {server->GetProtoItem(pid)};
        REQUIRE(proto);
        Properties props {proto->GetProperties()->Copy()};
        ItemProperties view {props};
        view.SetOwnership(ItemOwnership::MapHex);
        view.SetHex(item_hex);

        vector<refcount_ptr<StaticItem>> items {safe_alloc::make_refcounted<StaticItem>(server, item_id, proto, make_nptr(&props))};
        items.front()->SetEntityLock(nullptr);
        bind_func(items.front());
        map->AddRuntimeStaticItems(items);
        items.clear();
        map_refs = map->GetStaticItem(item_id)->GetRefCount();
    }};

    auto unload_own_item {[&](FuncCallData& call) {
        auto item {NativeDataProvider::ReadTypedHandleSlot<Entity>(call.ArgsData[1]).dyn_cast<StaticItem>()};
        FO_VERIFY_AND_THROW(item, "Static item function has got no static item");
        calls++;
        call_refs = item->GetRefCount() - map_refs;

        // With the references of the map alone the unload frees the item in the middle of its function
        if (call_refs > 0) {
            server->MapMngr.UnloadRuntimeStaticItems(map, vector<ident_t> {item_id});
            hex_after_unload = item->GetHex();
        }
    }};

    SECTION("StaticFunction")
    {
        auto make_type {[&server](string_view name) { return ComplexTypeDesc {.Kind = ComplexTypeKind::Simple, .BaseType = server->GetBaseType(name)}; }};
        item_func.Name = get_func("UnloadsItsOwnItem");
        item_func.Ret = make_type("bool");

        for (string_view arg_type : {"Critter", "StaticItem", "Item", "any"}) {
            item_func.Args.emplace_back(ArgDesc {.Name = string {arg_type}, .Type = make_type(arg_type)});
        }

        item_func.Call = [&](FuncCallData& call) {
            unload_own_item(call);
            *cast_from_void<bool*>(call.RetData.get()) = true;
        };
        server->AddGlobalScriptFunc(&item_func);
        add_static_item(get_func("TestStaticItem"), [&](ptr<StaticItem> item) { item->StaticScriptFunc = server->FindFunc<bool, ptr<Critter>, ptr<StaticItem>, nptr<Item>, any_t>(item_func.Name); });

        auto item {MakeMutableScriptHandle(map->GetStaticItem(item_id))};
        REQUIRE(item);
        REQUIRE(item->StaticScriptFunc);
        CHECK(Server_Game_CallStaticItemFunction(server, cr, item.as_ptr(), nullptr, any_t {}));
    }

    SECTION("TriggerFunction")
    {
        item_func.Call = [&](FuncCallData& call) { unload_own_item(call); };
        add_static_item(get_func("TestStaticTrigger"), [&](ptr<StaticItem> item) { item->TriggerScriptFunc = ScriptFunc<void, ptr<Critter>, ptr<StaticItem>, bool, mdir> {&item_func}; });

        map->VerifyTrigger(cr, cr->GetHex(), item_hex, mdir {});
    }

    CHECK(calls == 1);
    CHECK(call_refs > 0);
    CHECK(hex_after_unload == item_hex);
    CHECK_FALSE(map->HasStaticItem(item_id));
    server->MapMngr.DestroyLocation(location);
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

// A predicate may be a script, and a picture that it changes takes an item off the walked hex or brings others to it
TEST_CASE("WalkOverAHexMeetsEveryItemThatStoodOnIt", "[map-path][reentrant]")
{
    MAKE_SERVER;

    hstring item_pid {get_func("TestItem")};
    hstring geometry_pid {get_func("TestGeometryItem")};
    hstring bench_pic {get_func("Test/Bench.fofrm")};
    hstring plain_pic {get_func("Test/Plain.png")};
    vector<hstring> map_pids {get_func("TestMap")};
    auto location {server->MapMngr.CreateLocation(get_func("TestLocation"), map_pids)};
    ptr<Map> map {location->GetMaps().front()};

    mpos west_hex {20, 20};
    mpos hex {west_hex};
    REQUIRE(GeometryHelper::MoveHexByDir(hex, mdir {hdir::East}, map->GetSize()));
    mpos north_west_hex {hex};
    REQUIRE(GeometryHelper::MoveHexByDir(north_west_hex, mdir {hdir::NorthWest}, map->GetSize()));

    auto add_gag {[&](hstring pid, mpos gag_hex, mdir dir) -> ptr<Item> {
        ptr<Item> gag {server->ItemMngr.CreateItemOnHex(map, gag_hex, dir, pid, nullptr)};
        gag->SetNoBlock(false);
        gag->SetShootThru(true);
        gag->SetIsGag(true);
        return gag;
    }};

    // The bench reaches the hex from a neighbour of it, and the plain picture does not
    ptr<Item> leaving {add_gag(geometry_pid, west_hex, mdir(0))};
    ptr<Item> second {add_gag(item_pid, hex, mdir {})};
    ptr<Item> third {add_gag(item_pid, hex, mdir {})};
    REQUIRE(map->GetItemsOnHex(hex) == vector<ptr<Item>> {leaving, second, third});
    vector<ptr<const Item>> asked {};

    SECTION("GagCheckWhileAnItemLeaves")
    {
        // The last gag refuses, so a walk over the shortened list ends with it as well
        CHECK_FALSE(map->CheckGagItem(hex, [&](ptr<const Item> gag) {
            WorldChangeBan change_ban {};
            asked.emplace_back(gag);

            if (gag == leaving) {
                leaving->SetPicMap(plain_pic);
            }

            return gag != third;
        }));

        CHECK(asked == vector<ptr<const Item>> {leaving, second, third});
        CHECK(map->GetItemsOnHex(hex) == vector<ptr<Item>> {second, third});
    }

    SECTION("GagCheckWhileOthersArrive")
    {
        vector<ptr<Item>> arriving {};

        // Both have been on the hex before, so the list has room for them and grows in the same memory
        for (int32_t i {0}; i < 2; i++) {
            arriving.emplace_back(add_gag(geometry_pid, north_west_hex, mdir(60)));
            REQUIRE(map->GetItemsOnHex(hex).back() == arriving.back());
        }
        for (ptr<Item> gag : arriving) {
            gag->SetPicMap(plain_pic);
        }

        REQUIRE(map->GetItemsOnHex(hex) == vector<ptr<Item>> {leaving, second, third});

        CHECK(map->CheckGagItem(hex, [&](ptr<const Item> gag) {
            WorldChangeBan change_ban {};
            asked.emplace_back(gag);

            if (gag == leaving) {
                leaving->SetPicMap(plain_pic);

                for (ptr<Item> other : arriving) {
                    other->SetPicMap(bench_pic);
                }
            }

            return true;
        }));

        CHECK(asked == vector<ptr<const Item>> {leaving, second, third});
        CHECK(map->GetItemsOnHex(hex) == vector<ptr<Item>> {second, third, arriving.front(), arriving.back()});
    }

    SECTION("ItemSearchWhileAnItemLeaves")
    {
        ptr<Critter> picker {server->CrMngr.CreateCritterOnMap(get_func("TestCritter"), nullptr, map, mpos {24, 24}, mdir {})};

        // The hooks of a started server are sealed, so a new object takes their place while the test holds the server
        auto renew_hooks {[&server]() noexcept {
            std::destroy_at(&server->Hooks);
            std::construct_at(&server->Hooks);
        }};
        renew_hooks();
        auto drop_hooks {scope_exit([&renew_hooks]() noexcept { renew_hooks(); })};

        server->Hooks.SetItemVisibility("Test", [&](ptr<const Map>, ptr<const Critter>, ptr<const Item> item) {
            if (item != leaving) {
                return true;
            }

            leaving->SetPicMap(plain_pic);
            return false;
        });

        CHECK(map->GetItemOnHex(hex, hstring {}, picker) == second);
        CHECK(map->GetItemsOnHex(hex) == vector<ptr<Item>> {second, third});
    }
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

        // Only what a script writes may end an entity in a reaction, so the value is stored the way scripts store it
        item->GetPropertiesForEdit()->SetValue(item->GetPropertyLightDistance(), int16_t {3});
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
        auto static_item {MakeMutableScriptHandle(static_instance->GetStaticItem(ident_t {41}))};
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
        auto static_item {MakeMutableScriptHandle(static_instance->GetStaticItem(ident_t {41}))};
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
    vector<refcount_ptr<StaticItem>> static_items {Server_Game_GetStaticItemsForProtoMap(server, script_proto)};
    REQUIRE(static_items.size() == 1);

    ptr<StaticItem> static_item {static_items.front()};
    msize map_size {map_proto->GetSize()};
    mpos origin {20, 20};
    mpos south_east {origin};
    REQUIRE(GeometryHelper::MoveHexByDir(south_east, mdir(hdir::SouthEast), map_size));

    CHECK(static_item->GetHex() == origin);
    CHECK(Server_Item_GetFootprintHexes(static_item) == vector<mpos> {origin, south_east});

    vector<refcount_ptr<StaticItem>> dynamic_items {Server_Game_GetDynamicItemBilletsForProtoMap(server, script_proto)};
    REQUIRE(dynamic_items.size() == 1);
    vector<mpos> dynamic_hexes {Server_Item_GetFootprintHexes(dynamic_items.front())};
    CHECK(dynamic_hexes.size() == 2);
    CHECK(dynamic_hexes.front() == mpos {30, 30});

    // The returned items outlive the content they come from
    REQUIRE(server->MapMngr.UnloadStaticMap(map_proto));
    CHECK(Server_Item_GetFootprintHexes(static_item) == vector<mpos> {origin, south_east});
    CHECK(Server_Item_GetFootprintHexes(dynamic_items.front()) == dynamic_hexes);

    // An item created from the dynamic placement covers the same hexes
    auto location {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("TestLocation"), vector<hstring> {map_proto->GetProtoId()})};
    ptr<Map> map {location->GetMaps().front()};
    REQUIRE(map->GetItems().size() == 1);
    CHECK(Server_Item_GetFootprintHexes(map->GetItems().front()) == dynamic_hexes);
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
        auto static_item {MakeMutableScriptHandle(static_instance->GetStaticItem(ident_t {41}))};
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
