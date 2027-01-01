// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "Server.h"
#include "Test_ServerMapOperationsHelpers.h"
#include "WorldChangeBan.h"

FO_BEGIN_NAMESPACE

// Script exports are called directly: a script reaches the same bodies through the generated bridge
FO_SCRIPT_API ptr<Item> Server_Critter_AddItem(ptr<Critter> self, hstring pid);
FO_SCRIPT_API ptr<Item> Server_Critter_AddItem(ptr<Critter> self, ptr<ProtoItem> proto);
FO_SCRIPT_API void Server_Critter_AttachToCritter(ptr<Critter> self, ptr<Critter> cr);
FO_SCRIPT_API void Server_Critter_MakeControllable(ptr<Critter> self, bool controllable);
FO_SCRIPT_API void Server_Critter_SendItems(ptr<Critter> self, readonly_vector<nptr<Item>> items, bool owned, bool withInnerEntities, any_t contextParam);
FO_SCRIPT_API void Server_Critter_TransferToOffMapGroup(ptr<Critter> self, ptr<Critter> groupCr);
FO_SCRIPT_API void Server_Game_DestroyCritters(ptr<ServerEngine> server, readonly_vector<nptr<Critter>> critters);
FO_SCRIPT_API void Server_Game_DestroyEntities(ptr<ServerEngine> server, readonly_vector<nptr<ServerEntity>> entities);
FO_SCRIPT_API void Server_Game_DestroyItems(ptr<ServerEngine> server, readonly_vector<nptr<Item>> items);
FO_SCRIPT_API void Server_Game_MoveItems(ptr<ServerEngine> server, readonly_vector<nptr<Item>> items, ptr<Critter> toCr);
FO_SCRIPT_API void Server_Game_MoveItems(ptr<ServerEngine> server, readonly_vector<nptr<Item>> items, ptr<Map> toMap, mpos toHex);
FO_SCRIPT_API void Server_Game_MoveItems(ptr<ServerEngine> server, readonly_vector<nptr<Item>> items, ptr<Item> toCont);
FO_SCRIPT_API ptr<Item> Server_Item_AddItem(ptr<Item> self, hstring pid);
FO_SCRIPT_API ptr<Item> Server_Item_AddItem(ptr<Item> self, ptr<ProtoItem> proto);
FO_SCRIPT_API void Server_Item_RefreshVisibility(ptr<Item> self);
FO_SCRIPT_API void Server_Location_Regenerate(ptr<Location> self);
FO_SCRIPT_API vector<ident_t> Server_Map_GenerateContent(ptr<Map> self, hstring mapPid, mpos destHex);
FO_SCRIPT_API int32_t Server_Map_GetPathLength(ptr<Map> self, mpos fromHex, mpos toHex, int32_t cut, ScriptFunc<bool, ptr<Item>> gagCallabck);
FO_SCRIPT_API vector<ident_t> Server_Map_LoadRuntimeStaticItems(ptr<Map> self, hstring mapPid, mpos destHex, int64_t idOffset);
FO_SCRIPT_API void Server_Map_Regenerate(ptr<Map> self);
FO_SCRIPT_API bool Server_Map_RemoveStaticItem(ptr<Map> self, ident_t staticItemId);
FO_SCRIPT_API void Server_Map_UnloadRuntimeStaticItems(ptr<Map> self, readonly_vector<ident_t> runtimeStaticItemIds);
FO_SCRIPT_API nptr<Map> Server_Player_GetViewMapTarget(ptr<Player> self);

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

// Runs an action on every dispatch of an event and counts the dispatches
class EventWatch final
{
public:
    explicit EventWatch(ptr<EntityEvent> event, function<void()> action = {}) :
        _event {event},
        _action {std::move(action)}
    {
        Entity::EventCallbackData callback {};
        callback.SubscriptionPtr = reinterpret_cast<uintptr_t>(this);
        callback.Callback = [this](FuncCallData&) {
            _calls.fetch_add(1);

            if (_action) {
                _action();
            }

            return Entity::EventResult::ContinueChain;
        };

        _event->Subscribe(std::move(callback));
    }
    EventWatch(const EventWatch&) = delete;
    EventWatch(EventWatch&&) noexcept = delete;
    auto operator=(const EventWatch&) = delete;
    auto operator=(EventWatch&&) noexcept = delete;
    ~EventWatch() { _event->Unsubscribe(reinterpret_cast<uintptr_t>(this)); }

    [[nodiscard]] auto GetCalls() const noexcept -> int32_t { return _calls.load(); }

private:
    ptr<EntityEvent> _event;
    function<void()> _action {};
    std::atomic<int32_t> _calls {};
};

// An unrelated critter whose lock a thread holds outside of its contexts, so a wait of that thread does not give it away
class ThreadGate final
{
public:
    explicit ThreadGate(ptr<Critter> cr) :
        _cr {cr.hold_ref()},
        _lock {cr->GetEntityLock()}
    {
    }
    ThreadGate(const ThreadGate&) = delete;
    ThreadGate(ThreadGate&&) noexcept = delete;
    auto operator=(const ThreadGate&) = delete;
    auto operator=(ThreadGate&&) noexcept = delete;
    ~ThreadGate() = default;

    [[nodiscard]] auto Close() -> bool { return _lock->TryAcquire(); }
    void Open() noexcept { _lock->Release(); }

    // Gives away the locks of all contexts of the calling thread until the gate is open
    void Pass()
    {
        ScopedSyncContext ctx {};
        ctx.Sync(_cr);
    }

    void WaitForSomebody() const
    {
        while (_lock->WaiterCount() == 0) {
            std::this_thread::yield();
        }
    }

private:
    refcount_ptr<Critter> _cr;
    ptr<EntityLock> _lock;
};

// Counts the reported exceptions whose text contains the given one, in place of the callback of the test run
class ReportWatch final
{
public:
    explicit ReportWatch(string text) :
        _prevCallback {exceptions::get_callback()}
    {
        exceptions::set_callback([calls = _calls, text_ = std::move(text)](string_view message, const stack_trace::catched_data&, bool) mutable {
            if (message.find(text_) != string_view::npos) {
                calls->fetch_add(1);
            }
        });
    }
    ReportWatch(const ReportWatch&) = delete;
    ReportWatch(ReportWatch&&) noexcept = delete;
    auto operator=(const ReportWatch&) = delete;
    auto operator=(ReportWatch&&) noexcept = delete;
    ~ReportWatch() { exceptions::set_callback(std::move(_prevCallback)); }

    [[nodiscard]] auto TakeCount() noexcept -> int32_t { return _calls->exchange(0); }

private:
    exceptions::callback _prevCallback;
    shared_ptr<std::atomic_int32_t> _calls {safe_alloc::make_shared<std::atomic_int32_t>()};
};

// Every handler that a script may give to a property of the world fails until the returned flag is cleared.
// A handler cannot be removed and outlives the body of the test, so it shares the flag
static auto FailEveryPropertyHandler(ptr<ServerEngine> server) -> shared_ptr<std::atomic_bool>
{
    auto is_failing {safe_alloc::make_shared<std::atomic_bool>(true)};

    for (string_view type_name : {"Player", "Location", "Map", "Critter", "Item"}) {
        auto registrar {server->GetPropertyRegistrar(type_name)};
        FO_VERIFY_AND_THROW(registrar, "Missing property registrar", type_name);

        for (size_t i {1}; i < registrar->GetPropertiesCount(); i++) {
            auto prop {registrar->GetPropertyByIndexUnsafe(i)};

            if (prop->IsDisabled() || prop->IsVirtual()) {
                continue;
            }

            try {
                prop->AddPostSetter([is_failing](nptr<Entity>, ptr<const Property>) {
                    if (is_failing->load()) {
                        throw GenericException("Deliberate failure of a property handler");
                    }
                });
            }
            catch (const VerificationException&) {
                // Some lists of the engine take no handlers
                continue;
            }
        }
    }

    return is_failing;
}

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

// Players of the tests have no record: the links to critters and maps need none
static auto CreateTestPlayer(ptr<ServerEngine> server, ident_t id) -> refcount_ptr<Player>
{
    auto connection {safe_alloc::make_shared<ServerConnection>(server->Settings, NetworkServer::CreateDummyConnection(server->Settings, NetworkServer::DummyConnectionState::Connected), BakerTests::MakeTestChannelIdentity())};
    auto player {safe_alloc::make_refcounted<Player>(server, id, std::move(connection))};
    vector<ptr<ServerEntity>> extras {player};
    server->RequireCurrentSyncContext()->WidenEntities(extras);
    return player;
}

static auto GetEndEvent(ptr<ServerEngine> server, bool is_unload) -> ptr<EntityEvent>
{
    if (is_unload) {
        return &server->OnCritterUnload;
    }

    return &server->OnCritterFinish;
}

