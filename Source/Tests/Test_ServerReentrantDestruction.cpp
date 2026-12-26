// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "EntityDestructionBan.h"
#include "Server.h"
#include "Test_ServerMapOperationsHelpers.h"

FO_BEGIN_NAMESPACE

// Script exports are called directly: a script reaches the same bodies through the generated bridge
FO_SCRIPT_API ptr<Item> Server_Critter_AddItem(ptr<Critter> self, hstring pid);
FO_SCRIPT_API ptr<Item> Server_Critter_AddItem(ptr<Critter> self, ptr<ProtoItem> proto);
FO_SCRIPT_API void Server_Critter_AttachToCritter(ptr<Critter> self, ptr<Critter> cr);
FO_SCRIPT_API void Server_Game_MoveItems(ptr<ServerEngine> server, readonly_vector<nptr<Item>> items, ptr<Critter> toCr);
FO_SCRIPT_API void Server_Game_MoveItems(ptr<ServerEngine> server, readonly_vector<nptr<Item>> items, ptr<Map> toMap, mpos toHex);
FO_SCRIPT_API void Server_Game_MoveItems(ptr<ServerEngine> server, readonly_vector<nptr<Item>> items, ptr<Item> toCont, any_t stackId);
FO_SCRIPT_API ptr<Item> Server_Item_AddItem(ptr<Item> self, hstring pid, any_t stackId);
FO_SCRIPT_API ptr<Item> Server_Item_AddItem(ptr<Item> self, ptr<ProtoItem> proto, any_t stackId);
FO_SCRIPT_API void Server_Item_RefreshVisibility(ptr<Item> self);
FO_SCRIPT_API void Server_Location_Regenerate(ptr<Location> self);
FO_SCRIPT_API int32_t Server_Map_GetPathLength(ptr<Map> self, mpos fromHex, mpos toHex, int32_t cut, ScriptFunc<bool, ptr<Item>> gagCallabck);
FO_SCRIPT_API void Server_Map_Regenerate(ptr<Map> self);

// Runs an action once, on the given dispatch of an event, the way a script handler re-enters the server
class EventReaction final
{
public:
    EventReaction(ptr<Entity> owner, ptr<EntityEvent> event, function<void()> action, int32_t skip_calls = 0) :
        _owner {owner.hold_ref()},
        _event {event},
        _action {std::move(action)},
        _skipCalls {skip_calls}
    {
        Entity::EventCallbackData callback {};
        callback.SubscriptionPtr = reinterpret_cast<uintptr_t>(this);
        callback.Callback = [this](FuncCallData&) {
            Dispatch();
            return Entity::EventResult::ContinueChain;
        };

        _event->Subscribe(std::move(callback));
    }
    EventReaction(const EventReaction&) = delete;
    EventReaction(EventReaction&&) noexcept = delete;
    auto operator=(const EventReaction&) = delete;
    auto operator=(EventReaction&&) noexcept = delete;
    ~EventReaction()
    {
        // A destroyed entity has already dropped its subscriptions
        if (!_owner->IsDestroyed()) {
            _event->Unsubscribe(reinterpret_cast<uintptr_t>(this));
        }
    }

    [[nodiscard]] auto IsDone() const noexcept -> bool { return _done; }

private:
    void Dispatch()
    {
        if (_done) {
            return;
        }
        if (_skipCalls > 0) {
            _skipCalls--;
            return;
        }

        _done = true;
        _action();
    }

    refcount_ptr<Entity> _owner;
    ptr<EntityEvent> _event;
    function<void()> _action {};
    int32_t _skipCalls {};
    bool _done {};
};

static auto DestroyGagInPredicate(ptr<Item> item) -> bool
{
    item->GetEngine()->ItemMngr.DestroyItem(item);
    return true;
}

static auto CreateTestLocation(ptr<ServerEngine> server, int32_t maps_count) -> ptr<Location>
{
    vector<hstring> map_pids(numeric_cast<size_t>(maps_count), server->Hashes.to_hashed_string("TestMap"));
    return server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("TestLocation"), map_pids);
}

