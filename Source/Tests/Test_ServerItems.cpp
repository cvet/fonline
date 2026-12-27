// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Test_ServerItemsHelpers.h"

FO_BEGIN_NAMESPACE

using namespace ServerItemsTests;

auto Server_Item_IsPublic(ptr<Item> self) -> bool;
void Server_Critter_RefreshInventory(ptr<Critter> self, readonly_vector<ptr<Item>> changedItems);

TEST_CASE("ServerItemDetachedMoves")
{
    auto settings {ServerItemsTests::MakeSettings()};
    auto server {ServerItemsTests::MakeServerEngine(settings)};

    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {ServerItemsTests::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));

    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};

    hstring critter_pid {fn("TestCritter")};
    hstring item_pid {fn("TestItem")};

    auto owner {server->CreateCritter(critter_pid, false)};
    auto receiver {server->CreateCritter(critter_pid, false)};
    auto source {server->CrMngr.AddItemToCritter(owner, server->ItemMngr.CreateItem(item_pid, nullptr), true)};

    SECTION("CloneIsDetachedCopyPlacedByMove")
    {
        auto mark {source->GetProperties()->GetRegistrar()->FindProperty("InventoryMark")};
        REQUIRE(mark);
        source->GetPropertiesForEdit()->SetValue<int32_t>(mark, 513);
        source->SetLightDistance(11);

        auto clone {server->ItemMngr.CloneItem(source)};
        CHECK(clone->GetProperties()->GetValue<int32_t>(mark) == 0);
        CHECK(clone->GetLightDistance() == 11);
        CHECK(source->GetProperties()->GetValue<int32_t>(mark) == 513);
        CHECK(clone->GetId() != source->GetId());
        CHECK(clone->GetProtoId() == item_pid);
        CHECK(clone->GetOwnership() == ItemOwnership::Nowhere);

        auto moved {server->ItemMngr.MoveItem(clone, receiver)};
        REQUIRE(static_cast<bool>(moved));
        CHECK(moved->GetId() == clone->GetId());
        CHECK(clone->GetOwnership() == ItemOwnership::CritterInventory);
        CHECK(static_cast<bool>(receiver->GetInvItem(clone->GetId())));
        CHECK(static_cast<bool>(owner->GetInvItem(source->GetId())));
    }

    SECTION("DetachedItemIsPlacedByMove")
    {
        auto detached {server->ItemMngr.CreateItem(item_pid, nullptr)};
        CHECK(detached->GetOwnership() == ItemOwnership::Nowhere);

        auto moved {server->ItemMngr.MoveItem(detached, receiver)};
        REQUIRE(static_cast<bool>(moved));
        CHECK(moved->GetId() == detached->GetId());
        CHECK(static_cast<bool>(receiver->GetInvItem(detached->GetId())));
    }

    SECTION("AbandonedCloneIsDestroyedByCreator")
    {
        auto clone {server->ItemMngr.CloneItem(source)};
        ident_t clone_id {clone->GetId()};
        server->ItemMngr.DestroyItem(clone);
        CHECK_FALSE(static_cast<bool>(server->EntityMngr.GetItem(clone_id)));
        CHECK(static_cast<bool>(owner->GetInvItem(source->GetId())));
    }

    SECTION("ContainerWithContentsIsNotCloned")
    {
        (void)source->AddItemToContainer(server->ItemMngr.CreateItem(item_pid, nullptr), {});
        CHECK_THROWS(server->ItemMngr.CloneItem(source));
    }

    SECTION("ContainerMovedIntoItselfKeepsItsHolder")
    {
        CHECK_THROWS_AS(server->ItemMngr.MoveItem(source, source, {}), VerificationException);
        CHECK(source->GetOwnership() == ItemOwnership::CritterInventory);
        CHECK(static_cast<bool>(owner->GetInvItem(source->GetId())));
    }

    SECTION("ContainerMovedIntoItsDescendantKeepsItsHolderAndContents")
    {
        auto inner {source->AddItemToContainer(server->ItemMngr.CreateItem(item_pid, nullptr), {})};

        CHECK_THROWS_AS(server->ItemMngr.MoveItem(source, inner, {}), VerificationException);
        CHECK(source->GetOwnership() == ItemOwnership::CritterInventory);
        CHECK(static_cast<bool>(owner->GetInvItem(source->GetId())));
        CHECK(inner->GetOwnership() == ItemOwnership::ItemContainer);
        CHECK(inner->GetContainerId() == source->GetId());
    }

    SECTION("CritterFinishTransfersItemWithoutPreviousInventoryData")
    {
        auto mark {source->GetProperties()->GetRegistrar()->FindProperty("InventoryMark")};
        REQUIRE(mark);
        source->GetPropertiesForEdit()->SetValue<int32_t>(mark, 513);
        source->SetLightDistance(11);
        ident_t source_id {source->GetId()};
        bool moved_during_finish {};
        bool removal_notified {};

        {
            Entity::EventCallbackData finish {};
            finish.Callback = [&](FuncCallData&) {
                bool finishing {owner->IsDestroying() && source->GetProperties()->GetValue<int32_t>(mark) == 513};
                auto moved {server->ItemMngr.MoveItem(source, receiver)};
                moved_during_finish = finishing && moved == source;
                return Entity::EventResult::ContinueChain;
            };
            finish.SubscriptionPtr = reinterpret_cast<uintptr_t>(&moved_during_finish);
            server->OnCritterFinish.Subscribe(std::move(finish));
            auto unsubscribe_finish {scope_exit([&]() noexcept { server->OnCritterFinish.Unsubscribe(reinterpret_cast<uintptr_t>(&moved_during_finish)); })};

            Entity::EventCallbackData removal {};
            removal.Callback = [&removal_notified](FuncCallData&) {
                removal_notified = true;
                return Entity::EventResult::ContinueChain;
            };
            removal.SubscriptionPtr = reinterpret_cast<uintptr_t>(&removal_notified);
            server->OnItemInvOut.Subscribe(std::move(removal));
            auto unsubscribe_removal {scope_exit([&]() noexcept { server->OnItemInvOut.Unsubscribe(reinterpret_cast<uintptr_t>(&removal_notified)); })};

            REQUIRE_NOTHROW(server->CrMngr.DestroyCritter(owner));
        }

        REQUIRE(moved_during_finish);
        CHECK_FALSE(removal_notified);
        auto received {receiver->GetInvItem(source_id)};
        REQUIRE(received);
        CHECK(received->GetCritterId() == receiver->GetId());
        CHECK(received->GetProperties()->GetValue<int32_t>(mark) == 0);
        CHECK(received->GetLightDistance() == 11);

        server->CrMngr.DestroyCritter(receiver);
        return;
    }

    server->CrMngr.DestroyCritter(receiver);
    server->CrMngr.DestroyCritter(owner);
}

