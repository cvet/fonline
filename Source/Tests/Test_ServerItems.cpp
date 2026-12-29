// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Test_ServerItemsHelpers.h"

FO_BEGIN_NAMESPACE

using namespace ServerItemsTests;

auto Server_Game_CloneItem(ptr<ServerEngine> server, ptr<Item> item) -> ptr<Item>;
auto Server_Item_IsPublic(ptr<Item> self) -> bool;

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
        source->SetLightDistance(5);
        auto clone {Server_Game_CloneItem(server, source)};

        CHECK(clone->GetId() != source->GetId());
        CHECK(clone->GetProtoId() == item_pid);
        CHECK(clone->GetLightDistance() == 5);
        CHECK(clone->GetOwnership() == ItemOwnership::Nowhere);
        CHECK(clone->GetCritterId() == ident_t {});
        CHECK_FALSE(clone->GetParentRaw());
        CHECK_FALSE(owner->GetInvItem(clone->GetId()));

        clone->SetLightDistance(2);
        auto moved {server->ItemMngr.MoveItem(clone, receiver)};

        REQUIRE(moved == clone);
        CHECK(clone->GetOwnership() == ItemOwnership::CritterInventory);
        CHECK(clone->GetCritterId() == receiver->GetId());
        CHECK(receiver->GetInvItem(clone->GetId()) == clone);
        CHECK(clone->GetLightDistance() == 2);
        CHECK(owner->GetInvItem(source->GetId()) == source);
        CHECK(source->GetLightDistance() == 5);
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

    SECTION("DiscardingACloneLeavesOnlyTheOriginalInItsSection")
    {
        any_t section {"tools"};
        auto original {source->AddItemToContainer(server->ItemMngr.CreateItem(item_pid, nullptr), section)};
        auto clone {Server_Game_CloneItem(server, original)};
        ident_t clone_id {clone->GetId()};

        REQUIRE(clone_id != original->GetId());
        CHECK(clone->GetOwnership() == ItemOwnership::Nowhere);
        CHECK(clone->GetContainerId() == ident_t {});
        CHECK(clone->GetContainerStack().empty());
        CHECK_FALSE(clone->GetParentRaw());
        CHECK(source->GetInnerItems({}) == vector<ptr<Item>> {original});

        server->ItemMngr.DestroyItem(clone);

        CHECK_FALSE(server->EntityMngr.GetItem(clone_id));
        CHECK(source->GetInnerItems(section) == vector<ptr<Item>> {original});
        CHECK(original->GetParentRaw() == source);
    }

    SECTION("ContainerWithContentsIsNotCloned")
    {
        auto inner {source->AddItemToContainer(server->ItemMngr.CreateItem(item_pid, nullptr), {})};
        size_t items_before {server->EntityMngr.GetItems().size()};

        REQUIRE_THROWS_AS(Server_Game_CloneItem(server, source), VerificationException);

        CHECK(server->EntityMngr.GetItems().size() == items_before);
        CHECK(owner->GetInvItem(source->GetId()) == source);
        CHECK(source->GetInnerItems({}) == vector<ptr<Item>> {inner});
        CHECK(inner->GetParentRaw() == source);
    }

    SECTION("ContainerMovedIntoItselfKeepsItsHolder")
    {
        CHECK_THROWS_AS(server->ItemMngr.MoveItem(source, source, {}), VerificationException);
        CHECK(source->GetOwnership() == ItemOwnership::CritterInventory);
        CHECK(static_cast<bool>(owner->GetInvItem(source->GetId())));
    }

    SECTION("ContainerMovedIntoItsDescendantKeepsItsHolderAndContents")
    {
        any_t section {"tools"};
        auto inner {source->AddItemToContainer(server->ItemMngr.CreateItem(item_pid, nullptr), section)};
        auto nested {inner->AddItemToContainer(server->ItemMngr.CreateItem(item_pid, nullptr), {})};

        SECTION("DirectChild")
        {
            REQUIRE_THROWS_AS(server->ItemMngr.MoveItem(source, inner, {}), VerificationException);
        }

        SECTION("Grandchild")
        {
            REQUIRE_THROWS_AS(server->ItemMngr.MoveItem(source, nested, {}), VerificationException);
        }

        CHECK(owner->GetInvItem(source->GetId()) == source);
        CHECK(source->GetOwnership() == ItemOwnership::CritterInventory);
        CHECK(source->GetParentRaw() == owner);
        CHECK(source->GetInnerItems(section) == vector<ptr<Item>> {inner});
        CHECK(inner->GetOwnership() == ItemOwnership::ItemContainer);
        CHECK(inner->GetContainerId() == source->GetId());
        CHECK(inner->GetInnerItems({}) == vector<ptr<Item>> {nested});
        CHECK(nested->GetContainerId() == inner->GetId());
        CHECK_FALSE(nested->HasInnerItems());
    }

    server->CrMngr.DestroyCritter(receiver);
    server->CrMngr.DestroyCritter(owner);
}

TEST_CASE("ServerItemPublicVisibilityFollowsSlotHiddenAndContainer")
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

    // Default slot settings send slot 1 to observers and keep the inventory slot private
    constexpr CritterItemSlot public_slot {static_cast<CritterItemSlot>(1)};
    REQUIRE(settings.Critter.CritterSlotSendData.size() > 1);
    REQUIRE_FALSE(settings.Critter.CritterSlotSendData[0]);
    REQUIRE(settings.Critter.CritterSlotSendData[1]);

    auto owner {server->CreateCritter(critter_pid, false)};
    auto item {server->CrMngr.AddItemToCritter(owner, server->ItemMngr.CreateItem(item_pid, nullptr), true)};
    CHECK_FALSE(Server_Item_IsPublic(item));

    item->SetCritterSlot(public_slot);
    CHECK(Server_Item_IsPublic(item));

    item->SetHidden(true);
    CHECK_FALSE(Server_Item_IsPublic(item));

    item->SetHidden(false);
    auto inner {item->AddItemToContainer(server->ItemMngr.CreateItem(item_pid, nullptr), {})};
    CHECK(Server_Item_IsPublic(item));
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