static auto CreateTestCritter(ptr<ServerEngine> server, ptr<Map> map, mpos hex) -> ptr<Critter>
{
    return server->CrMngr.CreateCritterOnMap(server->Hashes.to_hashed_string("TestCritter"), nullptr, map, hex, mdir {});
}

TEST_CASE("ReentrantCritterDestructionInItemInitFailsCritterAddItem", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    bool by_proto {GENERATE(false, true)};
    CAPTURE(by_proto);

    hstring item_pid {get_func("TestItem")};
    ptr<Critter> cr {server->CreateCritter(get_func("TestCritter"), false)};
    auto cr_holder {cr.hold_ref()};
    size_t items_count {server->EntityMngr.GetItemsCount()};
    EventReaction reaction {server, &server->OnItemInit, [&] { server->CrMngr.DestroyCritter(cr); }};

    if (by_proto) {
        ptr<ProtoItem> proto {const_cast<ProtoItem*>(server->GetProtoItem(item_pid).get())};
        CHECK_THROWS_AS(Server_Critter_AddItem(cr, proto), ScriptException);
    }
    else {
        CHECK_THROWS_AS(Server_Critter_AddItem(cr, item_pid), ScriptException);
    }

    CHECK(reaction.IsDone());
    CHECK(cr->IsDestroyed());
    CHECK(server->EntityMngr.GetItemsCount() == items_count);
}

TEST_CASE("ReentrantMasterDestructionInAppearanceEndsAttach", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    auto loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    ptr<Critter> master {CreateTestCritter(server, map, mpos {20, 20})};
    ptr<Critter> rider {CreateTestCritter(server, map, mpos {24, 20})};
    auto master_holder {master.hold_ref()};

    // The master stops seeing the rider, so refreshing the rider's visibility announces it to the master again
    REQUIRE(rider->RemoveVisibleCritter(master));
    EventReaction reaction {master, &master->OnCritterAppeared, [&] { server->CrMngr.DestroyCritter(master); }};

    CHECK_NOTHROW(Server_Critter_AttachToCritter(rider, master));

    CHECK(reaction.IsDone());
    CHECK(master->IsDestroyed());
    CHECK_FALSE(rider->IsDestroyed());
    CHECK_FALSE(rider->GetIsAttached());
    CHECK(rider->GetMapId() == map->GetId());
}

TEST_CASE("ReentrantReceiverDestructionKeepsRemainingMovedItems", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    hstring item_pid {get_func("TestItem")};
    ptr<Critter> owner {server->CreateCritter(get_func("TestCritter"), false)};
    ptr<Item> first_item {server->CrMngr.AddItemToCritter(owner, server->ItemMngr.CreateItem(item_pid, nullptr), true)};
    ptr<Item> second_item {server->CrMngr.AddItemToCritter(owner, server->ItemMngr.CreateItem(item_pid, nullptr), true)};
    vector<nptr<Item>> items {first_item, second_item};

    SECTION("Critter")
    {
        ptr<Critter> receiver {server->CreateCritter(get_func("TestCritter"), false)};
        auto receiver_holder {receiver.hold_ref()};
        EventReaction reaction {server, &server->OnCritterItemMoved, [&] { server->CrMngr.DestroyCritter(receiver); }};

        CHECK_NOTHROW(Server_Game_MoveItems(server, items, receiver));
        CHECK(reaction.IsDone());
        CHECK(receiver->IsDestroyed());
    }

    SECTION("Map")
    {
        auto loc {CreateTestLocation(server, 1)};
        ptr<Map> receiver {loc->GetMaps().front()};
        auto receiver_holder {receiver.hold_ref()};
        EventReaction reaction {server, &server->OnCritterItemMoved, [&] { server->MapMngr.DestroyMap(receiver); }};

        CHECK_NOTHROW(Server_Game_MoveItems(server, items, receiver, mpos {20, 20}));
        CHECK(reaction.IsDone());
        CHECK(receiver->IsDestroyed());
    }

    SECTION("Container")
    {
        ptr<Item> receiver {server->ItemMngr.CreateItem(item_pid, nullptr)};
        auto receiver_holder {receiver.hold_ref()};
        EventReaction reaction {server, &server->OnCritterItemMoved, [&] { server->ItemMngr.DestroyItem(receiver); }};

        CHECK_NOTHROW(Server_Game_MoveItems(server, items, receiver, any_t {}));
        CHECK(reaction.IsDone());
        CHECK(receiver->IsDestroyed());
    }

    CHECK_FALSE(first_item->IsDestroyed());
    CHECK_FALSE(second_item->IsDestroyed());
    CHECK(second_item->GetOwnership() == ItemOwnership::CritterInventory);
    CHECK(owner->GetInvItem(second_item->GetId()) == second_item);
}