TEST_CASE("ServerInventoryDataStaysInsideOneInventory")
{
    auto settings {ServerItemsTests::MakeSettings()};
    auto server {ServerItemsTests::MakeServerEngine(settings)};

    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {ServerItemsTests::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));

    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    hstring critter_pid {server->Hashes.to_hashed_string("TestCritter")};
    hstring item_pid {server->Hashes.to_hashed_string("TestItem")};

    auto owner {server->CreateCritter(critter_pid, false)};
    auto receiver {server->CreateCritter(critter_pid, false)};
    auto item {server->CrMngr.AddItemToCritter(owner, server->ItemMngr.CreateItem(item_pid, nullptr), true)};
    auto item_holder {item.hold_ref()};
    auto mark {item->GetProperties()->GetRegistrar()->FindProperty("InventoryMark")};
    REQUIRE(mark);
    item->GetPropertiesForEdit()->SetValue<int32_t>(mark, 513);
    item->SetLightDistance(11);

    int32_t exit_mark {-1};
    int32_t entry_mark {-1};

    auto subscribe {[](EntityEvent& event, ptr<int32_t> token, Entity::EventCallback callback, bool has_explicit_result) {
        Entity::EventCallbackData data {};
        data.Callback = std::move(callback);
        data.SubscriptionPtr = token.as_uintptr();
        data.HasExplicitResult = has_explicit_result;
        event.Subscribe(std::move(data));
    }};

    auto unsubscribe {scope_exit([&]() noexcept {
        server->OnItemInvOut.Unsubscribe(reinterpret_cast<uintptr_t>(&exit_mark));
        server->OnItemInvIn.Unsubscribe(reinterpret_cast<uintptr_t>(&entry_mark));
    })};

    SECTION("TheExitClearsThePlaceWhateverTheHandlerDoes")
    {
        string_view handler {GENERATE("missing", "continues", "stops", "fails")};
        CAPTURE(handler);
        auto previous_exception_callback {exceptions::get_callback()};
        exceptions::set_callback([](string_view, const stack_trace::catched_data&, bool) { });
        auto restore_exception_callback {scope_exit([previous = std::move(previous_exception_callback)]() mutable noexcept { exceptions::set_callback(std::move(previous)); })};

        if (handler != "missing") {
            subscribe(
                server->OnItemInvOut, &exit_mark,
                [&](FuncCallData&) {
                    exit_mark = item->GetProperties()->GetValue<int32_t>(mark);

                    if (handler == "fails") {
                        throw GenericException("Simulated exit handler failure");
                    }

                    return handler == "stops" ? Entity::EventResult::StopChain : Entity::EventResult::ContinueChain;
                },
                handler == "stops");
        }

        server->CrMngr.RemoveItemFromCritter(owner, item, true);
        CHECK(exit_mark == (handler == "missing" ? -1 : 513));
        CHECK(item->GetOwnership() == ItemOwnership::Nowhere);
        CHECK(item->GetProperties()->GetValue<int32_t>(mark) == 0);
        CHECK(item->GetLightDistance() == 11);

        server->ItemMngr.DestroyItem(item);
    }

    SECTION("ATransferFromTheExitHandlerKeepsThePlaceInTheNewInventory")
    {
        auto intended {server->CreateCritter(critter_pid, false)};

        subscribe(
            server->OnItemInvOut, &exit_mark,
            [&](FuncCallData&) {
                exit_mark = item->GetProperties()->GetValue<int32_t>(mark);
                (void)server->ItemMngr.MoveItem(item, receiver);
                return Entity::EventResult::ContinueChain;
            },
            false);
        subscribe(
            server->OnItemInvIn, &entry_mark,
            [&](FuncCallData&) {
                entry_mark = item->GetProperties()->GetValue<int32_t>(mark);
                item->GetPropertiesForEdit()->SetValue<int32_t>(mark, 7);
                return Entity::EventResult::ContinueChain;
            },
            false);

        CHECK_FALSE(server->ItemMngr.MoveItem(item, intended));
        CHECK(exit_mark == 513);
        CHECK(entry_mark == 0);
        CHECK(receiver->GetInvItem(item->GetId()) == item);
        CHECK(item->GetProperties()->GetValue<int32_t>(mark) == 7);

        server->CrMngr.DestroyCritter(intended);
    }

    SECTION("AnItemPlacedElsewhereByTheExitHandlerLosesThePlace")
    {
        auto container {server->CrMngr.AddItemToCritter(receiver, server->ItemMngr.CreateItem(item_pid, nullptr), true)};

        subscribe(
            server->OnItemInvOut, &exit_mark,
            [&](FuncCallData&) {
                (void)container->AddItemToContainer(item, {});
                return Entity::EventResult::ContinueChain;
            },
            false);

        CHECK_FALSE(server->ItemMngr.MoveItem(item, receiver));
        CHECK(item->GetOwnership() == ItemOwnership::ItemContainer);
        CHECK(item->GetContainerId() == container->GetId());
        CHECK(item->GetProperties()->GetValue<int32_t>(mark) == 0);
    }

    SECTION("TheExitHandlerCanDestroyTheItem")
    {
        ident_t item_id {item->GetId()};

        subscribe(
            server->OnItemInvOut, &exit_mark,
            [&](FuncCallData&) {
                server->ItemMngr.DestroyItem(item);
                return Entity::EventResult::ContinueChain;
            },
            false);

        CHECK_FALSE(server->ItemMngr.MoveItem(item, receiver));
        CHECK(item->IsDestroyed());
        CHECK_FALSE(static_cast<bool>(server->EntityMngr.GetItem(item_id)));
        CHECK(receiver->GetInvItems().empty());
    }

    SECTION("AValueWrittenOutsideInventoriesDoesNotEnterOne")
    {
        auto detached {server->ItemMngr.CreateItem(item_pid, nullptr)};
        detached->GetPropertiesForEdit()->SetValue<int32_t>(mark, 513);

        subscribe(
            server->OnItemInvIn, &entry_mark,
            [&](FuncCallData&) {
                entry_mark = detached->GetProperties()->GetValue<int32_t>(mark);
                return Entity::EventResult::ContinueChain;
            },
            false);

        CHECK(server->ItemMngr.MoveItem(detached, receiver) == detached);
        CHECK(entry_mark == 0);
        CHECK(detached->GetProperties()->GetValue<int32_t>(mark) == 0);
        CHECK(item->GetProperties()->GetValue<int32_t>(mark) == 513);
    }

    server->CrMngr.DestroyCritter(receiver);
    server->CrMngr.DestroyCritter(owner);
}