static void CoverOnly(ptr<ServerEngine> server, const vector<ptr<ServerEntity>>& entities)
{
    server->RequireCurrentSyncContext()->SyncEntities(entities);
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
    MAKE_SERVER_ONLY;

    auto loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    ptr<Critter> master {CreateTestCritter(server, map, mpos {20, 20})};
    auto sight_range {master->GetProperties()->GetRegistrar()->FindProperty("SightRange")};
    REQUIRE(sight_range);
    master->SetValueAsInt(sight_range, 20);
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
        EventReaction reaction {server, &server->OnItemInvOut, [&] { server->CrMngr.DestroyCritter(receiver); }};

        CHECK_NOTHROW(Server_Game_MoveItems(server, items, receiver));
        CHECK(reaction.IsDone());
        CHECK(receiver->IsDestroyed());
    }

    SECTION("Map")
    {
        auto loc {CreateTestLocation(server, 1)};
        ptr<Map> receiver {loc->GetMaps().front()};
        auto receiver_holder {receiver.hold_ref()};
        EventReaction reaction {server, &server->OnItemInvOut, [&] { server->MapMngr.DestroyMap(receiver); }};

        CHECK_NOTHROW(Server_Game_MoveItems(server, items, receiver, mpos {20, 20}));
        CHECK(reaction.IsDone());
        CHECK(receiver->IsDestroyed());
    }

    SECTION("Container")
    {
        ptr<Item> receiver {server->ItemMngr.CreateItem(item_pid, nullptr)};
        auto receiver_holder {receiver.hold_ref()};
        EventReaction reaction {server, &server->OnItemInvOut, [&] { server->ItemMngr.DestroyItem(receiver); }};

        CHECK_NOTHROW(Server_Game_MoveItems(server, items, receiver));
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
        CHECK_THROWS_AS(Server_Item_AddItem(container, proto), ScriptException);
    }
    else {
        CHECK_THROWS_AS(Server_Item_AddItem(container, item_pid), ScriptException);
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

TEST_CASE("ReentrantItemDestructionInDisappearanceReachesTheOtherObservers", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    auto loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    ptr<Critter> first {CreateTestCritter(server, map, mpos {20, 20})};
    ptr<Critter> second {CreateTestCritter(server, map, mpos {21, 20})};
    ptr<Item> item {server->ItemMngr.CreateItemOnHex(map, mpos {24, 20}, mdir {}, get_func("TestItem"), nullptr)};
    auto item_holder {item.hold_ref()};
    ident_t item_id {item->GetId()};

    REQUIRE(first->CheckVisibleItem(item_id));
    REQUIRE(second->CheckVisibleItem(item_id));
    EventReaction reaction {first, &first->OnItemOnMapDisappeared, [&] { server->ItemMngr.DestroyItem(item); }};
    EventReaction late_reaction {second, &second->OnItemOnMapDisappeared, [] { }};

    CHECK_NOTHROW(map->RemoveItem(item_id));

    CHECK(reaction.IsDone());
    CHECK(item->IsDestroyed());
    CHECK_FALSE(second->CheckVisibleItem(item_id));
    CHECK_FALSE(late_reaction.IsDone());
}

TEST_CASE("ReentrantItemReturnInDisappearanceStaysInSight", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    auto loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    ptr<Critter> first {CreateTestCritter(server, map, mpos {20, 20})};
    ptr<Critter> second {CreateTestCritter(server, map, mpos {21, 20})};
    ptr<Item> item {server->ItemMngr.CreateItemOnHex(map, mpos {24, 20}, mdir {}, get_func("TestItem"), nullptr)};
    ident_t item_id {item->GetId()};

    REQUIRE(first->CheckVisibleItem(item_id));
    REQUIRE(second->CheckVisibleItem(item_id));
    EventReaction reaction {first, &first->OnItemOnMapDisappeared, [&] { map->AddItem(item, mpos {23, 20}, mdir {}, nullptr); }};
    EventReaction late_reaction {second, &second->OnItemOnMapDisappeared, [] { }};

    CHECK_NOTHROW(map->RemoveItem(item_id));

    CHECK(reaction.IsDone());
    CHECK(map->GetItem(item_id) == item);
    CHECK(first->CheckVisibleItem(item_id));
    CHECK(second->CheckVisibleItem(item_id));
    CHECK_FALSE(late_reaction.IsDone());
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
    MAKE_SERVER_ONLY;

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

        CHECK_THROWS_WITH(Server_Map_Regenerate(map), Catch::Matchers::ContainsSubstring("Map destroyed during generation"));

        CHECK(reaction.IsDone());
        CHECK(map->IsDestroyed());
    }

    SECTION("MapFromItem")
    {
        (void)server->ItemMngr.CreateItemOnHex(map, mpos {20, 20}, mdir {}, get_func("TestItem"), nullptr);
        (void)server->ItemMngr.CreateItemOnHex(map, mpos {24, 20}, mdir {}, get_func("TestItem"), nullptr);
        EventReaction reaction {server, &server->OnItemFinish, [&] { server->MapMngr.DestroyMap(map); }};

        CHECK_THROWS_WITH(Server_Map_Regenerate(map), Catch::Matchers::ContainsSubstring("Map destroyed during generation"));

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
        (void)container->AddItemToContainer(item);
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
    MAKE_SERVER_ONLY;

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

TEST_CASE("WorldChangeBanStopsEveryEntryPointBeforeAnyChange", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    hstring critter_pid {get_func("TestCritter")};
    hstring item_pid {get_func("TestItem")};
    hstring map_pid {get_func("TestMap")};
    auto loc {CreateTestLocation(server, 2)};
    auto loc_holder {loc.hold_ref()};
    ptr<Map> map {loc->GetMaps().front()};
    auto map_holder {map.hold_ref()};
    ptr<Map> other_map {loc->GetMaps().back()};
    auto cr {CreateTestCritter(server, map, mpos {20, 20}).hold_ref()};
    ptr<Critter> other_cr {CreateTestCritter(server, map, mpos {22, 20})};
    ptr<Critter> rider {CreateTestCritter(server, map, mpos {24, 20})};
    Server_Critter_AttachToCritter(rider, other_cr);
    REQUIRE(rider->GetIsAttached());
    auto item {Server_Critter_AddItem(cr, item_pid).hold_ref()};
    ptr<Item> map_item {server->ItemMngr.CreateItemOnHex(map, mpos {30, 20}, mdir {}, item_pid, nullptr)};
    size_t entities_count {server->EntityMngr.GetEntitiesCount()};

    {
        WorldChangeBan change_ban {};

        {
            WorldChangeBan nested_ban {};
            CHECK_THROWS_AS(server->CrMngr.DestroyCritter(cr), WorldChangeBanException);
        }

        CHECK_THROWS_AS(server->CrMngr.DestroyCritter(cr), WorldChangeBanException);
        CHECK_THROWS_AS(server->UnloadCritter(cr), WorldChangeBanException);
        CHECK_THROWS_AS(server->ItemMngr.DestroyItem(item), WorldChangeBanException);
        CHECK_THROWS_AS(server->MapMngr.RegenerateMap(map), WorldChangeBanException);
        CHECK_THROWS_AS(server->MapMngr.DestroyMap(map), WorldChangeBanException);
        CHECK_THROWS_AS(server->MapMngr.DestroyLocation(loc), WorldChangeBanException);

        CHECK_THROWS_AS(server->CreateCritter(critter_pid, false), WorldChangeBanException);
        CHECK_THROWS_AS(CreateTestCritter(server, map, mpos {26, 20}), WorldChangeBanException);
        CHECK_THROWS_AS(Server_Critter_AddItem(cr, item_pid), WorldChangeBanException);
        CHECK_THROWS_AS(Server_Item_AddItem(map_item, item_pid), WorldChangeBanException);
        CHECK_THROWS_AS(server->ItemMngr.CreateItem(item_pid, nullptr), WorldChangeBanException);
        CHECK_THROWS_AS(server->ItemMngr.CloneItem(item), WorldChangeBanException);
        CHECK_THROWS_AS(server->ItemMngr.CreateItemOnHex(map, mpos {32, 20}, mdir {}, item_pid, nullptr), WorldChangeBanException);
        CHECK_THROWS_AS(CreateTestLocation(server, 1), WorldChangeBanException);
        CHECK_THROWS_AS(server->MapMngr.CreateMap(map_pid, loc), WorldChangeBanException);

        CHECK_THROWS_AS(server->ItemMngr.MoveItem(item, other_cr), WorldChangeBanException);
        CHECK_THROWS_AS(server->ItemMngr.MoveItem(item, map, mpos {32, 20}, mdir {}), WorldChangeBanException);
        CHECK_THROWS_AS(server->ItemMngr.MoveItem(item, map_item), WorldChangeBanException);
        CHECK_THROWS_AS(server->MapMngr.TransferToMap(cr, other_map, mpos {20, 20}, mdir {}, std::nullopt), WorldChangeBanException);
        CHECK_THROWS_AS(server->MapMngr.TransferOffMap(cr, {}), WorldChangeBanException);

        CHECK_THROWS_AS(cr->AttachToCritter(other_cr), WorldChangeBanException);
        CHECK_THROWS_AS(rider->DetachFromCritter(), WorldChangeBanException);
    }

    CHECK_FALSE(cr->IsDestroying());
    CHECK_FALSE(item->IsDestroying());
    CHECK_FALSE(map->IsDestroying());
    CHECK_FALSE(loc->IsDestroying());
    CHECK(server->EntityMngr.GetEntitiesCount() == entities_count);
    CHECK(cr->GetInvItems().size() == 1);
    CHECK(cr->GetHex() == mpos {20, 20});
    CHECK_FALSE(cr->GetIsAttached());
    CHECK(rider->GetIsAttached());
    CHECK(map->GetItem(map_item->GetId()) == map_item);
    CHECK(map->GetCritter(cr->GetId()) == cr);

    CHECK_NOTHROW(server->MapMngr.DestroyLocation(loc));
    CHECK(loc->IsDestroyed());
    CHECK(map->IsDestroyed());
}

TEST_CASE("WorldChangeBanRefusesToPartPlayersAndCritters", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    auto make_player {[&](ident_t id) -> refcount_ptr<Player> {
        auto connection {safe_alloc::make_shared<ServerConnection>(server->Settings, NetworkServer::CreateDummyConnection(server->Settings, NetworkServer::DummyConnectionState::Connected), BakerTests::MakeTestChannelIdentity())};
        auto player {safe_alloc::make_refcounted<Player>(server, id, std::move(connection))};
        vector<ptr<ServerEntity>> extras {player};
        server->RequireCurrentSyncContext()->WidenEntities(extras);
        return player;
    }};

    auto player {make_player(ident_t {1000001})};
    auto free_player {make_player(ident_t {1000002})};
    ptr<Critter> cr {server->CreateCritter(get_func("TestCritter"), true)};
    ptr<Critter> free_cr {server->CreateCritter(get_func("TestCritter"), true)};
    cr->AttachPlayer(player);

    {
        WorldChangeBan change_ban {};

        CHECK_THROWS_AS(cr->DetachPlayer(), WorldChangeBanException);
        CHECK_THROWS_AS(free_cr->AttachPlayer(free_player), WorldChangeBanException);
        CHECK_THROWS_AS(server->SwitchPlayerCritter(player, free_cr), WorldChangeBanException);
        CHECK_THROWS_AS(server->SwitchPlayerCritter(player, nullptr), WorldChangeBanException);
    }

    CHECK(cr->GetPlayer() == player);
    CHECK(player->GetControlledCritter() == cr);
    CHECK_FALSE(static_cast<bool>(free_cr->GetPlayer()));
    CHECK_FALSE(static_cast<bool>(free_player->GetControlledCritter()));

    CHECK_NOTHROW(cr->DetachPlayer());
    CHECK_FALSE(static_cast<bool>(cr->GetPlayer()));
    CHECK_FALSE(static_cast<bool>(player->GetControlledCritter()));
}

// Native code walks the static items of a map while it asks a script, and a run-time one is freed when it leaves its map
TEST_CASE("WorldChangeBanKeepsTheStaticItemsOfAMap", "[server][map][lifetime][reentrant]")
{
    MAKE_SERVER;

    hstring content_pid {get_func("ContentMap")};
    auto content_proto {server->GetProtoMap(content_pid)};
    REQUIRE(content_proto);
    vector<hstring> map_pids {get_func("StaticMap")};
    ptr<Location> loc {server->MapMngr.CreateLocation(get_func("TestLocation"), map_pids)};
    ptr<Map> map {loc->GetMaps().front()};
    ptr<Item> item {server->ItemMngr.CreateItemOnHex(map, mpos {40, 10}, mdir {}, get_func("TestItem"), nullptr)};
    ident_t baked_id {ident_t {21}};
    vector<ident_t> loaded_ids {Server_Map_LoadRuntimeStaticItems(map, content_pid, mpos {20, 20}, 1000)};
    REQUIRE(loaded_ids.size() == 2);
    auto static_items {map->GetStaticItems(hstring {})};
    REQUIRE(static_items.size() == 4);
    size_t entities_count {server->EntityMngr.GetEntitiesCount()};
    int32_t refusals {0};

    // A source map that is not in memory is read first, which may wait for another thread
    REQUIRE(server->MapMngr.UnloadStaticMap(content_proto));

    auto count_refusal {[&refusals](const function<void()>& change) {
        try {
            change();
        }
        catch (const WorldChangeBanException&) {
            refusals++;
        }
    }};
    auto change_content {[&] {
        count_refusal([&] { (void)Server_Map_RemoveStaticItem(map, baked_id); });
        count_refusal([&] { Server_Map_UnloadRuntimeStaticItems(map, loaded_ids); });
        count_refusal([&] { (void)Server_Map_LoadRuntimeStaticItems(map, content_pid, mpos {30, 30}, 2000); });
        count_refusal([&] { (void)Server_Map_GenerateContent(map, content_pid, mpos {5, 30}); });
    }};

    SECTION("PropertyHandler")
    {
        item->GetPropertyElevation()->AddPostSetter([&](nptr<Entity>, ptr<const Property>) { change_content(); });
        CHECK_NOTHROW(item->SetElevation(1));
    }

    SECTION("PropertyGetter")
    {
        ptr<const Property> prop {item->GetPropertyLightIntensity()};
        prop->SetGetter([&](nptr<Entity>, ptr<const Property>) -> PropertyRawData {
            change_content();
            return {};
        });
        auto reset_getter {scope_exit([prop]() noexcept { prop->SetGetter({}); })};

        CHECK_NOTHROW(prop->CallGetter(item));
    }

    SECTION("PathPredicate")
    {
        item->SetNoBlock(false);
        item->SetIsGag(true);
        REQUIRE_FALSE(map->IsHexMovable(item->GetHex()));
        bool asked {false};
        ScriptFuncDesc gag_desc {};
        gag_desc.Call = [&](FuncCallData& call) {
            // The search asks for the hex more than once
            if (!asked) {
                asked = true;
                change_content();
            }

            *cast_from_void<bool*>(call.RetData.get()) = true;
        };

        CHECK(Server_Map_GetPathLength(map, mpos {40, 14}, item->GetHex(), 0, ScriptFunc<bool, ptr<Item>> {&gag_desc}) > 0);
    }

    CHECK(refusals == 4);
    CHECK(map->GetStaticItems(hstring {}) == static_items);
    CHECK_FALSE(map->HasRemovedStaticItems());
    CHECK(map->GetRemovedStaticItemIds().empty());
    CHECK_FALSE(map->IsHexMovable(mpos {12, 13}));
    CHECK_FALSE(map->IsHexMovable(mpos {22, 23}));
    CHECK(map->IsHexMovable(mpos {32, 33}));
    CHECK(server->EntityMngr.GetEntitiesCount() == entities_count);
    CHECK_FALSE(server->MapMngr.IsStaticMapLoaded(content_proto));

    // The same requests succeed once nobody asks the script
    change_content();
    CHECK(refusals == 4);
    CHECK(map->IsHexMovable(mpos {12, 13}));
    CHECK(map->IsHexMovable(mpos {22, 23}));
    CHECK_FALSE(map->IsHexMovable(mpos {32, 33}));
    CHECK(map->GetStaticItems(hstring {}).size() == 3);
    CHECK(server->EntityMngr.GetEntitiesCount() == entities_count + 3);
}

// The lists of the old holder keep naming an entity that gets a new holder too early
TEST_CASE("EntityGetsANewHolderOnlyAfterItHasLeftTheOldOne", "[server][lifetime]")
{
    MAKE_SERVER;

    hstring item_pid {get_func("TestItem")};
    ptr<Location> loc {CreateTestLocation(server, 2)};
    ptr<Location> other_loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    ptr<Map> other_map {loc->GetMaps().back()};
    ptr<Critter> cr {CreateTestCritter(server, map, mpos {20, 20})};
    ptr<Critter> other_cr {CreateTestCritter(server, map, mpos {24, 20})};
    ptr<Item> item {Server_Critter_AddItem(cr, item_pid)};
    ptr<Item> container {server->ItemMngr.CreateItemOnHex(map, mpos {30, 20}, mdir {}, item_pid, nullptr)};

    SECTION("Item")
    {
        CHECK_THROWS_AS(item->SetParent(other_cr), VerificationException);
        CHECK_THROWS_AS(other_cr->SetItem(item), VerificationException);
        CHECK_THROWS_AS(server->CrMngr.AddItemToCritter(other_cr, item, false), VerificationException);
        CHECK_THROWS_AS(map->AddItem(item, mpos {32, 20}, mdir {60}, nullptr), VerificationException);
        CHECK_THROWS_AS(container->AddItemToContainer(item), VerificationException);
        CHECK_THROWS_AS(container->SetItemToContainer(item), VerificationException);

        CHECK(item->GetParent() == cr);
        CHECK(cr->GetInvItems() == vector<ptr<Item>> {item});
        CHECK_FALSE(other_cr->HasItems());
        CHECK_FALSE(map->GetItem(item->GetId()));
        CHECK_FALSE(container->HasInnerItems());

        // The placement is written before the link, so the refusal has to come before both
        CHECK(item->GetOwnership() == ItemOwnership::CritterInventory);
        CHECK(item->GetCritterId() == cr->GetId());
        CHECK_FALSE(item->GetMapId());
        CHECK(item->GetHex() == mpos {});
        CHECK(item->GetDir() == mdir {});
        CHECK_FALSE(item->GetContainerId());

        server->CrMngr.RemoveItemFromCritter(cr, item, false);
        CHECK_FALSE(item->GetParent());
        CHECK_NOTHROW(container->AddItemToContainer(item));
        CHECK(item->GetParent() == container);
    }

    SECTION("Critter")
    {
        CHECK_THROWS_AS(cr->SetParent(other_map), VerificationException);
        CHECK_THROWS_AS(other_map->AddCritter(cr), VerificationException);
        CHECK_THROWS_AS(server->MapMngr.AddCritterToMap(cr, other_map, mpos {40, 40}, mdir {60}, ident_t {}), VerificationException);

        CHECK(cr->GetParent() == map);
        CHECK(map->GetCritter(cr->GetId()) == cr);
        CHECK_FALSE(other_map->HasCritters());
        CHECK(cr->GetMapId() == map->GetId());
        CHECK(cr->GetHex() == mpos {20, 20});
        CHECK(cr->GetDir() == mdir {});

        CHECK_NOTHROW(server->MapMngr.TransferToMap(cr, other_map, mpos {40, 40}, mdir {}, std::nullopt));
        CHECK(cr->GetParent() == other_map);
    }

    SECTION("Map")
    {
        CHECK_THROWS_AS(map->SetLocation(other_loc), VerificationException);

        CHECK(map->GetParent() == loc);
        CHECK(map->GetLocation() == loc);
        CHECK(other_loc->GetMaps().size() == 1);
    }
}

TEST_CASE("WorldChangeBanKeepsTheLocksOfItsThread", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER_ONLY;

    ptr<Location> loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    ptr<Critter> cr {CreateTestCritter(server, map, mpos {20, 20})};
    ptr<Location> foreign_loc {CreateTestLocation(server, 1)};
    auto ctx {server->RequireCurrentSyncContext()};
    vector<ptr<ServerEntity>> cover {loc};
    vector<ptr<ServerEntity>> covered {cr, map};
    vector<ptr<ServerEntity>> foreign {foreign_loc};
    ctx->SyncEntities(cover);
    REQUIRE(IsEntityAccessValid(cr));
    REQUIRE_FALSE(IsEntityAccessValid(foreign_loc));

    {
        WorldChangeBan change_ban {};

        // A script below the ban runs in a context of its own
        ScopedSyncContext script_ctx {};

        CHECK_NOTHROW(script_ctx.GetContext().SyncEntities(covered));
        CHECK_THROWS_AS(script_ctx.GetContext().SyncEntities(foreign), WorldChangeBanException);
        CHECK_THROWS_AS(script_ctx.GetContext().WidenEntities(foreign), WorldChangeBanException);
        CHECK_THROWS_AS(script_ctx.GetContext().YieldLocks(), WorldChangeBanException);
        CHECK(IsEntityAccessValid(cr));
        CHECK(IsEntityAccessValid(map));
        CHECK(IsEntityAccessValid(loc));
        CHECK_FALSE(IsEntityAccessValid(foreign_loc));
    }

    CHECK(IsEntityAccessValid(loc));
    CHECK_NOTHROW(ctx->WidenEntities(foreign));
    CHECK(IsEntityAccessValid(foreign_loc));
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
                                catch (const WorldChangeBanException&) {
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

        CHECK_THROWS_AS(prop->CallGetter(item), WorldChangeBanException);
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
        hooks.SetInventoryItemVisibility("Test", [&](ptr<const Item>) {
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

        CHECK_THROWS_AS(hooks.CheckCritterVisibility(map, cr, cr), WorldChangeBanException);
        CHECK_THROWS_AS(hooks.CheckItemVisibility(map, cr, item), WorldChangeBanException);
        CHECK_THROWS_AS(hooks.CheckViewMapCritterVisibility(map, nullptr, mpos {20, 20}, cr), WorldChangeBanException);
        CHECK_THROWS_AS(hooks.CheckViewMapItemVisibility(map, nullptr, mpos {20, 20}, item), WorldChangeBanException);

        // Removal and destruction ask this rule too, so its failure is reported and keeps the item private
        CHECK_FALSE(hooks.CheckInventoryItemVisibility(item));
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

// A handler learns of a value in the middle of the work of the engine, so its failure is reported and stops nothing halfway
TEST_CASE("FailingPropertyHandlersStopNoWorkOfTheEngine", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    hstring item_pid {get_func("TestItem")};
    auto loc {CreateTestLocation(server, 2)};
    ptr<Map> map {loc->GetMaps().front()};
    ptr<Map> other_map {loc->GetMaps().back()};
    auto player {CreateTestPlayer(server, ident_t {1000001})};
    size_t items_count {server->EntityMngr.GetItemsCount()};
    size_t critters_count {server->EntityMngr.GetCrittersCount()};
    ReportWatch failures {"Deliberate failure of a property handler"};
    auto is_failing {FailEveryPropertyHandler(server)};
    auto stop_failing {scope_exit([is_failing]() mutable noexcept { is_failing->store(false); })};

    auto cr {CreateTestCritter(server, map, mpos {20, 20}).hold_ref()};
    auto rider {CreateTestCritter(server, map, mpos {24, 20}).hold_ref()};
    ident_t cr_id {cr->GetId()};
    CHECK(failures.TakeCount() != 0);
    CHECK(server->EntityMngr.GetCritter(cr_id) == cr);
    CHECK(cr->GetMapId() == map->GetId());
    CHECK(map->GetCritter(cr_id) == cr);

    SECTION("Items")
    {
        auto container {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), false).hold_ref()};
        auto item {server->ItemMngr.CreateItemOnHex(map, mpos {30, 30}, mdir {}, item_pid, nullptr).hold_ref()};
        ident_t item_id {item->GetId()};

        auto check_place {[&](ItemOwnership ownership) {
            CAPTURE(ownership);
            CHECK(failures.TakeCount() != 0);
            CHECK(item->GetOwnership() == ownership);
            CHECK(item->GetMapId() == (ownership == ItemOwnership::MapHex ? map->GetId() : ident_t {}));
            CHECK(item->GetCritterId() == (ownership == ItemOwnership::CritterInventory ? cr_id : ident_t {}));
            CHECK(item->GetContainerId() == (ownership == ItemOwnership::ItemContainer ? container->GetId() : ident_t {}));
            CHECK(static_cast<bool>(map->GetItem(item_id)) == (ownership == ItemOwnership::MapHex));
            CHECK(static_cast<bool>(cr->GetInvItem(item_id)) == (ownership == ItemOwnership::CritterInventory));
            CHECK(static_cast<bool>(container->GetInnerItem(item_id)) == (ownership == ItemOwnership::ItemContainer));
        }};

        check_place(ItemOwnership::MapHex);
        CHECK(server->ItemMngr.MoveItem(item, container) == item);
        check_place(ItemOwnership::ItemContainer);
        CHECK(server->ItemMngr.MoveItem(item, cr) == item);
        check_place(ItemOwnership::CritterInventory);
        CHECK(server->ItemMngr.MoveItem(item, map, mpos {32, 30}, mdir {}) == item);
        check_place(ItemOwnership::MapHex);
        CHECK(server->ItemMngr.MoveItem(item, container) == item);
        check_place(ItemOwnership::ItemContainer);

        CHECK_NOTHROW(server->ItemMngr.DestroyItem(container));
        CHECK(container->IsDestroyed());
        CHECK(item->IsDestroyed());
        CHECK_FALSE(cr->HasItems());
        CHECK(server->EntityMngr.GetItemsCount() == items_count);
    }

    SECTION("Critters")
    {
        cr->MarkIsForPlayer();
        CHECK_NOTHROW(server->SwitchPlayerCritter(player, cr));
        CHECK(failures.TakeCount() != 0);
        CHECK(cr->GetPlayer() == player);
        CHECK(player->GetControlledCritter() == cr);
        CHECK(player->GetControlledCritterId() == cr_id);

        CHECK_NOTHROW(Server_Critter_AttachToCritter(rider, cr));
        CHECK(failures.TakeCount() != 0);
        CHECK(rider->GetAttachMaster() == cr_id);
        CHECK(cr->GetAttachedCritters().size() == 1);

        CHECK_NOTHROW(server->MapMngr.TransferToMap(cr, other_map, mpos {30, 30}, mdir {}, std::nullopt));
        CHECK(failures.TakeCount() != 0);

        for (ptr<Critter> moved : {cr.as_ptr(), rider.as_ptr()}) {
            CHECK(moved->GetMapId() == other_map->GetId());
            CHECK(other_map->GetCritter(moved->GetId()) == moved);
            CHECK_FALSE(map->GetCritter(moved->GetId()));
        }

        CHECK_NOTHROW(server->MapMngr.TransferOffMap(cr, {}));
        CHECK(failures.TakeCount() != 0);
        CHECK_FALSE(cr->GetMapId());
        CHECK(cr->GetRawOffMapGroup());
        CHECK_FALSE(other_map->GetCritter(cr_id));

        CHECK_NOTHROW(server->MapMngr.TransferToMap(cr, map, mpos {22, 22}, mdir {}, std::nullopt));
        CHECK(failures.TakeCount() != 0);
        CHECK(map->GetCritter(cr_id) == cr);
        CHECK_FALSE(cr->GetRawOffMapGroup());

        CHECK_NOTHROW(server->SwitchPlayerCritter(player, nullptr));
        CHECK(failures.TakeCount() != 0);
        CHECK_FALSE(static_cast<bool>(cr->GetPlayer()));
        CHECK_FALSE(player->GetControlledCritterId());
        cr->UnmarkIsForPlayer();
    }

    CHECK_NOTHROW(server->CrMngr.DestroyCritter(cr));
    CHECK(cr->IsDestroyed());
    CHECK_FALSE(server->EntityMngr.GetCritter(cr_id));
    CHECK_FALSE(rider->IsDestroyed());
    CHECK_FALSE(rider->GetIsAttached());

    CHECK_NOTHROW(server->MapMngr.DestroyLocation(loc));
    CHECK(rider->IsDestroyed());
    CHECK(server->EntityMngr.GetCrittersCount() == critters_count);
}

// The teardown may have to wait for the place where a handler has left the entity, and there no wait is possible
TEST_CASE("NothingBeginsToEndWhileAnEnginePropertyIsWritten", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER;

    int32_t way {GENERATE(0, 1, 2, 3, 4)};
    CAPTURE(way);

    auto loc {CreateTestLocation(server, 1).hold_ref()};
    auto map {loc->GetMaps().front().hold_ref()};
    auto player_cr {server->CreateCritter(get_func("TestCritter"), true).hold_ref()};
    server->MapMngr.TransferToMap(player_cr, map, mpos {10, 10}, mdir {}, std::nullopt);
    auto cr {CreateTestCritter(server, map, mpos {20, 20}).hold_ref()};
    auto end {[&] {
        switch (way) {
        case 0:
            server->CrMngr.DestroyCritter(cr);
            break;
        case 1:
            server->UnloadCritter(cr);
            break;
        case 2:
            server->MapMngr.DestroyMap(map);
            break;
        case 3:
            server->MapMngr.DestroyLocation(loc);
            break;
        default:
            server->MapMngr.RegenerateMap(map);
            break;
        }
    }};
    ptr<ServerEntity> ending {cr};

    if (way == 2) {
        ending = map;
    }
    else if (way == 3) {
        ending = loc;
    }

    {
        server->LockForPropertyAccess();
        auto unlock_engine {scope_exit([&server]() noexcept { server->UnlockForPropertyAccess(); })};

        CHECK_THROWS_AS(end(), EntitySyncException);
    }

    CHECK_FALSE(loc->IsDestroying());
    CHECK_FALSE(map->IsDestroying());
    CHECK_FALSE(cr->IsDestroying());
    CHECK(map->GetCritter(cr->GetId()) == cr);
    CHECK(map->GetCritter(player_cr->GetId()) == player_cr);

    CHECK_NOTHROW(end());
    CHECK(ending->IsDestroyed());
    CHECK_FALSE(player_cr->IsDestroyed());
}

// A handler that ends the map leaves the item that is being made for it, on a hex or in a container, without a holder
TEST_CASE("ContentOfAMapThatEndsMeanwhileLeavesNoItemBehind", "[server][map][lifetime][reentrant]")
{
    MAKE_SERVER;

    int32_t made_items {GENERATE(0, 1)};
    CAPTURE(made_items);

    auto content_proto {server->GetProtoMap(get_func("ContentMap"))};
    REQUIRE(content_proto);
    auto loc {CreateTestLocation(server, 1).hold_ref()};
    auto map {loc->GetMaps().front().hold_ref()};
    size_t items_count {server->EntityMngr.GetItemsCount()};

    EventReaction reaction {server, &server->OnItemInit, [&] { server->MapMngr.DestroyMap(map); }, made_items};
    CHECK_THROWS(server->MapMngr.GenerateContent(map, content_proto, mpos {50, 60}));
    CHECK(reaction.IsDone());
    CHECK(map->IsDestroyed());
    CHECK(server->EntityMngr.GetItemsCount() == items_count);
}

// A shutdown aborts the waits that are in its way. The teardown cannot stop halfway, so it waits for the holder once more
TEST_CASE("CritterEndsEvenWhenTheWaitForItsHolderIsAborted", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER_ONLY;

    bool is_unload {GENERATE(false, true)};
    CAPTURE(is_unload);

    auto loc {CreateTestLocation(server, 1)};
    auto other_loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    ptr<Map> other_map {other_loc->GetMaps().front()};
    auto cr {CreateTestCritter(server, map, mpos {20, 20}).hold_ref()};
    auto resident {CreateTestCritter(server, other_map, mpos {50, 50}).hold_ref()};
    ptr<EntityLock> other_map_lock {other_map->GetEntityLock()};
    std::atomic_bool has_moved {false};
    std::atomic_bool resident_taken {false};

    EventReaction reaction {server, GetEndEvent(server, is_unload), [&] {
                                {
                                    ScopedSyncContext handler_ctx {};
                                    handler_ctx.GetContext().SyncEntities(vector<ptr<ServerEntity>> {cr, map, other_map, other_loc});
                                    server->MapMngr.TransferToMap(cr, other_map, mpos {30, 30}, mdir {}, std::nullopt);
                                }

                                has_moved.store(true);

                                while (!resident_taken.load()) {
                                    std::this_thread::yield();
                                }
                            }};

    CoverOnly(server, {cr, map});

    // Whoever holds a critter of the map keeps the others from taking the map itself
    std::thread foreign {[&] {
        while (!has_moved.load()) {
            std::this_thread::yield();
        }

        ScopedSyncContext foreign_ctx {};
        foreign_ctx.Sync(resident);
        resident_taken.store(true);

        while (other_map_lock->WaiterCount() == 0) {
            std::this_thread::yield();
        }

        other_map_lock->AbortPendingWaiters();
        precise_sleep(std::chrono::milliseconds {20});
    }};
    auto join_foreign {scope_exit([&foreign]() noexcept { foreign.join(); })};

    if (is_unload) {
        CHECK_NOTHROW(server->UnloadCritter(cr));
    }
    else {
        CHECK_NOTHROW(server->CrMngr.DestroyCritter(cr));
    }

    CHECK(reaction.IsDone());
    CHECK(cr->IsDestroyed());

    CoverOnly(server, {map, other_map});
    CHECK_FALSE(map->HasCritters());
    CHECK(other_map->GetCritters().size() == 1);
}

// The map comes to its end without the spectator that could not be told, whose view shows nothing from then on
TEST_CASE("MapEndsEvenWhenTheWaitForItsSpectatorIsAborted", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER_ONLY;

    auto loc {CreateTestLocation(server, 1)};
    auto map {loc->GetMaps().front().hold_ref()};
    auto player {CreateTestPlayer(server, ident_t {1000001})};
    auto told_player {CreateTestPlayer(server, ident_t {1000002})};
    ptr<EntityLock> player_lock {player->GetEntityLock()};
    player->SetViewMap(map, mpos {20, 20});
    told_player->SetViewMap(map, mpos {30, 30});
    std::atomic_bool player_taken {false};

    CoverOnly(server, {loc});

    std::thread foreign {[&] {
        ScopedSyncContext foreign_ctx {};
        foreign_ctx.Sync(player);
        player_taken.store(true);

        while (player_lock->WaiterCount() == 0) {
            std::this_thread::yield();
        }

        player_lock->AbortPendingWaiters();
    }};
    auto join_foreign {scope_exit([&foreign]() noexcept { foreign.join(); })};

    while (!player_taken.load()) {
        std::this_thread::yield();
    }

    CHECK_NOTHROW(server->MapMngr.DestroyMap(map));
    CHECK(map->IsDestroyed());
    CHECK_FALSE(loc->HasMaps());

    CoverOnly(server, {player, told_player});
    CHECK_FALSE(static_cast<bool>(told_player->GetViewMap()));
    CHECK(player->GetViewMapTarget() == map);
    player->ResetViewMap();
}

TEST_CASE("CritterIsNotRestoredOnAMapThatHasBegunToEnd", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER;

    auto loc {CreateTestLocation(server, 1)};
    auto map {loc->GetMaps().front().hold_ref()};
    ident_t cr_id {CreateTestCritter(server, map, mpos {20, 20})->GetId()};
    server->EntityMngr.MakePersistent(loc, true, true);
    server->UnloadCritter(server->EntityMngr.GetCritter(cr_id).take_not_null());
    server->DbStorage.WaitCommitChanges();

    ThreadGate end_begun {server->CreateCritter(get_func("TestCritter"), false)};
    ThreadGate load_ended {server->CreateCritter(get_func("TestCritter"), false)};
    std::atomic_bool destroyer_ready {false};
    std::atomic_bool destroyer_failed {false};

    CoverOnly(server, {});
    REQUIRE(load_ended.Close());

    std::thread destroyer {[&] {
        bool closed {end_begun.Close()};
        destroyer_ready.store(true);

        try {
            FO_VERIFY_AND_THROW(closed, "Test gate is already taken");
            end_begun.WaitForSomebody();

            ScopedSyncContext destroyer_ctx {};
            destroyer_ctx.GetContext().SyncEntities(vector<ptr<ServerEntity>> {loc, map});
            server->MapMngr.DestroyMap(map);
        }
        catch (const std::exception&) {
            destroyer_failed.store(true);
        }
    }};
    auto join_destroyer {scope_exit([&destroyer]() noexcept { destroyer.join(); })};
    bool load_open {false};
    auto open_load {scope_exit([&]() noexcept {
        if (!load_open) {
            load_ended.Open();
        }
    })};

    while (!destroyer_ready.load()) {
        std::this_thread::yield();
    }

    {
        EventReaction preload {server, &server->OnCritterPreLoad, [&] { end_begun.Pass(); }};
        EventReaction map_finish {server, &server->OnMapFinish, [&] {
                                      end_begun.Open();
                                      load_ended.Pass();
                                  }};

        CoverOnly(server, {map});
        CHECK_THROWS_WITH(server->LoadCritter(cr_id, false, map), Catch::Matchers::ContainsSubstring("Preload destroyed the target map"));
        CHECK(preload.IsDone());
        CHECK(map_finish.IsDone());
        CHECK(map->IsDestroying());
        CHECK_FALSE(map->IsDestroyed());
        CHECK_FALSE(map->HasCritters());
        CHECK_FALSE(server->EntityMngr.GetCritter(cr_id));

        CoverOnly(server, {});
        load_open = true;
        load_ended.Open();

        while (!map->IsDestroyed() && !destroyer_failed.load()) {
            std::this_thread::yield();
        }
    }

    CHECK_FALSE(destroyer_failed.load());
    CHECK(server->DbStorage.Valid(get_func("Critters"), cr_id));
}

// The items leave the critter one after another, so a lock that cannot be taken is found before the first of them has left
TEST_CASE("UnloadThatCannotLockAnItemChangesNothing", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER;

    bool is_inner {GENERATE(false, true)};
    CAPTURE(is_inner);

    hstring item_pid {get_func("TestItem")};
    auto loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    auto cr {CreateTestCritter(server, map, mpos {20, 20}).hold_ref()};
    auto first_item {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), false).hold_ref()};
    auto container {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), false).hold_ref()};
    auto inner_item {container->AddItemToContainer(server->ItemMngr.CreateItem(item_pid, nullptr)).hold_ref()};
    ptr<EntityLock> item_lock {is_inner ? inner_item->GetEntityLock() : container->GetEntityLock()};
    std::atomic_bool item_taken {false};
    std::atomic_bool unload_ended {false};

    CoverOnly(server, {cr, map});

    // Past the rules: the lock of an item belongs to whoever holds the critter
    std::thread foreign {[&] {
        item_taken.store(item_lock->TryAcquire());

        while (!unload_ended.load()) {
            std::this_thread::yield();
        }

        if (item_taken.load()) {
            item_lock->Release();
        }
    }};

    while (!item_taken.load()) {
        std::this_thread::yield();
    }

    CHECK_THROWS_AS(server->UnloadCritter(cr), EntitySyncException);
    unload_ended.store(true);
    foreign.join();

    CHECK_FALSE(cr->IsDestroying());
    CHECK(map->GetCritter(cr->GetId()) == cr);
    CHECK(cr->GetInvItem(first_item->GetId()) == first_item);
    CHECK(cr->GetInvItem(container->GetId()) == container);
    CHECK(container->GetInnerItem(inner_item->GetId()) == inner_item);

    CHECK_NOTHROW(server->UnloadCritter(cr));
    CHECK(cr->IsDestroyed());
    CHECK(first_item->IsDestroyed());
    CHECK(container->IsDestroyed());
    CHECK(inner_item->IsDestroyed());
}