TEST_CASE("ReentrantContainerDestructionInItemInitFailsContainerAddItem", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    bool by_proto {GENERATE(false, true)};
    CAPTURE(by_proto);

    hstring item_pid {get_func("TestItem")};
    size_t items_count {server->EntityMngr.GetItemsCount()};
    ptr<Item> container {server->ItemMngr.CreateItem(item_pid, nullptr)};
    auto container_holder {container.hold_ref()};
    EventReaction reaction {server, &server->OnItemInit, [&] { server->ItemMngr.DestroyItem(container); }};

    if (by_proto) {
        ptr<ProtoItem> proto {const_cast<ProtoItem*>(server->GetProtoItem(item_pid).get())};
        CHECK_THROWS_AS(Server_Item_AddItem(container, proto, any_t {}), ScriptException);
    }
    else {
        CHECK_THROWS_AS(Server_Item_AddItem(container, item_pid, any_t {}), ScriptException);
    }

    CHECK(reaction.IsDone());
    CHECK(container->IsDestroyed());
    CHECK(server->EntityMngr.GetItemsCount() == items_count);
}

TEST_CASE("ReentrantMapDestructionInAppearanceEndsItemRefresh", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    auto loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    auto map_holder {map.hold_ref()};
    ptr<Critter> observer {CreateTestCritter(server, map, mpos {20, 20})};
    auto observer_holder {observer.hold_ref()};
    ptr<Item> item {server->ItemMngr.CreateItemOnHex(map, mpos {24, 20}, mdir {}, get_func("TestItem"), nullptr)};
    auto item_holder {item.hold_ref()};

    REQUIRE(observer->RemoveVisibleItem(item->GetId()));
    EventReaction reaction {observer, &observer->OnItemOnMapAppeared, [&] { server->MapMngr.DestroyMap(map); }};

    CHECK_NOTHROW(Server_Item_RefreshVisibility(item));

    CHECK(reaction.IsDone());
    CHECK(map->IsDestroyed());
    CHECK(item->IsDestroyed());
}

TEST_CASE("ReentrantMapDestructionSkipsItInLocationRegeneration", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    auto loc {CreateTestLocation(server, 3)};
    ptr<Map> first_map {loc->GetMaps()[0]};
    ptr<Map> second_map {loc->GetMaps()[1]};
    ptr<Map> third_map {loc->GetMaps()[2]};
    auto second_map_holder {second_map.hold_ref()};
    (void)server->ItemMngr.CreateItemOnHex(first_map, mpos {20, 20}, mdir {}, get_func("TestItem"), nullptr);
    (void)server->ItemMngr.CreateItemOnHex(third_map, mpos {20, 20}, mdir {}, get_func("TestItem"), nullptr);
    EventReaction reaction {server, &server->OnItemFinish, [&] { server->MapMngr.DestroyMap(second_map); }};

    CHECK_NOTHROW(Server_Location_Regenerate(loc));

    CHECK(reaction.IsDone());
    CHECK(second_map->IsDestroyed());
    CHECK(loc->GetMaps().size() == 2);
    CHECK_FALSE(first_map->HasItems());
    CHECK_FALSE(third_map->HasItems());
}

