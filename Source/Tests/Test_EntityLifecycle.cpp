// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "PropertiesSerializer.h"
#include "Test_EntityLifecycleHelpers.h"

FO_BEGIN_NAMESPACE

using namespace EntityLifecycleTests;

// So slow a critter is still in its hex when the stop arrives, and a stop one hex away is within what its player may claim
static constexpr uint16_t SLOW_WALK_SPEED {20};

// Same declaration shape as the other script exports driven directly from native tests
bool Server_Critter_MapTransfersLocked(ptr<Critter> self);
void Server_Critter_TransferToOffMapGroup(ptr<Critter> self, ptr<Critter> groupCr);
void Server_Critter_LeaveOffMapGroup(ptr<Critter> self);
void Server_Critter_ReleaseExplicitPersistence(ptr<Critter> self, ptr<Map> map);
map<string, string> Server_Game_DbGetRecord(ptr<ServerEngine> server, hstring collectionName, ident_t id);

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

        CHECK(std::ranges::all_of(inv_items, [&](ptr<Item> item) { return item->GetProtoId() == fn("TestItem"); }));
        CHECK(cr->GetInvItem(item2->GetId()) == item2);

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
        CHECK_THROWS_WITH(Server_Critter_SendOffMapGroupInfo(leader), Catch::Matchers::ContainsSubstring("Entity access without sync"));

        // Covering exactly what the enumeration reported makes the same fan-out legal
        small_vector<ptr<ServerEntity>, 2> group_cover {leader, member};
        ctx->SyncEntities(group_cover);
        CHECK_NOTHROW(Server_Critter_SendOffMapGroupInfo(leader));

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

    SECTION("AMapEndsWithoutTheLocksOfItsSpectators")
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

        // The spectator is not a map descendant: the destroy locks for itself the players that it sends away
        small_vector<ptr<ServerEntity>, 2> tree_only_cover {loc, map};
        ctx->SyncEntities(tree_only_cover);
        REQUIRE_FALSE(IsEntityAccessValid(spectator, false));
        CHECK_NOTHROW(server->MapMngr.DestroyLocation(loc));
        CHECK(loc->IsDestroyed());

        ctx->SyncEntity(spectator);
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

    SECTION("PlayerLinkReachesPropertyReactions")
    {
        auto test_connection {safe_alloc::make_shared<TestNetworkConnection>(server->Settings)};
        auto player {EntityLifecycleTests::CreateLoggedPlayer(server, test_connection, "LinkReactions")};
        auto npc {server->CreateCritter(fn("TestCritter"), false)};

        // The reactions outlive the section, so they share the log they write to
        auto log {safe_alloc::make_shared<vector<string>>()};

        npc->GetPropertyIsPlayerOffline()->AddPostSetter([log](nptr<Entity> entity, ptr<const Property>) mutable {
            auto cr {entity.dyn_cast<Critter>()};
            FO_VERIFY_AND_THROW(cr, "Offline flag belongs to an unexpected entity");
            log->emplace_back(cr->GetIsPlayerOffline() ? "offline" : "online");
        });

        player->GetPropertyControlledCritterId()->AddPostSetter([log](nptr<Entity> entity, ptr<const Property>) mutable {
            auto owner {entity.dyn_cast<Player>()};
            FO_VERIFY_AND_THROW(owner, "Controlled critter id belongs to an unexpected entity");
            log->emplace_back(strex("controlled {}", owner->GetControlledCritterId()).str());
        });

        auto take_log {[log]() mutable -> vector<string> { return std::exchange(*log, {}); }};

        // A project derives its connection history from these two properties, so every link change reaches it in this order
        auto cr {server->CreateCritter(fn("TestCritter"), true)};
        string attached {strex("controlled {}", cr->GetId()).str()};
        string detached {strex("controlled {}", ident_t {}).str()};
        CHECK(take_log() == vector<string> {"offline"});

        server->SwitchPlayerCritter(player, cr);
        CHECK(take_log() == vector<string> {"online", attached});

        server->SwitchPlayerCritter(player, nullptr);
        CHECK(take_log() == vector<string> {detached, "offline"});

        // A forced switch finishes the old link before it starts the new one
        auto other_cr {server->CreateCritter(fn("TestCritter"), true)};
        string other_attached {strex("controlled {}", other_cr->GetId()).str()};
        server->SwitchPlayerCritter(player, cr);
        CHECK(take_log() == vector<string> {"offline", "online", attached});

        server->SwitchPlayerCritter(player, other_cr);
        CHECK(take_log() == vector<string> {detached, "offline", "online", other_attached});

        server->SwitchPlayerCritter(player, nullptr);
        CHECK(take_log() == vector<string> {detached, "offline"});

        other_cr->UnmarkIsForPlayer();
        CHECK(take_log() == vector<string> {"online"});

        cr->UnmarkIsForPlayer();
        CHECK(take_log() == vector<string> {"online"});

        server->CrMngr.DestroyCritter(other_cr);
        server->CrMngr.DestroyCritter(cr);
        server->CrMngr.DestroyCritter(npc);
        CHECK(take_log().empty());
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
        server->StartCritterMoving(cr.get(), SLOW_WALK_SPEED, move_steps, control_steps, ipos16 {}, player);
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
        server->StartCritterMoving(cr, SLOW_WALK_SPEED, move_steps, control_steps, ipos16 {}, player);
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
        server->StartCritterMoving(cr, SLOW_WALK_SPEED, move_steps, control_steps, ipos16 {}, player);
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
        stored.Emplace(PropertiesSerializer::NAME_DOCUMENT_KEY, string(candidate->GetName()));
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

    if (refusal == 4) {
        // Whoever has begun a destruction ends it
        candidate->MarkAsDestroyed();
    }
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

TEST_CASE("PlayerEndsWhenItsRegistrationFails", "[player][admission]")
{
    bool temporary {GENERATE(false, true)};
    CAPTURE(temporary);

    bool is_failing {true};
    auto settings {EntityLifecycleTests::MakeSettings()};
    BakerTests::OverrideSetting(settings.Server.EntityIdReserveBatch, int64_t {1});
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    REQUIRE(EntityLifecycleTests::WaitForStart(server).empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto candidate {CreatePreparedNotLoggedInPlayer(server, "UnregisteredSession").hold_ref()};
    auto connection {candidate->HoldConnection()};

    // Every new id is reserved by a write of this property, which takes no handlers of scripts
    server->GetPropertyLastEntityId()->AddPostSetter(
        [&is_failing](nptr<Entity>, ptr<const Property>) {
            if (is_failing) {
                throw GenericException("Deliberate failure of an id reservation");
            }
        },
        true);

    if (temporary) {
        CHECK_THROWS_AS(server->LoginPlayerToTempSession(candidate), GenericException);
    }
    else {
        CHECK_THROWS_AS(server->LoginPlayerToNewRecord(candidate), GenericException);
    }

    is_failing = false;

    CHECK(candidate->IsDestroyed());
    CHECK(candidate->GetId() == ident_t {});
    CHECK(connection->IsHardDisconnected());
    CHECK(connection->GetDisconnectReason() == DisconnectReason::LoginFailed);
    CHECK(server->EntityMngr.GetPlayersCount() == 0);
    CHECK(server->DbStorage.GetAllIntIds(server->Hashes.to_hashed_string("Players")).empty());
}

TEST_CASE("PlayerRefusedAtItsLoginLeavesItsViewMap", "[player][admission]")
{
    bool temporary {GENERATE(false, true)};
    CAPTURE(temporary);

    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    REQUIRE(EntityLifecycleTests::WaitForStart(server).empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto loc {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("TestLocation"), vector<hstring> {server->Hashes.to_hashed_string("TestMap")})};
    ptr<Map> map {loc->GetMaps().front()};
    auto candidate {CreatePreparedNotLoggedInPlayer(server, "RefusedSpectator").hold_ref()};
    size_t login_calls {};

    Entity::EventCallbackData login {};
    login.SubscriptionPtr = reinterpret_cast<uintptr_t>(&login_calls);
    login.HasExplicitResult = true;
    login.Callback = [&](FuncCallData&) {
        login_calls++;
        candidate->SetViewMap(map, mpos {20, 20}, 5, nullptr);
        CHECK(map->GetSpectatorPlayersForSend().size() == 1);
        return Entity::EventResult::StopChain;
    };

    server->OnPlayerLogin.Subscribe(std::move(login));
    auto unsubscribe {scope_exit([&]() noexcept { server->OnPlayerLogin.Unsubscribe(reinterpret_cast<uintptr_t>(&login_calls)); })};

    if (temporary) {
        CHECK_THROWS_AS(server->LoginPlayerToTempSession(candidate), GenericException);
    }
    else {
        CHECK_THROWS_AS(server->LoginPlayerToNewRecord(candidate), GenericException);
    }

    CHECK(login_calls == 1);
    CHECK(candidate->IsDestroyed());
    CHECK(map->GetSpectatorPlayersForSend().empty());
    CHECK(server->EntityMngr.GetPlayersCount() == 0);
}

// The handlers of a logout may wait, so a login of the same player may come before the logout has ended it
TEST_CASE("PlayerThatIsLoggingOutIsNotTakenOver", "[player][admission]")
{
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

    auto player {EntityLifecycleTests::CreateLoggedPlayer(server, "LeavingSession").hold_ref()};
    ident_t player_id {player->GetId()};
    auto early_candidate {CreatePreparedNotLoggedInPlayer(server, "EarlyReturn").hold_ref()};
    auto early_connection {early_candidate->HoldConnection()};
    auto player_connection {player->HoldConnection()};

    size_t logout_calls {0};
    string refusal {};

    Entity::EventCallbackData logout {};
    logout.SubscriptionPtr = reinterpret_cast<uintptr_t>(&logout_calls);
    logout.Callback = [&](FuncCallData&) {
        logout_calls++;

        ScopedSyncContext login_context {};
        login_context.GetContext().SyncEntities(vector<ptr<ServerEntity>> {player, early_candidate});

        try {
            ignore_unused(server->LoginPlayerToExistentRecord(early_candidate, player_id));
        }
        catch (const GenericException& ex) {
            refusal = ex.what();
        }

        return Entity::EventResult::ContinueChain;
    };

    server->OnPlayerLogout.Subscribe(std::move(logout));
    auto unsubscribe {scope_exit([&]() noexcept { server->OnPlayerLogout.Unsubscribe(reinterpret_cast<uintptr_t>(&logout_calls)); })};

    player_connection->HardDisconnect(DisconnectReason::ScriptRequest);
    REQUIRE(EntityLifecycleTests::WaitForUnlockedServerCondition(server, locked, [&]() { return player->IsDestroyed(); }, std::chrono::milliseconds {10000}));

    CHECK(logout_calls == 1);
    CHECK(refusal.find("logging out") != string::npos);
    CHECK(player->HoldConnection() == player_connection);
    CHECK(early_candidate->IsDestroyed());
    CHECK(early_connection->IsHardDisconnected());
    CHECK_FALSE(server->EntityMngr.GetPlayer(player_id));

    // The next attempt finds the record
    auto candidate {CreatePreparedNotLoggedInPlayer(server, "Return").hold_ref()};
    auto returned {server->LoginPlayerToExistentRecord(candidate, player_id)};
    CHECK(returned == candidate);
    CHECK(returned->GetId() == player_id);
    CHECK(returned->GetLoggedIn());
}

TEST_CASE("PlayersLearnOfTheServerShutdown", "[player][admission]")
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
    REQUIRE(EntityLifecycleTests::WaitForStart(server).empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    bool locked {true};
    auto unlock {scope_exit([&]() noexcept {
        if (locked) {
            safe_call([&server] { server->Unlock(); });
        }
    })};

    auto player {EntityLifecycleTests::CreateLoggedPlayer(server, "PlayingSession").hold_ref()};
    auto waiting_player {CreatePreparedNotLoggedInPlayer(server, "WaitingSession").hold_ref()};
    auto cr {server->CreateCritter(server->Hashes.to_hashed_string("TestCritter"), true).hold_ref()};
    server->SwitchPlayerCritter(player, cr);
    auto player_connection {player->HoldConnection()};
    auto waiting_connection {waiting_player->HoldConnection()};

    server->Unlock();
    locked = false;
    server->Shutdown();

    CHECK(player->IsDestroyed());
    CHECK(waiting_player->IsDestroyed());
    CHECK(cr->IsDestroyed());
    CHECK(player_connection->GetDisconnectReason() == DisconnectReason::ServerShutdown);
    CHECK(waiting_connection->GetDisconnectReason() == DisconnectReason::ServerShutdown);
}

TEST_CASE("PlayerAndCritterAreLinkedOrPartedWhenAHandlerFails", "[player][lifetime]")
{
    bool is_failing {true};
    int32_t failures {};
    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    REQUIRE(EntityLifecycleTests::WaitForStart(server).empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto player {EntityLifecycleTests::CreateLoggedPlayer(server, "LinkedSession")};
    auto cr {server->CreateCritter(server->Hashes.to_hashed_string("TestCritter"), true)};

    player->GetPropertyControlledCritterId()->AddPostSetter([&is_failing, &failures](nptr<Entity>, ptr<const Property>) {
        if (is_failing) {
            failures++;
            throw GenericException("Deliberate failure of a link handler");
        }
    });

    CHECK_NOTHROW(server->SwitchPlayerCritter(player, cr));
    CHECK(failures == 1);
    CHECK(player->GetControlledCritter() == cr);
    CHECK(cr->GetPlayer() == player);
    CHECK_FALSE(cr->GetIsPlayerOffline());

    CHECK_NOTHROW(server->SwitchPlayerCritter(player, nullptr));
    CHECK(failures == 2);
    CHECK_FALSE(static_cast<bool>(player->GetControlledCritter()));
    CHECK_FALSE(static_cast<bool>(cr->GetPlayer()));
    CHECK(cr->GetIsPlayerOffline());

    is_failing = false;

    CHECK_NOTHROW(server->SwitchPlayerCritter(player, cr));
    CHECK(player->GetControlledCritter() == cr);
    CHECK_NOTHROW(server->SwitchPlayerCritter(player, nullptr));
    CHECK_FALSE(static_cast<bool>(cr->GetPlayer()));

    cr->UnmarkIsForPlayer();
    server->CrMngr.DestroyCritter(cr);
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

// Whoever sends may be in the middle of its work, so the player leaves later, through the job that owns the connection
TEST_CASE("PlayerWithABrokenOutputIsDisconnectedByItsOwnJob", "[player][lifetime]")
{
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

    std::atomic_int reports {};
    auto prev_callback {exceptions::get_callback()};
    exceptions::set_callback([&reports](string_view message, const stack_trace::catched_data&, bool) {
        if (message.find("Test transport is broken") != string_view::npos) {
            reports.fetch_add(1);
        }
    });
    auto restore_callback {scope_exit([prev = std::move(prev_callback)]() mutable noexcept { exceptions::set_callback(std::move(prev)); })};

    auto transport {safe_alloc::make_shared<TestNetworkConnection>(server->Settings)};
    auto player {EntityLifecycleTests::CreateLoggedPlayer(server, transport, "BrokenOutput").hold_ref()};
    auto connection {player->HoldConnection()};
    auto loc {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("TestLocation"), vector<hstring> {server->Hashes.to_hashed_string("TestMap")})};
    ptr<Map> map {loc->GetMaps().front()};
    auto cr {server->CreateCritter(server->Hashes.to_hashed_string("TestCritter"), true).hold_ref()};
    server->SwitchPlayerCritter(player, cr);

    transport->Break();
    CHECK_NOTHROW(server->MapMngr.TransferToMap(cr, map, mpos {20, 20}, mdir {}, std::nullopt));
    CHECK(map->GetCritter(cr->GetId()) == cr);
    CHECK(cr->GetPlayer() == player);
    CHECK_FALSE(connection->IsHardDisconnected());
    CHECK(reports.load() == 1);

    REQUIRE(EntityLifecycleTests::WaitForUnlockedServerCondition(server, locked, [&]() { return player->IsDestroyed(); }, std::chrono::milliseconds {10000}));
    CHECK(connection->IsHardDisconnected());
    CHECK(connection->GetDisconnectReason() == DisconnectReason::ProtocolError);
    CHECK(reports.load() == 1);
    CHECK(map->GetCritter(cr->GetId()) == cr);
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

    SECTION("PropertyCallbackCannotRelocateTheCritter")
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

        CHECK_NOTHROW(Server_Critter_ReleaseExplicitPersistence(cr, map));
        CHECK_FALSE(cr->IsExplicitlyPersistent());
        CHECK(cr->GetMapId() == map->GetId());
        CHECK(map->GetCritter(cr_id) == cr);
        CHECK_FALSE(destination->GetCritter(cr_id));
        CHECK(cr->IsPersistent());
        CHECK(item->IsPersistent());
        CHECK(server->DbStorage.Valid(hash("Critters"), cr_id));
    }

    SECTION("PropertyCallbackCannotDestroyTheCritter")
    {
        server->EntityMngr.MakePersistent(loc, true, true);
        server->EntityMngr.MakePersistent(cr, true, true);
        auto prop {cr->GetProperties()->GetRegistrar()->FindProperty("ExplicitlyPersistent")};
        REQUIRE(prop);
        prop->AddPostSetter([cr_id, server_ptr = server.as_ptr()](nptr<Entity> entity, ptr<const Property>) mutable {
            if (entity->GetId() == cr_id) {
                auto body {entity.dyn_cast<Critter>()};
                REQUIRE(body);
                server_ptr->CrMngr.DestroyCritter(body);
            }
        });

        CHECK_NOTHROW(Server_Critter_ReleaseExplicitPersistence(cr, map));
        CHECK_FALSE(cr->IsDestroying());
        CHECK_FALSE(cr->IsExplicitlyPersistent());
        CHECK(cr->IsPersistent());
        CHECK(map->GetCritter(cr_id) == cr);
        CHECK(server->DbStorage.Valid(hash("Critters"), cr_id));
        CHECK(server->DbStorage.Valid(hash("Items"), item_id));
    }

    SECTION("PropertyCallbackCannotDestroyTheCurrentMap")
    {
        server->EntityMngr.MakePersistent(loc, true, true);
        server->EntityMngr.MakePersistent(cr, true, true);
        ident_t map_id {map->GetId()};
        auto prop {cr->GetProperties()->GetRegistrar()->FindProperty("ExplicitlyPersistent")};
        REQUIRE(prop);
        prop->AddPostSetter([cr_id, map, server_ptr = server.as_ptr()](nptr<Entity> entity, ptr<const Property>) mutable {
            if (entity->GetId() == cr_id) {
                server_ptr->MapMngr.DestroyMap(map);
            }
        });

        CHECK_NOTHROW(Server_Critter_ReleaseExplicitPersistence(cr, map));
        CHECK_FALSE(map->IsDestroying());
        CHECK_FALSE(cr->IsDestroying());
        CHECK(server->EntityMngr.GetMap(map_id) == map);
        CHECK(map->GetCritter(cr_id) == cr);
        CHECK(cr->IsPersistent());
        CHECK(server->DbStorage.Valid(hash("Critters"), cr_id));
        CHECK(server->DbStorage.Valid(hash("Items"), item_id));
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

TEST_CASE("PropertyReactionThatDestroysItsCritterIsTheLastOne", "[entity][lifetime]")
{
    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    REQUIRE(EntityLifecycleTests::WaitForStart(server).empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto cr {server->CreateCritter(server->Hashes.to_hashed_string("TestCritter"), false).hold_ref()};
    ident_t cr_id {cr->GetId()};
    auto prop {cr->GetPropertyScaleFactor()};
    int32_t destroying_calls {};
    int32_t later_calls {};

    // A later registration runs first, so the reaction that destroys the critter stands before the counting one
    prop->AddPostSetter([&later_calls](nptr<Entity>, ptr<const Property>) { later_calls++; });
    prop->AddPostSetter([&destroying_calls, server_ptr = server.as_ptr()](nptr<Entity> entity, ptr<const Property>) mutable {
        auto body {entity.dyn_cast<Critter>()};
        REQUIRE(body);
        destroying_calls++;
        server_ptr->CrMngr.DestroyCritter(body);
    });

    // A script writes a property without the ban on world changes that the engine puts around its own writes
    CHECK_NOTHROW(cr->SetValueAsInt(prop, 700));
    CHECK(cr->IsDestroyed());
    CHECK_FALSE(server->EntityMngr.GetCritter(cr_id));
    CHECK(cr->GetScaleFactor() == 700);
    CHECK(destroying_calls == 1);
    CHECK(later_calls == 0);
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
        BakerTests::OverrideSetting(settings.DataBase.Storage, storage_option);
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
        BakerTests::OverrideSetting(settings.DataBase.Storage, storage_option);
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

TEST_CASE("MakePersistentPropertyCallbackCannotDestroyEntities", "[persistence][entity]")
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

    auto prop {cr->GetProperties()->GetRegistrar()->FindProperty("ExplicitlyPersistent")};
    REQUIRE(prop);
    bool callback_fired {false};

    SECTION("DestroyingTheCritterIsRefused")
    {
        prop->AddPostSetter([cr_id, &callback_fired, server_ptr = server.as_ptr()](nptr<Entity> entity, ptr<const Property>) mutable {
            if (entity->GetId() == cr_id) {
                auto body {entity.dyn_cast<Critter>()};
                REQUIRE(body);
                callback_fired = true;
                server_ptr->CrMngr.DestroyCritter(body);
            }
        });

        CHECK_NOTHROW(server->EntityMngr.MakePersistent(cr, persistent, true));
        CHECK(callback_fired);
        CHECK_FALSE(cr->IsDestroying());
        CHECK(map->GetCritter(cr_id) == cr);
        CHECK(cr->IsPersistent() == persistent);
        CHECK(server->DbStorage.Valid(hash("Critters"), cr_id) == persistent);
        CHECK(server->DbStorage.Valid(hash("Items"), item_id) == persistent);
    }

    SECTION("DestroyingTheCurrentMapIsRefused")
    {
        prop->AddPostSetter([cr_id, map, &callback_fired, server_ptr = server.as_ptr()](nptr<Entity> entity, ptr<const Property>) mutable {
            if (entity->GetId() == cr_id) {
                callback_fired = true;
                server_ptr->MapMngr.DestroyMap(map);
            }
        });

        CHECK_NOTHROW(server->EntityMngr.MakePersistent(cr, persistent, true));
        CHECK(callback_fired);
        CHECK_FALSE(map->IsDestroying());
        CHECK_FALSE(cr->IsDestroying());
        CHECK(server->EntityMngr.GetMap(map_id) == map);
        CHECK(map->GetCritter(cr_id) == cr);
        CHECK(server->DbStorage.Valid(hash("Critters"), cr_id) == persistent);
        CHECK(server->DbStorage.Valid(hash("Items"), item_id) == persistent);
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

    CHECK(failure.find("Cannot change the explicit persistence of an entity that is being destroyed") != string::npos);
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

// Runs an action when the handler that holds it goes
class DroppedHandlerAction final
{
public:
    explicit DroppedHandlerAction(function<void()> action) :
        _action {std::move(action)}
    {
    }
    DroppedHandlerAction(const DroppedHandlerAction&) = delete;
    DroppedHandlerAction(DroppedHandlerAction&&) noexcept = delete;
    auto operator=(const DroppedHandlerAction&) = delete;
    auto operator=(DroppedHandlerAction&&) noexcept = delete;
    ~DroppedHandlerAction()
    {
        safe_call([this] { _action(); });
    }

private:
    function<void()> _action;
};

// What a handler holds goes with it and may use the handler list again, so the list is not locked by then
TEST_CASE("DroppedEventHandlerMaySubscribeAgain", "[events][lifetime]")
{
    auto settings {EntityLifecycleTests::MakeSettings()};
    auto server {EntityLifecycleTests::MakeServerEngine(settings)};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};
    REQUIRE(EntityLifecycleTests::WaitForStart(server).empty());
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    auto cr {server->CreateCritter(server->Hashes.to_hashed_string("TestCritter"), false).hold_ref()};
    int32_t calls {};
    bool is_refused {};

    auto make_handler {[&calls](shared_ptr<DroppedHandlerAction> action) {
        Entity::EventCallbackData handler {};
        handler.Callback = [&calls, action = std::move(action)](FuncCallData&) {
            calls++;
            return Entity::EventResult::ContinueChain;
        };
        return handler;
    }};

    cr->OnFinish.Subscribe(make_handler(safe_alloc::make_shared<DroppedHandlerAction>([&] {
        try {
            cr->OnFinish.Subscribe(make_handler({}));
        }
        catch (const BaseEngineException&) {
            is_refused = true;
        }
    })));

    SECTION("OneEvent")
    {
        cr->OnFinish.UnsubscribeAll();
        CHECK_FALSE(is_refused);
        CHECK(cr->OnFinish.Fire() == Entity::EventResult::ContinueChain);
        CHECK(calls == 1);
        server->CrMngr.DestroyCritter(cr);
    }

    SECTION("AllEvents")
    {
        cr->UnsubscribeAllEvents();
        CHECK_FALSE(is_refused);
        CHECK(cr->OnFinish.Fire() == Entity::EventResult::ContinueChain);
        CHECK(calls == 1);
        server->CrMngr.DestroyCritter(cr);
    }

    SECTION("EndOfTheEntity")
    {
        server->CrMngr.DestroyCritter(cr);
        CHECK(is_refused);
    }

    CHECK(cr->IsDestroyed());
    CHECK_FALSE(cr->HasEventCallbacks("OnFinish"));
}

// A handler list has a lock of its own, so subscribing needs no lock of the entity and no pause of the threads that fire
TEST_CASE("EngineEventHandlersChangeWhileOtherThreadsFire", "[events]")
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

    constexpr int32_t fire_threads {4};
    constexpr int32_t rounds {2000};
    std::atomic_int32_t permanent_calls {};
    std::atomic_int32_t temporary_calls {};
    std::atomic_int32_t bad_results {};

    auto make_callback {[](std::atomic_int32_t& counter, uintptr_t subscription) {
        Entity::EventCallbackData callback {};
        callback.Callback = [&counter](FuncCallData&) FO_DEFERRED {
            counter.fetch_add(1);
            return Entity::EventResult::ContinueChain;
        };
        callback.SubscriptionPtr = subscription;
        return callback;
    }};

    // Server events fire only inside a context
    ScopedSyncContext sync_ctx {};

    // The fire caches the list it finds, so the list has to outlive every removal of handlers
    CHECK(server->OnFinish.Fire() == Entity::EventResult::ContinueChain);
    server->UnsubscribeAllEvents();
    server->OnFinish.Subscribe(make_callback(permanent_calls, 1));
    CHECK(server->OnFinish.Fire() == Entity::EventResult::ContinueChain);
    CHECK(permanent_calls == 1);

    vector<std::thread> threads {};

    for (int32_t i {0}; i < fire_threads; i++) {
        threads.emplace_back([&]() FO_DEFERRED {
            ScopedSyncContext thread_ctx {};

            for (int32_t round {0}; round < rounds; round++) {
                if (server->OnFinish.Fire() != Entity::EventResult::ContinueChain) {
                    bad_results.fetch_add(1);
                }
            }
        });
    }

    for (int32_t round {0}; round < rounds; round++) {
        server->OnFinish.Subscribe(make_callback(temporary_calls, 2));
        server->OnFinish.Unsubscribe(2);
    }

    for (std::thread& thread : threads) {
        thread.join();
    }

    CHECK(bad_results == 0);
    CHECK(permanent_calls == 1 + fire_threads * rounds);

    int32_t temporary_before {temporary_calls};
    server->OnFinish.UnsubscribeAll();
    CHECK(server->OnFinish.Fire() == Entity::EventResult::ContinueChain);
    CHECK(temporary_calls == temporary_before);
    CHECK(permanent_calls == 1 + fire_threads * rounds);
}

// The properties of the engine and the entities it holds have one protector, the Game lock
TEST_CASE("EngineDataAccessRequiresGameLock", "[server][threading]")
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

    CHECK_THROWS_WITH(server->ValidateAccess(), Catch::Matchers::ContainsSubstring("without the Game lock"));

    {
        server->LockForPropertyAccessShared();
        auto unlock {scope_exit([&server]() noexcept { server->UnlockForPropertyAccessShared(); })};

        CHECK_NOTHROW(server->ValidateAccess());

        bool other_thread_refused {};
        std::thread other_thread {[&]() FO_DEFERRED {
            try {
                server->ValidateAccess();
            }
            catch (const ScriptException&) {
                other_thread_refused = true;
            }
        }};
        other_thread.join();
        CHECK(other_thread_refused);
    }

    CHECK_THROWS(server->ValidateAccess());

    {
        server->LockForPropertyAccess();
        auto unlock {scope_exit([&server]() noexcept { server->UnlockForPropertyAccess(); })};

        CHECK_NOTHROW(server->ValidateAccess());
    }

    // The whole world includes the engine itself
    bool covered_in_quiescence {};
    CHECK(server->RunInQuiescence(timespan {std::chrono::seconds {10}}, [&](const ServerQuiescenceState&) {
        CHECK_NOTHROW(server->ValidateAccess());
        covered_in_quiescence = true;
    }));
    CHECK(covered_in_quiescence);
    CHECK_THROWS(server->ValidateAccess());

    // Prototypes are read by every thread, so a script write to them is refused where it takes the lock
    auto proto {server->GetProtoCritter(server->Hashes.to_hashed_string("TestCritter"))};
    REQUIRE(proto);
    ptr<ProtoCritter> script_proto {&const_cast<ProtoCritter&>(*proto)};
    CHECK_THROWS_AS(script_proto->LockForPropertyAccess(), ScriptException);
    CHECK_NOTHROW(script_proto->LockForPropertyAccessShared());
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