// An item may come to the critter while the handlers of its unload run. The critter goes in any case then, so the unload waits
// for the lock of the item, which another thread holds only in passing
TEST_CASE("UnloadWaitsForTheLockOfAnItemThatCameDuringIt", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER;

    hstring item_pid {get_func("TestItem")};
    auto loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    auto cr {CreateTestCritter(server, map, mpos {20, 20}).hold_ref()};
    auto container {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), false).hold_ref()};
    auto item {server->ItemMngr.CreateItemOnHex(map, mpos {30, 30}, mdir {}, item_pid, nullptr).hold_ref()};
    ptr<EntityLock> item_lock {item->GetEntityLock()};
    ReportWatch contentions {"covered entity lock is contended"};
    std::atomic_bool has_come {false};
    std::atomic_bool item_taken {false};
    std::atomic_bool has_waited {false};
    std::atomic_bool unload_ended {false};

    EventReaction reaction {server, &server->OnCritterUnload, [&] {
                                {
                                    ScopedSyncContext handler_ctx {};
                                    handler_ctx.GetContext().SyncEntities(vector<ptr<ServerEntity>> {cr, map});
                                    server->ItemMngr.MoveItem(item, container);
                                }

                                has_come.store(true);

                                while (!item_taken.load()) {
                                    std::this_thread::yield();
                                }
                            }};

    CoverOnly(server, {cr, map});

    // Past the rules: the lock of an item belongs to whoever holds the critter
    std::thread foreign {[&] {
        while (!has_come.load() && !unload_ended.load()) {
            std::this_thread::yield();
        }
        while (!item_lock->TryAcquire()) {
            std::this_thread::yield();
        }

        item_taken.store(true);

        while (!has_waited.load() && !unload_ended.load()) {
            has_waited.store(contentions.TakeCount() != 0);
        }

        item_lock->Release();
    }};
    auto join_foreign {scope_exit([&]() noexcept {
        unload_ended.store(true);
        foreign.join();
    })};

    CHECK_NOTHROW(server->UnloadCritter(cr));
    CHECK(has_waited.load());
    CHECK(reaction.IsDone());
    CHECK(cr->IsDestroyed());
    CHECK(container->IsDestroyed());
    CHECK(item->IsDestroyed());
}