TEST_CASE("ReentrantMapDestructionInItemInitFailsMapItemCreation", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    auto loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    auto map_holder {map.hold_ref()};
    size_t items_count {server->EntityMngr.GetItemsCount()};
    EventReaction reaction {server, &server->OnItemInit, [&] { server->MapMngr.DestroyMap(map); }};

    CHECK_THROWS_AS(server->ItemMngr.CreateItemOnHex(map, mpos {20, 20}, mdir {}, get_func("TestItem"), nullptr), ItemManagerException);

    CHECK(reaction.IsDone());
    CHECK(map->IsDestroyed());
    CHECK(server->EntityMngr.GetItemsCount() == items_count);
}

TEST_CASE("ReentrantObserverDestructionSkipsItInItemPropertyFanOut", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    auto loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    vector<refcount_ptr<Critter>> observers {};
    observers.emplace_back(CreateTestCritter(server, map, mpos {20, 20}).hold_ref());
    observers.emplace_back(CreateTestCritter(server, map, mpos {22, 20}).hold_ref());
    observers.emplace_back(CreateTestCritter(server, map, mpos {24, 20}).hold_ref());
    ptr<Item> item {server->ItemMngr.CreateItemOnHex(map, mpos {30, 20}, mdir {}, get_func("TestItem"), nullptr)};
    int32_t notified_count {0};

    // Whichever observer hears of the change first destroys the one listed after it
    vector<unique_ptr<EventReaction>> reactions {};

    for (size_t i {0}; i < observers.size(); i++) {
        reactions.emplace_back(safe_alloc::make_unique<EventReaction>(observers[i], &observers[i]->OnItemOnMapChanged, [&, i] {
            notified_count++;

            if (i + 1 < observers.size() && !observers[i + 1]->IsDestroyed()) {
                server->CrMngr.DestroyCritter(observers[i + 1]);
            }
        }));
    }

    // A script writes through the property index; the accessor of native code would refuse the destruction
    CHECK_NOTHROW(item->SetValueAsInt(item->GetPropertyLightIntensity(), 50));

    CHECK(notified_count == 2);
    CHECK_FALSE(observers[0]->IsDestroyed());
    CHECK(observers[1]->IsDestroyed());
    CHECK_FALSE(observers[2]->IsDestroyed());
}

TEST_CASE("ReentrantDestructionInMapInitSettlesLocationCreation", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    size_t locations_count {server->EntityMngr.GetLocationsCount()};
    size_t maps_count {server->EntityMngr.GetMapsCount()};
    auto get_new_location {[&]() -> refcount_ptr<Location> {
        auto locations {server->EntityMngr.GetLocations()};
        REQUIRE(locations.size() == 1);
        return locations.front();
    }};

    SECTION("NextMap")
    {
        EventReaction reaction {server, &server->OnMapInit, [&] { server->MapMngr.DestroyMap(get_new_location()->GetMaps()[1]); }};
        nptr<Location> loc {};

        CHECK_NOTHROW(loc = CreateTestLocation(server, 3));

        CHECK(reaction.IsDone());
        REQUIRE(loc);
        CHECK(loc->IsInitCalled());
        REQUIRE(loc->GetMaps().size() == 2);
        CHECK(loc->GetMaps()[0]->IsInitCalled());
        CHECK(loc->GetMaps()[1]->IsInitCalled());
    }

    SECTION("Location")
    {
        EventReaction reaction {server, &server->OnMapInit, [&] { server->MapMngr.DestroyLocation(get_new_location()); }};

        CHECK_THROWS_AS(CreateTestLocation(server, 2), GenericException);

        CHECK(reaction.IsDone());
        CHECK(server->EntityMngr.GetLocationsCount() == locations_count);
        CHECK(server->EntityMngr.GetMapsCount() == maps_count);
    }
}