TEST_CASE("ServerInventoryRefreshRejectsAnInvalidList")
{
    auto settings {ServerItemsTests::MakeSettings()};
    auto server {ServerItemsTests::MakeServerEngine(settings)};

    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {ServerItemsTests::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));

    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    hstring critter_pid {server->Hashes.to_hashed_string("TestCritter")};
    hstring item_pid {server->Hashes.to_hashed_string("TestItem")};

    auto owner {server->CreateCritter(critter_pid, false)};
    auto other {server->CreateCritter(critter_pid, false)};
    auto item {server->CrMngr.AddItemToCritter(owner, server->ItemMngr.CreateItem(item_pid, nullptr), true)};
    auto foreign {server->CrMngr.AddItemToCritter(other, server->ItemMngr.CreateItem(item_pid, nullptr), true)};

    // The exported method runs as a script calls it, so the list goes through the argument conversion
    auto refresh {[&](vector<nptr<Entity>> changed_items) {
        nptr<Entity> receiver {owner};
        NativeDataProvider::StorageEntryType storage {};
        array<ptr<void>, 2> arguments {make_ptr(&receiver).void_cast(), NativeDataProvider::NormalizeArg(changed_items, storage)};
        FuncCallData call {.Accessor = &NativeDataProvider::NATIVE_DATA_ACCESSOR, .ArgsData = arguments};
        NativeDataCaller::NativeCall<&Server_Critter_RefreshInventory>(call);
    }};

    CHECK_NOTHROW(refresh({item}));
    CHECK_THROWS_WITH(refresh({item, nullptr}), Catch::Matchers::ContainsSubstring("Null passed as a non-nullable collection element"));
    CHECK_THROWS_WITH(refresh({item, item}), Catch::Matchers::ContainsSubstring("Inventory item is listed more than once"));
    CHECK_THROWS_WITH(refresh({item, foreign}), Catch::Matchers::ContainsSubstring("Inventory item does not belong to this critter"));

    server->CrMngr.DestroyCritter(other);
    server->CrMngr.DestroyCritter(owner);
}