// Behind its mark a critter goes in any case. A lock that it did not get is reported, and its end goes on
TEST_CASE("CritterEndsEvenWhenItsLockIsBusy", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER_ONLY;

    bool is_unload {GENERATE(false, true)};
    CAPTURE(is_unload);

    auto loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    auto cr {CreateTestCritter(server, map, mpos {20, 20}).hold_ref()};
    auto rider {CreateTestCritter(server, map, mpos {24, 20}).hold_ref()};
    Server_Critter_AttachToCritter(rider, cr);

    ptr<EntityLock> cr_lock {cr->GetEntityLock()};
    auto deadline {std::chrono::steady_clock::now() + std::chrono::seconds {30}};
    std::atomic_bool has_begun {false};
    std::atomic_bool is_busy {false};
    std::atomic_bool has_failed {false};
    std::atomic_bool has_ended {false};

    EventReaction reaction {server, GetEndEvent(server, is_unload), [&] {
                                has_begun.store(true);

                                while (!is_busy.load()) {
                                    std::this_thread::yield();
                                }
                            }};

    CoverOnly(server, {cr, map});

    // Past the rules: nobody keeps the state of a lock longer than a few steps take
    std::thread foreign {[&] {
        while (!has_begun.load() && !has_ended.load()) {
            std::this_thread::yield();
        }

        cr_lock->LockStateMutex();
        is_busy.store(true);

        while (!has_failed.load() && !has_ended.load() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::yield();
        }

        cr_lock->UnlockStateMutex();
        is_busy.store(false);
    }};
    auto join_foreign {scope_exit([&]() noexcept {
        has_ended.store(true);
        foreign.join();
    })};

    // The next step finds the lock free again, because the report of the failure waits for that
    auto prev_callback {exceptions::get_callback()};
    auto restore_callback {scope_exit([&]() noexcept { exceptions::set_callback(std::move(prev_callback)); })};
    exceptions::set_callback([&](string_view message, const stack_trace::catched_data&, bool) {
        if (message.find("covered entity lock is contended") != string_view::npos) {
            has_failed.store(true);

            while (is_busy.load()) {
                std::this_thread::yield();
            }
        }
    });

    if (is_unload) {
        CHECK_NOTHROW(server->UnloadCritter(cr));
    }
    else {
        CHECK_NOTHROW(server->CrMngr.DestroyCritter(cr));
    }

    CHECK(reaction.IsDone());
    CHECK(has_failed.load());
    CHECK(cr->IsDestroyed());
    CHECK_FALSE(static_cast<bool>(cr->GetParentRaw()));

    CoverOnly(server, {map});
    CHECK(map->GetCritters().size() == 1);
    CHECK_FALSE(rider->GetIsAttached());
}