TEST_CASE("ReentrantDestructionInFinishEventsSettlesMapRegeneration", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    auto loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    auto map_holder {map.hold_ref()};

    SECTION("NextCritter")
    {
        vector<refcount_ptr<Critter>> critters {};
        critters.emplace_back(CreateTestCritter(server, map, mpos {20, 20}).hold_ref());
        critters.emplace_back(CreateTestCritter(server, map, mpos {24, 20}).hold_ref());
        EventReaction reaction {server, &server->OnCritterFinish, [&] {
                                    for (ptr<Critter> cr : critters) {
                                        server->CrMngr.DestroyCritter(cr);
                                    }
                                }};

        CHECK_NOTHROW(Server_Map_Regenerate(map));

        CHECK(reaction.IsDone());
        CHECK(critters[0]->IsDestroyed());
        CHECK(critters[1]->IsDestroyed());
        CHECK_FALSE(map->IsDestroyed());
        CHECK_FALSE(map->HasCritters());
    }

    SECTION("MapFromCritter")
    {
        (void)CreateTestCritter(server, map, mpos {20, 20});
        (void)CreateTestCritter(server, map, mpos {24, 20});
        EventReaction reaction {server, &server->OnCritterFinish, [&] { server->MapMngr.DestroyMap(map); }};

        CHECK_NOTHROW(Server_Map_Regenerate(map));

        CHECK(reaction.IsDone());
        CHECK(map->IsDestroyed());
    }

    SECTION("MapFromItem")
    {
        (void)server->ItemMngr.CreateItemOnHex(map, mpos {20, 20}, mdir {}, get_func("TestItem"), nullptr);
        (void)server->ItemMngr.CreateItemOnHex(map, mpos {24, 20}, mdir {}, get_func("TestItem"), nullptr);
        EventReaction reaction {server, &server->OnItemFinish, [&] { server->MapMngr.DestroyMap(map); }};

        CHECK_NOTHROW(Server_Map_Regenerate(map));

        CHECK(reaction.IsDone());
        CHECK(map->IsDestroyed());
    }
}

TEST_CASE("ReentrantHolderDestructionInItemFinishTakesTheItemAlong", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    hstring item_pid {get_func("TestItem")};
    ptr<Item> item {server->ItemMngr.CreateItem(item_pid, nullptr)};
    auto item_holder {item.hold_ref()};

    SECTION("Critter")
    {
        ptr<Critter> cr {server->CreateCritter(get_func("TestCritter"), false)};
        auto cr_holder {cr.hold_ref()};
        (void)server->CrMngr.AddItemToCritter(cr, item, true);
        EventReaction reaction {server, &server->OnItemFinish, [&] { server->CrMngr.DestroyCritter(cr); }};

        CHECK_NOTHROW(server->ItemMngr.DestroyItem(item));
        CHECK(reaction.IsDone());
        CHECK(cr->IsDestroyed());
    }

    SECTION("Container")
    {
        ptr<Item> container {server->ItemMngr.CreateItem(item_pid, nullptr)};
        auto container_holder {container.hold_ref()};
        (void)container->AddItemToContainer(item, any_t {});
        EventReaction reaction {server, &server->OnItemFinish, [&] { server->ItemMngr.DestroyItem(container); }};

        CHECK_NOTHROW(server->ItemMngr.DestroyItem(item));
        CHECK(reaction.IsDone());
        CHECK(container->IsDestroyed());
    }

    SECTION("Map")
    {
        auto loc {CreateTestLocation(server, 1)};
        ptr<Map> map {loc->GetMaps().front()};
        auto map_holder {map.hold_ref()};
        (void)server->ItemMngr.MoveItem(item, map, mpos {20, 20}, mdir {});
        REQUIRE(item->GetOwnership() == ItemOwnership::MapHex);
        EventReaction reaction {server, &server->OnItemFinish, [&] { server->MapMngr.DestroyMap(map); }};

        CHECK_NOTHROW(server->ItemMngr.DestroyItem(item));
        CHECK(reaction.IsDone());
        CHECK(map->IsDestroyed());
    }

    CHECK(item->IsDestroyed());
    CHECK(item->GetOwnership() == ItemOwnership::Nowhere);
}