TEST_CASE("ServerInventoryVisibilityFailureHidesTheItemWithoutBlockingDestruction")
{
    auto rule_fails {safe_alloc::make_shared<bool>(false)};
    auto settings {ServerItemsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerItemsTests::MakeResources(), std::nullopt, [rule_fails](ServerHooks& hooks) {
        hooks.SetInventoryItemVisibility("Test", [rule_fails](ptr<const Item>) -> bool {
            if (*rule_fails) {
                throw GenericException("Simulated visibility rule failure");
            }

            return true;
        });
    })};

    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {ServerItemsTests::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));

    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    hstring critter_pid {server->Hashes.to_hashed_string("TestCritter")};
    hstring item_pid {server->Hashes.to_hashed_string("TestItem")};

    auto owner {server->CreateCritter(critter_pid, false)};
    auto item {server->CrMngr.AddItemToCritter(owner, server->ItemMngr.CreateItem(item_pid, nullptr), true)};
    auto carried {server->CrMngr.AddItemToCritter(owner, server->ItemMngr.CreateItem(item_pid, nullptr), true)};
    ident_t item_id {item->GetId()};
    ident_t carried_id {carried->GetId()};
    ident_t owner_id {owner->GetId()};
    CHECK(Server_Item_IsPublic(item));

    auto previous_exception_callback {exceptions::get_callback()};
    int32_t exception_reports {};
    exceptions::set_callback([&exception_reports](string_view, const stack_trace::catched_data&, bool) { exception_reports++; });
    auto restore_exception_callback {scope_exit([previous = std::move(previous_exception_callback)]() mutable noexcept { exceptions::set_callback(std::move(previous)); })};

    *rule_fails = true;
    CHECK_FALSE(Server_Item_IsPublic(item));
    CHECK(exception_reports == 1);
    CHECK(item->CanSendItem(false));

    server->ItemMngr.DestroyItem(item);
    CHECK_FALSE(static_cast<bool>(server->EntityMngr.GetItem(item_id)));

    server->CrMngr.DestroyCritter(owner);
    CHECK_FALSE(static_cast<bool>(server->EntityMngr.GetItem(carried_id)));
    CHECK_FALSE(static_cast<bool>(server->EntityMngr.GetCritter(owner_id)));
    CHECK(exception_reports > 1);
}