// A handler of a script runs in a context of its own, so it can take the critter where the locks around it do not reach
TEST_CASE("CritterEndsOnTheMapWhereItsHandlerHasLeftIt", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER_ONLY;

    bool is_unload {GENERATE(false, true)};
    CAPTURE(is_unload);

    auto loc {CreateTestLocation(server, 1)};
    auto other_loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    ptr<Map> other_map {other_loc->GetMaps().front()};
    ptr<Critter> cr {CreateTestCritter(server, map, mpos {20, 20})};
    auto cr_holder {cr.hold_ref()};

    auto move_away {[&] {
        ScopedSyncContext handler_ctx {};
        handler_ctx.GetContext().SyncEntities(vector<ptr<ServerEntity>> {cr, map, other_map, other_loc});
        server->MapMngr.TransferToMap(cr, other_map, mpos {30, 30}, mdir {}, std::nullopt);
    }};
    EventReaction reaction {server, GetEndEvent(server, is_unload), move_away};

    CoverOnly(server, {cr, map});
    REQUIRE_FALSE(IsEntityAccessValid(other_map, false));

    if (is_unload) {
        CHECK_NOTHROW(server->UnloadCritter(cr));
    }
    else {
        CHECK_NOTHROW(server->CrMngr.DestroyCritter(cr));
    }

    CHECK(reaction.IsDone());
    CHECK(cr->IsDestroyed());
    CHECK_FALSE(static_cast<bool>(cr->GetParentRaw()));

    CoverOnly(server, {map, other_map});
    CHECK_FALSE(map->HasCritters());
    CHECK_FALSE(other_map->HasCritters());
}

TEST_CASE("ItemEndsInAHolderThatItsHandlerHasMovedAway", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER;

    bool in_container {GENERATE(false, true)};
    CAPTURE(in_container);

    hstring item_pid {get_func("TestItem")};
    auto loc {CreateTestLocation(server, 1)};
    auto other_loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    ptr<Map> other_map {other_loc->GetMaps().front()};
    ptr<Critter> cr {CreateTestCritter(server, map, mpos {20, 20})};
    ptr<Item> container {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), true)};
    ptr<Item> item {in_container ? container->AddItemToContainer(server->ItemMngr.CreateItem(item_pid, nullptr)) : server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), true)};
    auto item_holder {item.hold_ref()};

    EventReaction reaction {server, &server->OnItemFinish, [&] {
                                ScopedSyncContext handler_ctx {};
                                handler_ctx.GetContext().SyncEntities(vector<ptr<ServerEntity>> {cr, map, other_map, other_loc});
                                server->MapMngr.TransferToMap(cr, other_map, mpos {30, 30}, mdir {}, std::nullopt);
                            }};

    // The map alone covers the critter with everything that it carries
    CoverOnly(server, {map});
    CHECK_NOTHROW(server->ItemMngr.DestroyItem(item));

    CHECK(reaction.IsDone());
    CHECK(item->IsDestroyed());
    CHECK(item->GetOwnership() == ItemOwnership::Nowhere);

    CoverOnly(server, {cr});
    CHECK(cr->GetMapId() == other_map->GetId());
    CHECK(cr->GetInvItems() == vector<ptr<Item>> {container});
    CHECK_FALSE(container->HasInnerItems());
}

// The item ends with its destroyer all the same, and the critter comes back without it
TEST_CASE("ItemEndsWhenItsHandlerUnloadsTheCritter", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    bool in_container {GENERATE(false, true)};
    CAPTURE(in_container);

    hstring item_pid {get_func("TestItem")};
    auto cr {server->CreateCritter(get_func("TestCritter"), true).hold_ref()};
    ident_t cr_id {cr->GetId()};
    server->EntityMngr.MakePersistent(cr, true, true);
    ptr<Item> kept_item {Server_Critter_AddItem(cr, item_pid)};
    ident_t kept_item_id {kept_item->GetId()};
    auto item {(in_container ? Server_Item_AddItem(kept_item, item_pid) : Server_Critter_AddItem(cr, item_pid)).hold_ref()};
    ident_t item_id {item->GetId()};
    server->DbStorage.WaitCommitChanges();
    REQUIRE(server->DbStorage.Valid(get_func("Items"), item_id));

    {
        EventReaction reaction {server, &server->OnItemFinish, [&] { server->UnloadCritter(cr); }};
        CHECK_NOTHROW(server->ItemMngr.DestroyItem(item));
        CHECK(reaction.IsDone());
    }

    CHECK(cr->IsDestroyed());
    CHECK(item->IsDestroyed());
    server->DbStorage.WaitCommitChanges();
    CHECK_FALSE(server->DbStorage.Valid(get_func("Items"), item_id));
    CHECK(server->DbStorage.Valid(get_func("Items"), kept_item_id));

    auto loaded_cr {server->LoadCritter(cr_id, true)};
    REQUIRE(loaded_cr->GetInvItems().size() == 1);
    CHECK(loaded_cr->GetInvItems().front()->GetId() == kept_item_id);
    CHECK_FALSE(loaded_cr->GetInvItems().front()->HasInnerItems());
}

// The end waits in its first event, and the load that brought the critter fails meanwhile
TEST_CASE("FailedLoadLeavesACritterToItsDestroyer", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER;

    ident_t cr_id {};

    {
        auto cr {server->CreateCritter(get_func("TestCritter"), false)};
        cr_id = cr->GetId();
        server->EntityMngr.MakePersistent(cr, true, true);
        server->UnloadCritter(cr);
        server->DbStorage.WaitCommitChanges();
    }

    ThreadGate end_begun {server->CreateCritter(get_func("TestCritter"), false)};
    ThreadGate load_failed {server->CreateCritter(get_func("TestCritter"), false)};
    refcount_nptr<Critter> cr {};
    std::atomic_bool ender_ready {false};
    std::atomic_bool end_failed {false};
    EventWatch end {&server->OnCritterFinish, [&] {
                        end_begun.Open();
                        load_failed.Pass();
                    }};
    int32_t loads {};

    Entity::EventCallbackData pre_load {};
    pre_load.SubscriptionPtr = reinterpret_cast<uintptr_t>(&loads);
    pre_load.HasExplicitResult = true;
    pre_load.Callback = [&](FuncCallData&) {
        loads++;
        cr = server->EntityMngr.GetCritter(cr_id);
        end_begun.Pass();
        return Entity::EventResult::StopChain;
    };

    server->OnCritterPreLoad.Subscribe(std::move(pre_load));
    auto unsubscribe {scope_exit([&]() noexcept { server->OnCritterPreLoad.Unsubscribe(reinterpret_cast<uintptr_t>(&loads)); })};

    CoverOnly(server, {});
    REQUIRE(load_failed.Close());

    {
        std::thread ender {[&] {
            bool closed {end_begun.Close()};
            ender_ready.store(true);

            try {
                FO_VERIFY_AND_THROW(closed, "Test gate is already taken");
                end_begun.WaitForSomebody();

                ScopedSyncContext ender_ctx {};
                ender_ctx.GetContext().SyncEntity(cr);
                server->CrMngr.DestroyCritter(require_refcount_ptr(cr));
            }
            catch (const std::exception&) {
                end_failed.store(true);

                // The load waits for this gate, and no event has opened it
                if (closed && end.GetCalls() == 0) {
                    end_begun.Open();
                }
            }
        }};
        auto finish {scope_exit([&]() noexcept {
            safe_call([&] { CoverOnly(server, {}); });
            load_failed.Open();
            ender.join();
        })};

        while (!ender_ready.load()) {
            std::this_thread::yield();
        }

        CHECK_THROWS_AS(server->LoadCritter(cr_id, false), GenericException);
        REQUIRE(static_cast<bool>(cr));
        CHECK(cr->IsDestroying());
        CHECK_FALSE(cr->IsDestroyed());
    }

    CHECK_FALSE(end_failed.load());
    CHECK(loads == 1);
    CHECK(end.GetCalls() == 1);
    CHECK(cr->IsDestroyed());
    CHECK_FALSE(server->EntityMngr.GetCritter(cr_id));
    server->DbStorage.WaitCommitChanges();
    CHECK_FALSE(server->DbStorage.Valid(get_func("Critters"), cr_id));
}

// Another thread begins to destroy an item of the critter while the load waits, and then the load fails
TEST_CASE("FailedLoadForgetsAnItemThatIsEnding", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER;

    hstring item_pid {get_func("TestItem")};
    ident_t cr_id {};
    ident_t item_id {};
    ident_t kept_item_id {};

    {
        auto cr {server->CreateCritter(get_func("TestCritter"), false)};
        cr_id = cr->GetId();
        item_id = server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), true)->GetId();
        kept_item_id = server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), true)->GetId();
        server->EntityMngr.MakePersistent(cr, true, true);
        server->UnloadCritter(cr);
        server->DbStorage.WaitCommitChanges();
    }

    ThreadGate end_begun {server->CreateCritter(get_func("TestCritter"), false)};
    ThreadGate load_failed {server->CreateCritter(get_func("TestCritter"), false)};
    refcount_nptr<Critter> cr {};
    refcount_nptr<Item> item {};
    std::atomic_bool ender_ready {false};
    std::atomic_bool end_failed {false};
    EventWatch end {&server->OnItemFinish, [&] {
                        end_begun.Open();
                        load_failed.Pass();
                    }};
    int32_t loads {};

    Entity::EventCallbackData pre_load {};
    pre_load.SubscriptionPtr = reinterpret_cast<uintptr_t>(&loads);
    pre_load.HasExplicitResult = true;
    pre_load.Callback = [&](FuncCallData&) {
        // Only the first load fails
        if (loads++ != 0) {
            return Entity::EventResult::ContinueChain;
        }

        cr = server->EntityMngr.GetCritter(cr_id);
        item = server->EntityMngr.GetItem(item_id);
        end_begun.Pass();
        return Entity::EventResult::StopChain;
    };

    server->OnCritterPreLoad.Subscribe(std::move(pre_load));
    auto unsubscribe {scope_exit([&]() noexcept { server->OnCritterPreLoad.Unsubscribe(reinterpret_cast<uintptr_t>(&loads)); })};

    CoverOnly(server, {});
    REQUIRE(load_failed.Close());

    {
        std::thread ender {[&] {
            bool closed {end_begun.Close()};
            ender_ready.store(true);

            try {
                FO_VERIFY_AND_THROW(closed, "Test gate is already taken");
                end_begun.WaitForSomebody();

                ScopedSyncContext ender_ctx {};
                ender_ctx.GetContext().SyncEntity(cr);
                server->ItemMngr.DestroyItem(require_refcount_ptr(item));
            }
            catch (const std::exception&) {
                end_failed.store(true);

                // The load waits for this gate, and no event has opened it
                if (closed && end.GetCalls() == 0) {
                    end_begun.Open();
                }
            }
        }};
        auto finish {scope_exit([&]() noexcept {
            safe_call([&] { CoverOnly(server, {}); });
            load_failed.Open();
            ender.join();
        })};

        while (!ender_ready.load()) {
            std::this_thread::yield();
        }

        CHECK_THROWS_AS(server->LoadCritter(cr_id, false), GenericException);
        REQUIRE(static_cast<bool>(cr));
        REQUIRE(static_cast<bool>(item));
        CHECK(cr->IsDestroyed());
        CHECK(item->IsDestroying());
        CHECK_FALSE(item->IsDestroyed());
        CHECK(item->GetOwnership() == ItemOwnership::Nowhere);
    }

    CHECK_FALSE(end_failed.load());
    CHECK(end.GetCalls() == 1);
    CHECK(item->IsDestroyed());
    server->DbStorage.WaitCommitChanges();
    CHECK_FALSE(server->DbStorage.Valid(get_func("Items"), item_id));

    auto loaded_cr {server->LoadCritter(cr_id, false)};
    CHECK(loads == 2);
    REQUIRE(loaded_cr->GetInvItems().size() == 1);
    CHECK(loaded_cr->GetInvItems().front()->GetId() == kept_item_id);
}