TEST_CASE("ReentrantTargetMapDestructionLeavesRemainingRidersInPlace", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    auto loc {CreateTestLocation(server, 2)};
    ptr<Map> source_map {loc->GetMaps()[0]};
    ptr<Map> target_map {loc->GetMaps()[1]};
    auto target_map_holder {target_map.hold_ref()};
    ptr<Critter> master {CreateTestCritter(server, source_map, mpos {20, 20})};
    auto master_holder {master.hold_ref()};
    vector<refcount_ptr<Critter>> riders {};

    for (int32_t i {0}; i < 2; i++) {
        riders.emplace_back(CreateTestCritter(server, source_map, mpos {numeric_cast<int16_t>(24 + i * 2), 20}).hold_ref());
        Server_Critter_AttachToCritter(riders.back(), master);
        REQUIRE(riders.back()->GetIsAttached());
    }

    // A master leaving from its own finish event survives the target map, which a finished critter does not hold
    EventReaction transfer {server, &server->OnCritterFinish, [&] { CHECK_NOTHROW(server->MapMngr.TransferToMap(master, target_map, mpos {30, 30}, mdir {}, std::nullopt)); }};
    EventReaction reaction {server, &server->OnMapCritterIn, [&] { server->MapMngr.DestroyMap(target_map); }, 1};

    server->CrMngr.DestroyCritter(master);

    CHECK(transfer.IsDone());
    CHECK(reaction.IsDone());
    CHECK(target_map->IsDestroyed());
    CHECK(master->IsDestroyed());
    CHECK(riders[0]->IsDestroyed());
    CHECK_FALSE(riders[1]->IsDestroyed());
    CHECK_FALSE(riders[1]->GetIsAttached());
    CHECK(riders[1]->GetMapId() == source_map->GetId());
}

TEST_CASE("MapWithEnteringPlayerRefusesDestruction", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    auto loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps()[0]};
    ptr<Critter> cr {server->CreateCritter(get_func("TestCritter"), true)};
    REQUIRE(cr->GetControlledByPlayer());

    function<void()> destroy {};

    SECTION("Map")
    {
        destroy = [&] { server->MapMngr.DestroyMap(map); };
    }
    SECTION("Location")
    {
        destroy = [&] { server->MapMngr.DestroyLocation(loc); };
    }
    SECTION("Content")
    {
        destroy = [&] { server->MapMngr.RegenerateMap(map); };
    }

    EventReaction reaction {server, &server->OnMapCritterIn, [&] { CHECK_THROWS_AS(destroy(), GenericException); }};
    server->MapMngr.TransferToMap(cr, map, mpos {30, 30}, mdir {}, std::nullopt);

    CHECK(reaction.IsDone());
    CHECK_FALSE(map->IsDestroying());
    CHECK_FALSE(loc->IsDestroying());
    CHECK(cr->GetMapId() == map->GetId());

    // The same request succeeds once the critter has arrived
    CHECK_NOTHROW(destroy());
    CHECK_FALSE(cr->IsDestroyed());
    CHECK_FALSE(cr->GetMapId());
}