TEST_CASE("ServerItemPublicVisibilityFollowsInventoryPolicyHiddenAndContainer")
{
    bool install_policy {GENERATE(false, true)};
    auto settings {ServerItemsTests::MakeSettings()};
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, ServerItemsTests::MakeResources(), std::nullopt, [install_policy](ServerHooks& hooks) {
        if (install_policy) {
            hooks.SetInventoryItemVisibility("Test", [](ptr<const Item> item) { return item->GetLightDistance() == 17; });
        }
    })};

    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {ServerItemsTests::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));

    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    hstring critter_pid {server->Hashes.to_hashed_string("TestCritter")};
    hstring item_pid {server->Hashes.to_hashed_string("TestItem")};

    auto owner {server->CreateCritter(critter_pid, false)};
    auto item {server->CrMngr.AddItemToCritter(owner, server->ItemMngr.CreateItem(item_pid, nullptr), true)};
    CHECK_FALSE(Server_Item_IsPublic(item));

    CHECK(item->CanSendItem(false));
    item->SetLightDistance(17);
    CHECK(Server_Item_IsPublic(item) == install_policy);

    item->SetHidden(true);
    CHECK_FALSE(Server_Item_IsPublic(item));
    CHECK_FALSE(item->CanSendItem(false));

    item->SetHidden(false);
    auto inner {item->AddItemToContainer(server->ItemMngr.CreateItem(item_pid, nullptr), {})};
    CHECK(Server_Item_IsPublic(item) == install_policy);
    CHECK_FALSE(Server_Item_IsPublic(inner));

    server->CrMngr.DestroyCritter(owner);
}

TEST_CASE("ServerEntityManagerQueries")
{
    auto settings {ServerItemsTests::MakeSettings()};
    auto server {ServerItemsTests::MakeServerEngine(settings)};

    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {ServerItemsTests::WaitForStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));

    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};

    hstring critter_pid {fn("TestCritter")};
    hstring item_pid {fn("TestItem")};

    // Initial entity counts
    CHECK(server->EntityMngr.GetLocationsCount() == 0);
    CHECK(server->EntityMngr.GetMapsCount() == 0);
    CHECK(server->EntityMngr.GetPlayersCount() == 0);

    // Entities collection
    vector<refcount_ptr<ServerEntity>> entities {server->EntityMngr.GetEntities()};
    auto entities_before {entities.size()};

    // Items collection access
    vector<refcount_ptr<Item>> items {server->EntityMngr.GetItems()};
    auto items_before {items.size()};

    auto item {server->ItemMngr.CreateItem(item_pid, nullptr)};
    CHECK(server->EntityMngr.GetItems().size() == items_before + 1);

    // Critters collection access
    vector<refcount_ptr<Critter>> critters {server->EntityMngr.GetCritters()};
    auto cr_before {critters.size()};

    auto cr {server->CreateCritter(critter_pid, false)};
    CHECK(server->EntityMngr.GetCritters().size() == cr_before + 1);

    // Locations collection (should be empty in this test)
    vector<refcount_ptr<Location>> locations {server->EntityMngr.GetLocations()};
    CHECK(locations.empty());

    // Maps collection (should be empty)
    vector<refcount_ptr<Map>> maps {server->EntityMngr.GetMaps()};
    CHECK(maps.empty());

    // Players collection (no players connected)
    vector<refcount_ptr<Player>> players {server->EntityMngr.GetPlayers()};
    CHECK(players.empty());

    // Entities grew after creating item and critter
    CHECK(server->EntityMngr.GetEntities().size() >= entities_before + 2);

    // Non-existent entity returns null
    CHECK_FALSE(static_cast<bool>(server->EntityMngr.GetEntity(ident_t {999999})));
    CHECK_FALSE(static_cast<bool>(server->EntityMngr.GetCritter(ident_t {999999})));
    CHECK_FALSE(static_cast<bool>(server->EntityMngr.GetItem(ident_t {999999})));
    CHECK_FALSE(static_cast<bool>(server->EntityMngr.GetLocation(ident_t {999999})));
    CHECK_FALSE(static_cast<bool>(server->EntityMngr.GetMap(ident_t {999999})));
    CHECK_FALSE(static_cast<bool>(server->EntityMngr.GetPlayer(ident_t {999999})));

    // Cleanup
    server->ItemMngr.DestroyItem(item);
    server->CrMngr.DestroyCritter(cr);
}

FO_END_NAMESPACE