// A handler of the load finds the critter, but until the load is over it can still refuse the critter and unload it
TEST_CASE("PlayerDoesNotSwitchToACritterThatIsStillBeingLoaded", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    ident_t cr_id {};

    {
        auto cr {server->CreateCritter(get_func("TestCritter"), true)};
        cr_id = cr->GetId();
        server->EntityMngr.MakePersistent(cr, true, true);
        server->UnloadCritter(cr);
        server->DbStorage.WaitCommitChanges();
    }

    auto player {CreateTestPlayer(server, ident_t {1000001})};
    string refusal {};
    int32_t loads {};

    Entity::EventCallbackData pre_load {};
    pre_load.SubscriptionPtr = reinterpret_cast<uintptr_t>(&loads);
    pre_load.HasExplicitResult = true;
    pre_load.Callback = [&](FuncCallData&) {
        loads++;

        try {
            server->SwitchPlayerCritter(player, require_refcount_ptr(server->EntityMngr.GetCritter(cr_id)));
        }
        catch (const BaseEngineException& ex) {
            refusal = ex.what();
        }

        return Entity::EventResult::StopChain;
    };

    {
        server->OnCritterPreLoad.Subscribe(std::move(pre_load));
        auto unsubscribe {scope_exit([&]() noexcept { server->OnCritterPreLoad.Unsubscribe(reinterpret_cast<uintptr_t>(&loads)); })};

        CHECK_THROWS_AS(server->LoadCritter(cr_id, true), GenericException);
    }

    INFO(refusal);
    CHECK(loads == 1);
    CHECK(refusal.find("Critter is still being loaded") != string::npos);
    CHECK_FALSE(static_cast<bool>(player->GetControlledCritter()));
    CHECK_FALSE(server->EntityMngr.GetCritter(cr_id));

    auto loaded_cr {server->LoadCritter(cr_id, true)};
    CHECK_NOTHROW(server->SwitchPlayerCritter(player, loaded_cr));
    CHECK(player->GetControlledCritter() == loaded_cr);
    CHECK_NOTHROW(server->SwitchPlayerCritter(player, nullptr));
}

// The unload waits in a leave event, and another thread begins to destroy an item of the critter meanwhile
TEST_CASE("ItemThatEndsDuringAnUnloadDoesNotComeBack", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER;

    hstring item_pid {get_func("TestItem")};
    auto cr {server->CreateCritter(get_func("TestCritter"), false).hold_ref()};
    ident_t cr_id {cr->GetId()};
    auto item {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), true).hold_ref()};
    ident_t kept_item_id {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), true)->GetId()};
    server->EntityMngr.MakePersistent(cr, true, true);
    server->DbStorage.WaitCommitChanges();

    ThreadGate end_begun {server->CreateCritter(get_func("TestCritter"), false)};
    ThreadGate unload_ended {server->CreateCritter(get_func("TestCritter"), false)};
    std::atomic_bool ender_ready {false};
    std::atomic_bool end_failed {false};
    EventWatch leave {&server->OnOffMapCritterOut, [&] { end_begun.Pass(); }};
    EventWatch end {&server->OnItemFinish, [&] {
                        end_begun.Open();
                        unload_ended.Pass();
                    }};

    CoverOnly(server, {});
    REQUIRE(unload_ended.Close());

    {
        std::thread ender {[&] {
            bool closed {end_begun.Close()};
            ender_ready.store(true);

            try {
                FO_VERIFY_AND_THROW(closed, "Test gate is already taken");
                end_begun.WaitForSomebody();

                ScopedSyncContext ender_ctx {};
                ender_ctx.GetContext().SyncEntity(cr);
                server->ItemMngr.DestroyItem(item);
            }
            catch (const std::exception&) {
                end_failed.store(true);

                // The unload waits for this gate, and no event has opened it
                if (closed && end.GetCalls() == 0) {
                    end_begun.Open();
                }
            }
        }};
        auto finish {scope_exit([&]() noexcept {
            safe_call([&] { CoverOnly(server, {}); });
            unload_ended.Open();
            ender.join();
        })};

        while (!ender_ready.load()) {
            std::this_thread::yield();
        }

        CoverOnly(server, {cr});
        CHECK_NOTHROW(server->UnloadCritter(cr));
        CHECK(cr->IsDestroyed());
        CHECK(item->IsDestroying());
        CHECK_FALSE(item->IsDestroyed());
        CHECK(item->GetOwnership() == ItemOwnership::Nowhere);
    }

    CHECK_FALSE(end_failed.load());
    CHECK(leave.GetCalls() == 1);
    CHECK(end.GetCalls() == 1);
    CHECK(item->IsDestroyed());
    server->DbStorage.WaitCommitChanges();
    CHECK_FALSE(server->DbStorage.Valid(get_func("Items"), item->GetId()));

    auto loaded_cr {server->LoadCritter(cr_id, false)};
    REQUIRE(loaded_cr->GetInvItems().size() == 1);
    CHECK(loaded_cr->GetInvItems().front()->GetId() == kept_item_id);
}

TEST_CASE("AttachmentOffMapEndsOnlyWithTheLocksOfAllItsCritters", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER;

    bool is_unload {GENERATE(false, true)};
    bool is_rider {GENERATE(false, true)};
    CAPTURE(is_unload, is_rider);

    ptr<Critter> master {server->CreateCritter(get_func("TestCritter"), false)};
    ptr<Critter> rider {server->CreateCritter(get_func("TestCritter"), false)};
    Server_Critter_AttachToCritter(rider, master);
    REQUIRE(rider->GetIsAttached());

    ptr<Critter> target {is_rider ? rider : master};
    ptr<Critter> other {is_rider ? master : rider};
    auto target_holder {target.hold_ref()};
    EventWatch finish {GetEndEvent(server, is_unload)};

    auto end {[&] {
        if (is_unload) {
            server->UnloadCritter(target);
        }
        else {
            server->CrMngr.DestroyCritter(target);
        }
    }};

    CoverOnly(server, {target});
    REQUIRE_FALSE(IsEntityAccessValid(other, false));
    CHECK_THROWS_AS(end(), BaseEngineException);
    CHECK(finish.GetCalls() == 0);
    CHECK_FALSE(target->IsDestroying());
    CHECK(rider->GetIsAttached());
    CHECK(master->HasAttachedCritters());

    CoverOnly(server, {target, other});
    CHECK_NOTHROW(end());
    CHECK(finish.GetCalls() == 1);
    CHECK(target->IsDestroyed());
    CHECK_FALSE(other->IsDestroying());
    CHECK_FALSE(rider->GetIsAttached());
    CHECK_FALSE(master->HasAttachedCritters());
}

TEST_CASE("OffMapGroupWithAnUncoveredMemberRefusesBeforeAnyChange", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER;

    bool from_map {GENERATE(false, true)};
    CAPTURE(from_map);

    auto loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    ptr<Critter> cr {from_map ? CreateTestCritter(server, map, mpos {20, 20}) : server->CreateCritter(get_func("TestCritter"), false)};
    ptr<Critter> rider {from_map ? CreateTestCritter(server, map, mpos {24, 20}) : server->CreateCritter(get_func("TestCritter"), false)};
    ptr<Critter> group_cr {server->CreateCritter(get_func("TestCritter"), false)};
    ptr<Critter> member {server->CreateCritter(get_func("TestCritter"), false)};
    server->MapMngr.RegroupOffMap(member, group_cr->GetId());

    if (from_map) {
        Server_Critter_AttachToCritter(rider, cr);
    }

    auto get_group_size {[](ptr<Critter> from) -> size_t { return from->GetRawOffMapGroup() ? from->GetRawOffMapGroup()->GetMembers().size() : 0; }};
    REQUIRE(get_group_size(group_cr) == 2);

    EventWatch leave_map {&server->OnMapCritterOut};
    EventWatch leave_group {&server->OnOffMapCritterOut};
    size_t old_group_size {get_group_size(cr)};

    CoverOnly(server, {map, cr, rider, group_cr});
    REQUIRE_FALSE(IsEntityAccessValid(member, false));
    CHECK_THROWS_AS(Server_Critter_TransferToOffMapGroup(cr, group_cr), BaseEngineException);
    CHECK(leave_map.GetCalls() + leave_group.GetCalls() == 0);
    CHECK(cr->GetMapId() == (from_map ? map->GetId() : ident_t {}));
    CHECK(rider->GetIsAttached() == from_map);
    CHECK(get_group_size(cr) == old_group_size);
    CHECK(get_group_size(group_cr) == 2);

    CoverOnly(server, {map, cr, rider, group_cr, member});
    CHECK_NOTHROW(Server_Critter_TransferToOffMapGroup(cr, group_cr));
    CHECK_FALSE(cr->GetMapId());
    CHECK(rider->GetIsAttached() == from_map);
    CHECK(cr->GetRawOffMapGroup() == group_cr->GetRawOffMapGroup());
    CHECK(get_group_size(group_cr) == (from_map ? 4 : 3));
}

TEST_CASE("RiderThatIsEndingDoesNotTravelWithItsMaster", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER_ONLY;

    auto loc {CreateTestLocation(server, 1)};
    auto other_loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    ptr<Map> other_map {other_loc->GetMaps().front()};
    ptr<Critter> master {CreateTestCritter(server, map, mpos {20, 20})};
    ptr<Critter> rider {CreateTestCritter(server, map, mpos {24, 20})};
    auto rider_holder {rider.hold_ref()};
    Server_Critter_AttachToCritter(rider, master);

    EventWatch arrivals {&server->OnMapCritterIn};
    EventReaction reaction {server, &server->OnCritterFinish, [&] {
                                ScopedSyncContext handler_ctx {};
                                handler_ctx.GetContext().SyncEntities(vector<ptr<ServerEntity>> {master, rider, map, other_map, other_loc});
                                server->MapMngr.TransferToMap(master, other_map, mpos {30, 30}, mdir {}, std::nullopt);
                            }};

    CoverOnly(server, {map});
    CHECK_NOTHROW(server->CrMngr.DestroyCritter(rider));

    CHECK(reaction.IsDone());
    CHECK(rider->IsDestroyed());
    CHECK(arrivals.GetCalls() == 1);

    CoverOnly(server, {map, other_map});
    CHECK_FALSE(map->HasCritters());
    CHECK(other_map->GetCritters().size() == 1);
    CHECK(master->GetMapId() == other_map->GetId());
    CHECK_FALSE(master->HasAttachedCritters());
}

TEST_CASE("TransferEndsQuietlyWhenAnotherThreadHasEndedTheCritter", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER;

    bool is_unload {GENERATE(false, true)};
    CAPTURE(is_unload);

    auto loc {CreateTestLocation(server, 1)};
    auto other_loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    ptr<Map> other_map {other_loc->GetMaps().front()};
    ptr<Critter> cr {CreateTestCritter(server, map, mpos {20, 20})};
    auto cr_holder {cr.hold_ref()};
    ThreadGate gate {server->CreateCritter(get_func("TestCritter"), false)};

    std::thread::id main_thread {std::this_thread::get_id()};
    std::atomic_bool transfer_failed {false};
    EventWatch arrivals {&server->OnMapCritterIn};
    EventWatch leave {&server->OnMapCritterOut, [&] {
                          if (std::this_thread::get_id() != main_thread) {
                              gate.Pass();
                          }
                      }};

    CoverOnly(server, {});
    REQUIRE(gate.Close());

    {
        std::thread mover {[&] {
            try {
                ScopedSyncContext mover_ctx {};
                mover_ctx.GetContext().SyncEntities(vector<ptr<ServerEntity>> {cr, map, other_map, other_loc});
                server->MapMngr.TransferToMap(cr, other_map, mpos {30, 30}, mdir {}, std::nullopt);
            }
            catch (const std::exception&) {
                transfer_failed.store(true);
            }
        }};
        auto finish {scope_exit([&]() noexcept {
            safe_call([&] { CoverOnly(server, {}); });
            gate.Open();
            mover.join();
        })};

        gate.WaitForSomebody();
        CoverOnly(server, {cr, map});

        if (is_unload) {
            CHECK_NOTHROW(server->UnloadCritter(cr));
        }
        else {
            CHECK_NOTHROW(server->CrMngr.DestroyCritter(cr));
        }

        CHECK(cr->IsDestroyed());
    }

    CHECK_FALSE(transfer_failed.load());
    CHECK(arrivals.GetCalls() == 0);

    CoverOnly(server, {map, other_map});
    CHECK_FALSE(map->HasCritters());
    CHECK_FALSE(other_map->HasCritters());
}