TEST_CASE("ReentrantTargetDestructionInPreLoadFailsTheRestore", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    auto loc {CreateTestLocation(server, 1)};
    auto loc_holder {loc.hold_ref()};
    ident_t loc_id {loc->GetId()};
    ptr<Map> map {loc->GetMaps().front()};
    auto map_holder {map.hold_ref()};
    ident_t map_id {map->GetId()};
    ident_t cr_id {CreateTestCritter(server, map, mpos {20, 20})->GetId()};
    server->EntityMngr.MakePersistent(loc, true, true);
    server->DbStorage.WaitCommitChanges();

    SECTION("TargetMap")
    {
        server->UnloadCritter(server->EntityMngr.GetCritter(cr_id).take_not_null());
        server->DbStorage.WaitCommitChanges();
        EventReaction reaction {server, &server->OnCritterPreLoad, [&] { server->MapMngr.DestroyMap(map); }};

        CHECK_THROWS_WITH(server->LoadCritter(cr_id, false, map), Catch::Matchers::ContainsSubstring("Preload destroyed the target map"));
        CHECK(reaction.IsDone());
        CHECK(map->IsDestroyed());
        CHECK_FALSE(server->EntityMngr.GetCritter(cr_id));
        CHECK(server->DbStorage.Valid(get_func("Critters"), cr_id));
    }

    SECTION("RestoredLocation")
    {
        auto loc_doc {server->DbStorage.Get(get_func("Locations"), loc_id)};
        auto map_doc {server->DbStorage.Get(get_func("Maps"), map_id)};
        auto cr_doc {server->DbStorage.Get(get_func("Critters"), cr_id)};
        REQUIRE_FALSE(loc_doc.Empty());
        REQUIRE_FALSE(map_doc.Empty());
        REQUIRE_FALSE(cr_doc.Empty());

        server->MapMngr.DestroyLocation(loc);

        if (auto cr {server->EntityMngr.GetCritter(cr_id)}) {
            server->CrMngr.DestroyCritter(cr);
        }

        server->DbStorage.WaitCommitChanges();
        server->DbStorage.Insert(get_func("Locations"), loc_id, loc_doc);
        server->DbStorage.Insert(get_func("Maps"), map_id, map_doc);
        server->DbStorage.Insert(get_func("Critters"), cr_id, cr_doc);
        server->DbStorage.WaitCommitChanges();

        EventReaction reaction {server, &server->OnCritterPreLoad, [&] { server->MapMngr.DestroyLocation(server->EntityMngr.GetLocation(loc_id).take_not_null()); }};
        bool is_error {false};
        auto restored {server->EntityMngr.LoadLocation(loc_id, is_error)};

        CHECK(reaction.IsDone());
        CHECK(is_error);
        CHECK_FALSE(restored);
        CHECK_FALSE(server->EntityMngr.GetLocation(loc_id));
    }
}

TEST_CASE("DestructionBanStopsEveryEntryPointBeforeAnyChange", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    auto loc {CreateTestLocation(server, 1)};
    auto loc_holder {loc.hold_ref()};
    ptr<Map> map {loc->GetMaps().front()};
    auto map_holder {map.hold_ref()};
    auto cr {CreateTestCritter(server, map, mpos {20, 20}).hold_ref()};
    auto item {Server_Critter_AddItem(cr, get_func("TestItem")).hold_ref()};
    ptr<Item> map_item {server->ItemMngr.CreateItemOnHex(map, mpos {30, 20}, mdir {}, get_func("TestItem"), nullptr)};

    {
        EntityDestructionBan destruction_ban {};

        {
            EntityDestructionBan nested_ban {};
            CHECK_THROWS_AS(server->CrMngr.DestroyCritter(cr), EntityDestructionBanException);
        }

        CHECK_THROWS_AS(server->CrMngr.DestroyCritter(cr), EntityDestructionBanException);
        CHECK_THROWS_AS(server->UnloadCritter(cr), EntityDestructionBanException);
        CHECK_THROWS_AS(server->ItemMngr.DestroyItem(item), EntityDestructionBanException);
        CHECK_THROWS_AS(server->MapMngr.RegenerateMap(map), EntityDestructionBanException);
        CHECK_THROWS_AS(server->MapMngr.DestroyMap(map), EntityDestructionBanException);
        CHECK_THROWS_AS(server->MapMngr.DestroyLocation(loc), EntityDestructionBanException);
    }

    CHECK_FALSE(cr->IsDestroying());
    CHECK_FALSE(item->IsDestroying());
    CHECK_FALSE(map->IsDestroying());
    CHECK_FALSE(loc->IsDestroying());
    CHECK(cr->GetInvItems().size() == 1);
    CHECK(map->GetItem(map_item->GetId()) == map_item);
    CHECK(map->GetCritter(cr->GetId()) == cr);

    CHECK_NOTHROW(server->MapMngr.DestroyLocation(loc));
    CHECK(loc->IsDestroyed());
    CHECK(map->IsDestroyed());
}

TEST_CASE("NativePropertyWriteRefusesDestructionInItsEvents", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    bool by_script {GENERATE(false, true)};
    CAPTURE(by_script);

    auto loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    ptr<Critter> cr {CreateTestCritter(server, map, mpos {20, 20})};
    auto item {server->ItemMngr.CreateItemOnHex(map, mpos {24, 20}, mdir {}, get_func("TestItem"), nullptr).hold_ref()};
    bool refused {false};
    EventReaction reaction {cr, &cr->OnItemOnMapAppeared, [&] {
                                try {
                                    server->ItemMngr.DestroyItem(item);
                                }
                                catch (const EntityDestructionBanException&) {
                                    refused = true;
                                }
                            }};

    // The post-setter shows the item to the critter again, and only a script may lose the item on the way
    REQUIRE(cr->RemoveVisibleItem(item->GetId()));

    if (by_script) {
        item->SetValueAsInt(item->GetPropertyHidden(), 1);
    }
    else {
        item->SetHidden(true);
    }

    CHECK(reaction.IsDone());
    CHECK(refused == !by_script);
    CHECK(item->IsDestroyed() == by_script);
    CHECK(cr->IsSeeItem(item->GetId()) == !by_script);
}

TEST_CASE("QuestionsOfNativeCodeCannotDestroyEntities", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    auto loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    ptr<Critter> cr {CreateTestCritter(server, map, mpos {20, 20})};
    auto item {server->ItemMngr.CreateItemOnHex(map, mpos {24, 20}, mdir {}, get_func("TestItem"), nullptr).hold_ref()};

    SECTION("PropertyGetter")
    {
        ptr<const Property> prop {item->GetPropertyLightIntensity()};
        prop->SetGetter([&](nptr<Entity>, ptr<const Property>) -> PropertyRawData {
            server->ItemMngr.DestroyItem(item);
            return {};
        });
        auto reset_getter {scope_exit([prop]() noexcept { prop->SetGetter({}); })};

        CHECK_THROWS_AS(prop->CallGetter(item), EntityDestructionBanException);
    }

    SECTION("VisibilityHook")
    {
        ServerHooks hooks {};
        hooks.SetCritterVisibility("Test", [&](ptr<const Map>, ptr<const Critter>, ptr<const Critter>) {
            server->ItemMngr.DestroyItem(item);
            return CritterVisibilityMode::Full;
        });
        hooks.SetItemVisibility("Test", [&](ptr<const Map>, ptr<const Critter>, ptr<const Item>) {
            server->ItemMngr.DestroyItem(item);
            return true;
        });
        hooks.SetViewMapCritterVisibility("Test", [&](ptr<const Map>, nptr<const Entity>, mpos, ptr<const Critter>) {
            server->ItemMngr.DestroyItem(item);
            return CritterVisibilityMode::Full;
        });
        hooks.SetViewMapItemVisibility("Test", [&](ptr<const Map>, nptr<const Entity>, mpos, ptr<const Item>) {
            server->ItemMngr.DestroyItem(item);
            return true;
        });

        CHECK_THROWS_AS(hooks.CheckCritterVisibility(map, cr, cr), EntityDestructionBanException);
        CHECK_THROWS_AS(hooks.CheckItemVisibility(map, cr, item), EntityDestructionBanException);
        CHECK_THROWS_AS(hooks.CheckViewMapCritterVisibility(map, nullptr, mpos {20, 20}, cr), EntityDestructionBanException);
        CHECK_THROWS_AS(hooks.CheckViewMapItemVisibility(map, nullptr, mpos {20, 20}, item), EntityDestructionBanException);
    }

    SECTION("PathPredicate")
    {
        ScriptFuncDesc gag_desc {};
        gag_desc.Call = NativeDataCaller::NativeCall<&DestroyGagInPredicate>;
        item->SetIsGag(true);
        item->SetNoBlock(false);
        map->RecacheHexFlags(item->GetHex());
        REQUIRE_FALSE(map->IsHexMovable(item->GetHex()));

        // The failed predicate refuses the hex of the item, which is also the end of the way
        CHECK(Server_Map_GetPathLength(map, mpos {20, 24}, item->GetHex(), 0, ScriptFunc<bool, ptr<Item>> {&gag_desc}) == 0);
    }

    CHECK_FALSE(item->IsDestroying());
    CHECK(map->GetItem(item->GetId()) == item);
}

FO_END_NAMESPACE