// The end waits in its first event, the transfer begins and waits in its leave event, and the end waits again in the leave
// event that it fires itself. The transfer goes on first and must not take the critter away
TEST_CASE("TransferGivesWayToAnEndThatIsUnderWay", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER;

    bool is_unload {GENERATE(false, true)};
    CAPTURE(is_unload);

    auto loc {CreateTestLocation(server, 1)};
    auto other_loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    ptr<Map> other_map {other_loc->GetMaps().front()};
    ptr<Critter> cr {CreateTestCritter(server, map, mpos {20, 20})};
    auto cr_holder {cr.hold_ref()};
    ThreadGate transfer_begun {server->CreateCritter(get_func("TestCritter"), false)};
    ThreadGate end_resumed {server->CreateCritter(get_func("TestCritter"), false)};
    ThreadGate transfer_ended {server->CreateCritter(get_func("TestCritter"), false)};

    std::thread::id main_thread {std::this_thread::get_id()};
    std::atomic_bool mover_ready {false};
    std::atomic_bool transfer_failed {false};
    EventWatch arrivals {&server->OnMapCritterIn};
    EventWatch end_begins {GetEndEvent(server, is_unload), [&] { transfer_begun.Pass(); }};
    EventWatch leave {&server->OnMapCritterOut, [&] {
                          if (std::this_thread::get_id() == main_thread) {
                              end_resumed.Open();
                              transfer_ended.Pass();
                          }
                          else {
                              transfer_begun.Open();
                              end_resumed.Pass();
                          }
                      }};

    CoverOnly(server, {});
    REQUIRE(end_resumed.Close());

    std::thread mover {[&] {
        bool closed {transfer_begun.Close() && transfer_ended.Close()};
        mover_ready.store(true);

        try {
            FO_VERIFY_AND_THROW(closed, "Test gates are already taken");
            transfer_begun.WaitForSomebody();

            ScopedSyncContext mover_ctx {};
            mover_ctx.GetContext().SyncEntities(vector<ptr<ServerEntity>> {cr, map, other_map, other_loc});
            server->MapMngr.TransferToMap(cr, other_map, mpos {30, 30}, mdir {}, std::nullopt);
        }
        catch (const std::exception&) {
            transfer_failed.store(true);
        }

        transfer_ended.Open();
    }};
    auto finish {scope_exit([&]() noexcept { mover.join(); })};

    while (!mover_ready.load()) {
        std::this_thread::yield();
    }

    CoverOnly(server, {cr, map});

    if (is_unload) {
        CHECK_NOTHROW(server->UnloadCritter(cr));
    }
    else {
        CHECK_NOTHROW(server->CrMngr.DestroyCritter(cr));
    }

    CHECK(cr->IsDestroyed());
    CHECK(leave.GetCalls() == 2);
    CHECK(arrivals.GetCalls() == 0);
    CHECK_FALSE(transfer_failed.load());

    CoverOnly(server, {map, other_map});
    CHECK_FALSE(map->HasCritters());
    CHECK_FALSE(other_map->HasCritters());
}

// A map that ends lets the critters of players go, also one that another thread is just transferring
TEST_CASE("MapEndTakesAPlayerCritterOutOfATransferThatWaits", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER;

    bool whole_location {GENERATE(false, true)};
    CAPTURE(whole_location);

    auto loc {CreateTestLocation(server, 1)};
    auto other_loc {CreateTestLocation(server, 1)};
    auto loc_holder {loc.hold_ref()};
    ptr<Map> map {loc->GetMaps().front()};
    auto map_holder {map.hold_ref()};
    ptr<Map> other_map {other_loc->GetMaps().front()};
    ptr<Critter> cr {server->CreateCritter(get_func("TestCritter"), true)};
    server->MapMngr.TransferToMap(cr, map, mpos {20, 20}, mdir {}, std::nullopt);
    ThreadGate transfer_begun {server->CreateCritter(get_func("TestCritter"), false)};
    ThreadGate map_ended {server->CreateCritter(get_func("TestCritter"), false)};

    std::thread::id main_thread {std::this_thread::get_id()};
    std::atomic_bool mover_ready {false};
    std::atomic_bool transfer_failed {false};
    EventWatch arrivals {&server->OnMapCritterIn};
    EventWatch end_begins {&server->OnMapFinish, [&] { transfer_begun.Pass(); }};
    EventWatch leave {&server->OnMapCritterOut, [&] {
                          if (std::this_thread::get_id() != main_thread) {
                              transfer_begun.Open();
                              map_ended.Pass();
                          }
                      }};

    CoverOnly(server, {});
    REQUIRE(map_ended.Close());

    {
        std::thread mover {[&] {
            bool closed {transfer_begun.Close()};
            mover_ready.store(true);

            try {
                FO_VERIFY_AND_THROW(closed, "Test gate is already taken");
                transfer_begun.WaitForSomebody();

                ScopedSyncContext mover_ctx {};
                mover_ctx.GetContext().SyncEntities(vector<ptr<ServerEntity>> {cr, map, other_map, other_loc});
                server->MapMngr.TransferToMap(cr, other_map, mpos {30, 30}, mdir {}, std::nullopt);
            }
            catch (const std::exception&) {
                transfer_failed.store(true);
            }
        }};
        auto finish {scope_exit([&]() noexcept {
            safe_call([&] { CoverOnly(server, {}); });
            map_ended.Open();
            mover.join();
        })};

        while (!mover_ready.load()) {
            std::this_thread::yield();
        }

        CoverOnly(server, {loc});

        if (whole_location) {
            CHECK_NOTHROW(server->MapMngr.DestroyLocation(loc));
        }
        else {
            CHECK_NOTHROW(server->MapMngr.DestroyMap(map));
        }

        CHECK(map->IsDestroyed());
        CHECK(loc->IsDestroyed() == whole_location);
    }

    CHECK_FALSE(transfer_failed.load());
    CHECK(arrivals.GetCalls() == 0);

    CoverOnly(server, {cr, other_map});
    CHECK_FALSE(cr->IsDestroying());
    CHECK_FALSE(cr->GetMapId());
    CHECK(static_cast<bool>(cr->GetRawOffMapGroup()));
    CHECK_FALSE(cr->IsMapTransfersLocked());
    CHECK_FALSE(other_map->HasCritters());
}

TEST_CASE("MapRegenerationGivesUpWhenContentKeepsComing", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    hstring item_pid {get_func("TestItem")};
    auto loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    (void)server->ItemMngr.CreateItemOnHex(map, mpos {20, 20}, mdir {}, item_pid, nullptr);

    {
        EventWatch refill {&server->OnItemFinish, [&] { (void)server->ItemMngr.CreateItemOnHex(map, mpos {24, 20}, mdir {}, item_pid, nullptr); }};

        CHECK_THROWS_AS(Server_Map_Regenerate(map), MapManagerException);
        CHECK(refill.GetCalls() >= 2);
    }

    CHECK_FALSE(map->IsDestroying());
    CHECK_NOTHROW(Server_Map_Regenerate(map));
    CHECK_FALSE(map->HasItems());
}

// The regeneration waits in a finish event of the content, and another thread begins to destroy the map meanwhile
TEST_CASE("MapRegenerationStopsWhenItsMapBeginsToEnd", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER;

    hstring item_pid {get_func("TestItem")};
    auto loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    auto map_holder {map.hold_ref()};
    (void)server->ItemMngr.CreateItemOnHex(map, mpos {20, 20}, mdir {}, item_pid, nullptr);

    ThreadGate end_begun {server->CreateCritter(get_func("TestCritter"), false)};
    ThreadGate regeneration_ended {server->CreateCritter(get_func("TestCritter"), false)};
    std::atomic_bool ender_ready {false};
    std::atomic_bool end_failed {false};
    std::atomic_int32_t ended_items {};
    EventWatch item_end {&server->OnItemFinish, [&] {
                             int32_t item_index {ended_items.fetch_add(1)};

                             // The pass that waits here leaves as many items as the one before it
                             if (item_index < 2) {
                                 (void)server->ItemMngr.CreateItemOnHex(map, mpos {24, 20}, mdir {}, item_pid, nullptr);
                             }
                             if (item_index == 1) {
                                 end_begun.Pass();
                             }
                         }};
    EventWatch end {&server->OnMapFinish, [&] {
                        end_begun.Open();
                        regeneration_ended.Pass();
                    }};

    CoverOnly(server, {});
    REQUIRE(regeneration_ended.Close());

    {
        std::thread ender {[&] {
            bool closed {end_begun.Close()};
            ender_ready.store(true);

            try {
                FO_VERIFY_AND_THROW(closed, "Test gate is already taken");
                end_begun.WaitForSomebody();

                ScopedSyncContext ender_ctx {};
                ender_ctx.GetContext().SyncEntities(vector<ptr<ServerEntity>> {loc});
                server->MapMngr.DestroyMap(map);
            }
            catch (const std::exception&) {
                end_failed.store(true);

                // The regeneration waits for this gate, and no event has opened it
                if (closed && end.GetCalls() == 0) {
                    end_begun.Open();
                }
            }
        }};
        auto finish {scope_exit([&]() noexcept {
            safe_call([&] { CoverOnly(server, {}); });
            regeneration_ended.Open();
            ender.join();
        })};

        while (!ender_ready.load()) {
            std::this_thread::yield();
        }

        CoverOnly(server, {loc});
        CHECK_THROWS_WITH(Server_Map_Regenerate(map), Catch::Matchers::ContainsSubstring("Map destroyed during generation"));
        CHECK(map->IsDestroying());
        CHECK_FALSE(map->IsDestroyed());
        CHECK(ended_items.load() == 2);
    }

    CHECK_FALSE(end_failed.load());
    CHECK(end.GetCalls() == 1);
    CHECK(ended_items.load() == 3);
    CHECK(map->IsDestroyed());
}

TEST_CASE("MapEndNeedsNoLocksOfItsSpectators", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER_ONLY;

    bool whole_location {GENERATE(false, true)};
    CAPTURE(whole_location);

    auto loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    auto map_holder {map.hold_ref()};
    auto player {CreateTestPlayer(server, ident_t {1000001})};
    auto second_player {CreateTestPlayer(server, ident_t {1000002})};
    player->SetViewMap(map, mpos {20, 20});
    second_player->SetViewMap(map, mpos {30, 30});
    REQUIRE(map->GetSpectatorPlayersForSend().size() == 2);

    CoverOnly(server, {loc});
    REQUIRE_FALSE(IsEntityAccessValid(player, false));

    if (whole_location) {
        CHECK_NOTHROW(server->MapMngr.DestroyLocation(loc));
    }
    else {
        CHECK_NOTHROW(server->MapMngr.DestroyMap(map));
    }

    CHECK(map->IsDestroyed());

    CoverOnly(server, {player, second_player});
    CHECK_FALSE(static_cast<bool>(player->GetViewMap()));
    CHECK_FALSE(static_cast<bool>(second_player->GetViewMap()));
}

TEST_CASE("PlayerKeepsItsCritterWhenTheLocationOfTheNextOneIsNotCovered", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER;

    auto loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    ptr<Critter> old_cr {server->CreateCritter(get_func("TestCritter"), true)};
    ptr<Critter> cr {server->CreateCritter(get_func("TestCritter"), true)};
    server->MapMngr.TransferToMap(cr, map, mpos {20, 20}, mdir {}, std::nullopt);
    auto player {CreateTestPlayer(server, ident_t {1000001})};
    old_cr->AttachPlayer(player);
    auto part {scope_exit([&]() noexcept {
        safe_call([&] {
            CoverOnly(server, {player, old_cr, cr});

            if (auto controlled_cr {player->GetControlledCritter()}) {
                controlled_cr->DetachPlayer();
            }

            player->ResetViewMap();
        });
    })};

    SECTION("Switch")
    {
        CoverOnly(server, {player, old_cr, cr, map});
        REQUIRE_FALSE(IsEntityAccessValid(loc, false));
        CHECK_THROWS_AS(server->SwitchPlayerCritter(player, cr), BaseEngineException);
        CHECK(player->GetControlledCritter() == old_cr);
        CHECK(old_cr->GetPlayer() == player);
        CHECK_FALSE(static_cast<bool>(cr->GetPlayer()));

        CoverOnly(server, {player, old_cr, cr, loc});
        CHECK_NOTHROW(server->SwitchPlayerCritter(player, cr));
        CHECK(player->GetControlledCritter() == cr);
        CHECK_FALSE(static_cast<bool>(old_cr->GetPlayer()));
    }

    SECTION("ReturnFromView")
    {
        auto view_loc {CreateTestLocation(server, 1)};
        ptr<Map> view_map {view_loc->GetMaps().front()};

        // A critter opens a view while it is off the map, and may arrive on a map meanwhile
        player->SetViewMap(view_map, mpos {20, 20}, 5);
        server->MapMngr.TransferToMap(old_cr, map, mpos {24, 20}, mdir {}, std::nullopt);

        CoverOnly(server, {player, old_cr, map});
        CHECK_THROWS_AS(server->ReturnPlayerFromViewMap(player), BaseEngineException);
        CHECK(player->GetViewMapTarget() == view_map);

        // The script takes over the reference that comes with the result
        auto view_map_refs {view_map->GetRefCount()};
        auto target {refcount_nptr<Map>::from_adopted_ref(Server_Player_GetViewMapTarget(player).get())};
        CHECK(target == view_map);
        CHECK(view_map->GetRefCount() == view_map_refs + 1);

        CoverOnly(server, {player, old_cr, loc});
        CHECK_NOTHROW(server->ReturnPlayerFromViewMap(player));
        CHECK_FALSE(static_cast<bool>(player->GetViewMap()));
    }
}

TEST_CASE("CritterKeepsItsPlayerWhenItsMapIsNotCovered", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER;

    auto loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    ptr<Critter> cr {server->CreateCritter(get_func("TestCritter"), true)};
    server->MapMngr.TransferToMap(cr, map, mpos {20, 20}, mdir {}, std::nullopt);
    auto player {CreateTestPlayer(server, ident_t {1000001})};
    cr->AttachPlayer(player);

    CoverOnly(server, {cr});
    REQUIRE_FALSE(IsEntityAccessValid(map, false));
    CHECK_THROWS_AS(Server_Critter_MakeControllable(cr, false), BaseEngineException);
    CHECK(cr->GetPlayer() == player);
    CHECK(cr->GetControlledByPlayer());

    CoverOnly(server, {cr, map});
    CHECK_NOTHROW(Server_Critter_MakeControllable(cr, false));
    CHECK_FALSE(static_cast<bool>(cr->GetPlayer()));
    CHECK_FALSE(static_cast<bool>(player->GetControlledCritter()));
    CHECK_FALSE(cr->GetControlledByPlayer());
}

TEST_CASE("ItemStaysWithItsHolderWhenTheTargetIsEnding", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    hstring item_pid {get_func("TestItem")};
    ptr<Critter> owner {server->CreateCritter(get_func("TestCritter"), false)};
    ptr<Item> item {server->CrMngr.AddItemToCritter(owner, server->ItemMngr.CreateItem(item_pid, nullptr), true)};

    SECTION("Critter")
    {
        ptr<Critter> target {server->CreateCritter(get_func("TestCritter"), false)};
        EventReaction reaction {server, &server->OnCritterFinish, [&] { CHECK_THROWS_AS(server->ItemMngr.MoveItem(item, target), BaseEngineException); }};
        CHECK_NOTHROW(server->CrMngr.DestroyCritter(target));
        CHECK(reaction.IsDone());
    }

    SECTION("Map")
    {
        auto loc {CreateTestLocation(server, 1)};
        ptr<Map> target {loc->GetMaps().front()};
        EventReaction reaction {server, &server->OnMapFinish, [&] { CHECK_THROWS_AS(server->ItemMngr.MoveItem(item, target, mpos {20, 20}, mdir {}), BaseEngineException); }};
        CHECK_NOTHROW(server->MapMngr.DestroyMap(target));
        CHECK(reaction.IsDone());
    }

    SECTION("Container")
    {
        ptr<Item> target {server->ItemMngr.CreateItem(item_pid, nullptr)};
        EventReaction reaction {server, &server->OnItemFinish, [&] { CHECK_THROWS_AS(server->ItemMngr.MoveItem(item, target), BaseEngineException); }};
        CHECK_NOTHROW(server->ItemMngr.DestroyItem(target));
        CHECK(reaction.IsDone());
    }

    CHECK_FALSE(item->IsDestroying());
    CHECK(item->GetOwnership() == ItemOwnership::CritterInventory);
    CHECK(owner->GetInvItem(item->GetId()) == item);
}

// The item has left its holder or is just created, and another thread begins to destroy it while the event of this waits
TEST_CASE("ItemThatIsEndingGetsNoNewHolder", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER;

    enum class Route : uint8_t
    {
        ToCritter,
        ToMap,
        ToContainer,
        Creation,
    };

    auto route {GENERATE(Route::ToCritter, Route::ToMap, Route::ToContainer, Route::Creation)};
    CAPTURE(static_cast<int32_t>(route));

    hstring item_pid {get_func("TestItem")};
    ptr<Critter> owner {server->CreateCritter(get_func("TestCritter"), false)};
    ptr<Critter> receiver {server->CreateCritter(get_func("TestCritter"), false)};
    ptr<Item> container {server->ItemMngr.CreateItem(item_pid, nullptr)};
    auto loc {CreateTestLocation(server, 1)};
    ptr<Map> map {loc->GetMaps().front()};
    refcount_nptr<Item> item {};

    if (route != Route::Creation) {
        ptr<Item> held_item {server->CrMngr.AddItemToCritter(owner, server->ItemMngr.CreateItem(item_pid, nullptr), true)};
        item = server->EntityMngr.GetItem(held_item->GetId());
    }

    ThreadGate end_begun {server->CreateCritter(get_func("TestCritter"), false)};
    ThreadGate change_ended {server->CreateCritter(get_func("TestCritter"), false)};
    std::atomic_bool ender_ready {false};
    std::atomic_bool end_failed {false};
    EventWatch removal {&server->OnItemInvOut, [&] { end_begun.Pass(); }};
    EventWatch creation {&server->OnItemInit, [&] {
                             for (ptr<Item> created : server->EntityMngr.GetItems()) {
                                 if (created != container) {
                                     item = server->EntityMngr.GetItem(created->GetId());
                                 }
                             }

                             end_begun.Pass();
                         }};
    EventWatch end {&server->OnItemFinish, [&] {
                        end_begun.Open();
                        change_ended.Pass();
                    }};

    CoverOnly(server, {});
    REQUIRE(change_ended.Close());

    {
        std::thread ender {[&] {
            bool closed {end_begun.Close()};
            ender_ready.store(true);

            try {
                FO_VERIFY_AND_THROW(closed, "Test gate is already taken");
                end_begun.WaitForSomebody();

                ScopedSyncContext ender_ctx {};
                ender_ctx.GetContext().SyncEntity(item);
                server->ItemMngr.DestroyItem(require_refcount_ptr(item));
            }
            catch (const std::exception&) {
                end_failed.store(true);

                // The change waits for this gate, and no event has opened it
                if (closed && end.GetCalls() == 0) {
                    end_begun.Open();
                }
            }
        }};
        auto finish {scope_exit([&]() noexcept {
            safe_call([&] { CoverOnly(server, {}); });
            change_ended.Open();
            ender.join();
        })};

        while (!ender_ready.load()) {
            std::this_thread::yield();
        }

        CoverOnly(server, {owner, receiver, container, map});

        switch (route) {
        case Route::ToCritter:
            CHECK_FALSE(server->ItemMngr.MoveItem(require_refcount_ptr(item), receiver));
            break;
        case Route::ToMap:
            CHECK_FALSE(server->ItemMngr.MoveItem(require_refcount_ptr(item), map, mpos {20, 20}, mdir {}));
            break;
        case Route::ToContainer:
            CHECK_FALSE(server->ItemMngr.MoveItem(require_refcount_ptr(item), container));
            break;
        case Route::Creation:
            CHECK_THROWS_AS(Server_Critter_AddItem(receiver, item_pid), ItemManagerException);
            break;
        }

        REQUIRE(static_cast<bool>(item));
        CHECK(item->IsDestroying());
        CHECK_FALSE(item->IsDestroyed());
        CHECK(item->GetOwnership() == ItemOwnership::Nowhere);
    }

    CHECK_FALSE(end_failed.load());
    CHECK(end.GetCalls() == 1);
    CHECK(item->IsDestroyed());
    CHECK_FALSE(server->EntityMngr.GetItem(item->GetId()));

    CoverOnly(server, {owner, receiver, container, map});
    CHECK(owner->GetInvItems().empty());
    CHECK(receiver->GetInvItems().empty());
    CHECK_FALSE(container->HasInnerItems());
    CHECK_FALSE(map->HasItems());
}

TEST_CASE("ItemArrivesInAContainerThatItsHandlerHasMovedAway", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER;

    bool by_proto {GENERATE(false, true)};
    CAPTURE(by_proto);

    hstring item_pid {get_func("TestItem")};
    ptr<Critter> owner {server->CreateCritter(get_func("TestCritter"), false)};
    ptr<Critter> receiver {server->CreateCritter(get_func("TestCritter"), false)};
    ptr<Item> container {server->CrMngr.AddItemToCritter(owner, server->ItemMngr.CreateItem(item_pid, nullptr), true)};
    size_t items_count {server->EntityMngr.GetItemsCount()};

    EventReaction reaction {server, &server->OnItemInit, [&] {
                                ScopedSyncContext handler_ctx {};
                                handler_ctx.GetContext().SyncEntities(vector<ptr<ServerEntity>> {owner, receiver, container});
                                (void)server->ItemMngr.MoveItem(container, receiver);
                            }};

    CoverOnly(server, {owner});
    ptr<ProtoItem> proto {const_cast<ProtoItem*>(server->GetProtoItem(item_pid).get())};
    nptr<Item> item {};
    CHECK_NOTHROW(item = by_proto ? Server_Item_AddItem(container, proto) : Server_Item_AddItem(container, item_pid));

    CHECK(reaction.IsDone());
    REQUIRE(item);
    CHECK(item->GetOwnership() == ItemOwnership::ItemContainer);
    CHECK(item->GetContainerId() == container->GetId());
    CHECK(server->EntityMngr.GetItemsCount() == items_count + 1);

    CoverOnly(server, {receiver});
    CHECK(container->GetCritterId() == receiver->GetId());
    CHECK(container->GetInnerItems() == vector<ptr<Item>> {item.as_ptr()});
}

TEST_CASE("ItemPropertyWriteNeedsNoLockOfTheContainer", "[server][lifetime][reentrant][sync]")
{
    MAKE_SERVER;

    hstring item_pid {get_func("TestItem")};
    ptr<Critter> owner {server->CreateCritter(get_func("TestCritter"), false)};
    ptr<Item> container {server->CrMngr.AddItemToCritter(owner, server->ItemMngr.CreateItem(item_pid, nullptr), true)};
    ptr<Item> item {container->AddItemToContainer(server->ItemMngr.CreateItem(item_pid, nullptr))};

    CoverOnly(server, {item});
    REQUIRE_FALSE(IsEntityAccessValid(container, false));
    CHECK_NOTHROW(item->SetElevation(int16_t {5}));
    CHECK_NOTHROW(item->SetHidden(true));
    CHECK_NOTHROW(item->SetNoBlock(!item->GetNoBlock()));
    CHECK(item->GetElevation() == 5);
    CHECK(item->GetHidden());
}

TEST_CASE("ListsOfEntitiesSkipTheOnesThatHaveEnded", "[server][lifetime][reentrant]")
{
    MAKE_SERVER;

    hstring item_pid {get_func("TestItem")};
    hstring critter_pid {get_func("TestCritter")};
    ptr<Critter> owner {server->CreateCritter(critter_pid, false)};
    auto make_item {[&] { return server->CrMngr.AddItemToCritter(owner, server->ItemMngr.CreateItem(item_pid, nullptr), true).hold_ref(); }};
    auto container {make_item()};
    auto inner_item {container->AddItemToContainer(server->ItemMngr.CreateItem(item_pid, nullptr)).hold_ref()};
    auto item {make_item()};

    SECTION("DestroyItems")
    {
        CHECK_NOTHROW(Server_Game_DestroyItems(server, vector<nptr<Item>> {container, nullptr, inner_item, item}));
        CHECK(container->IsDestroyed());
        CHECK(inner_item->IsDestroyed());
        CHECK(item->IsDestroyed());
    }

    SECTION("DestroyEntities")
    {
        auto cr {server->CreateCritter(critter_pid, false).hold_ref()};
        auto cr_item {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), true).hold_ref()};

        CHECK_NOTHROW(Server_Game_DestroyEntities(server, vector<nptr<ServerEntity>> {cr, nullptr, cr_item, container, inner_item, item}));
        CHECK(cr->IsDestroyed());
        CHECK(cr_item->IsDestroyed());
        CHECK(container->IsDestroyed());
        CHECK(inner_item->IsDestroyed());
        CHECK(item->IsDestroyed());
    }

    SECTION("DestroyCritters")
    {
        auto cr {server->CreateCritter(critter_pid, false).hold_ref()};
        auto next_cr {server->CreateCritter(critter_pid, false).hold_ref()};

        CHECK_NOTHROW(Server_Game_DestroyCritters(server, vector<nptr<Critter>> {cr, nullptr, cr, next_cr}));
        CHECK(cr->IsDestroyed());
        CHECK(next_cr->IsDestroyed());
    }

    SECTION("MoveItems")
    {
        auto loc {CreateTestLocation(server, 1)};
        ptr<Map> map {loc->GetMaps().front()};
        ptr<Critter> receiver {server->CreateCritter(critter_pid, false)};
        ptr<Item> receiver_cont {server->ItemMngr.CreateItem(item_pid, nullptr)};
        server->ItemMngr.DestroyItem(container);
        vector<nptr<Item>> items {container, nullptr, inner_item, item};

        CHECK_NOTHROW(Server_Game_MoveItems(server, items, receiver));
        CHECK(item->GetCritterId() == receiver->GetId());
        CHECK_NOTHROW(Server_Game_MoveItems(server, items, map, mpos {20, 20}));
        CHECK(item->GetMapId() == map->GetId());
        CHECK_NOTHROW(Server_Game_MoveItems(server, items, receiver_cont));
        CHECK(item->GetContainerId() == receiver_cont->GetId());
    }

    SECTION("SendItems")
    {
        server->ItemMngr.DestroyItem(container);
        CHECK_NOTHROW(Server_Critter_SendItems(owner, vector<nptr<Item>> {container, nullptr, inner_item, item}, true, false, any_t {}));
    }
}

FO_END_NAMESPACE
