// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "EntitySync.h"
#include "PropertiesSerializer.h"
#include "Server.h"
#include "Test_BakerHelpers.h"

FO_BEGIN_NAMESPACE

static auto MakeEntityLoadingSettings() -> GlobalSettings
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedServerSettings(settings);
    BakerTests::OverrideSetting(settings.Server.DbStorage, string {"Memory"});
    BakerTests::OverrideSetting(settings.Server.WriteHealthFile, false);
    BakerTests::OverrideSetting(settings.Server.WorkerThreads, int32_t {1});
    BakerTests::OverrideSetting(settings.Common.Packaged, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
    return settings;
}

static auto MakeEntityLoadingResources() -> FileSystem
{
    // Exercise critter, singleton and nested holder persistence with the same custom entity types
    vector<uint8_t> metadata {BakerTests::MakeMetadataBlob({
        {"Entity", {{"LoadingRecord"}, {"LoadingChild"}, {"LoadingProtoRecord", "HasProtos"}}},
        {"EntityHolder",
            {
                {"Server", "Critter", "LoadingProtoRecord", "HeldProtoRecords", "Persistent"},
                {"Server", "Critter", "LoadingRecord", "HeldRecords", "Persistent"},
                {"Server", "Game", "LoadingRecord", "PersistentRecords", "Persistent"},
                {"Server", "Game", "LoadingRecord", "TemporaryRecords"},
                {"Server", "Game", "LoadingProtoRecord", "GameProtoRecords", "Persistent"},
                {"Server", "LoadingRecord", "LoadingChild", "NestedRecords", "Persistent"},
            }},
        {"MigrationRule", {{"Proto", "LoadingProtoRecord", "Remove", "RetiredProtoRecord"}}},
    })};
    auto compiler_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("EntityLoadingCompiler")};
    compiler_source->AddFile("Metadata.fometa-server", metadata);

    FileSystem compiler_resources {};
    compiler_resources.AddCustomSource(std::move(compiler_source));
    BakerServerEngine proto_engine {compiler_resources};

    auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("EntityLoadingRuntime")};
    source->AddFile("Metadata.fometa-server", metadata);
#if FO_ANGELSCRIPT_SCRIPTING
    source->AddFile("EntityLoading.fos-bin-server", BakerTests::CompileInlineScripts(&proto_engine, "EntityLoadingScripts", {{"Scripts/EntityLoading.fos", "void EntityLoadingFixtureEntry() {}"}}, [](string_view message) { FAIL(message); }));
#endif
    source->AddFile("LoadingCritter.fopro-bin-server", BakerTests::MakeSingleProtoResourceBlob<ProtoCritter>(proto_engine, proto_engine.Hashes.to_hashed_string("Critter"), "LoadingCritter"));
    source->AddFile("LoadingItem.fopro-bin-server", BakerTests::MakeSingleProtoResourceBlob<ProtoItem>(proto_engine, proto_engine.Hashes.to_hashed_string("Item"), "LoadingItem"));
    source->AddFile("LoadingProtoRecord.fopro-bin-server", BakerTests::MakeSingleProtoResourceBlob<ProtoCustomEntity>(proto_engine, proto_engine.Hashes.to_hashed_string("LoadingProtoRecord"), "LoadingProtoRecordOne"));

    FileSystem resources {};
    resources.AddCustomSource(std::move(source));
    return resources;
}

static auto WaitForEntityLoadingStartup(ptr<ServerEngine> server) -> bool
{
    nanotime deadline {nanotime::now() + std::chrono::seconds {30}};

    while (nanotime::now() < deadline) {
        if (server->IsStartingError()) {
            return false;
        }
        if (server->IsStarted()) {
            return true;
        }

        coarse_sleep(std::chrono::milliseconds {10});
    }

    return false;
}

static auto CollectItemIds(const vector<ptr<Item>>& items) -> vector<ident_t>
{
    return vec_transform(items, [](ptr<Item> item) -> ident_t { return item->GetId(); });
}

static auto CollectCustomEntityIds(ptr<Entity> holder, hstring entry) -> vector<ident_t>
{
    auto inner_entities {holder->GetInnerEntities(entry)};

    if (!inner_entities) {
        return {};
    }

    return vec_transform(*inner_entities, [](auto&& entity) -> ident_t { return require_refcount_ptr(entity.template dyn_cast<const CustomEntity>())->GetId(); });
}

static void DiscardLoadedCritter(ptr<ServerEngine> server, ptr<Critter> cr)
{
    if (cr->GetRawOffMapGroup()) {
        server->MapMngr.RemoveCritterFromMap(cr, nullptr);
    }

    server->EntityMngr.ForgetEntity(cr);
}

#define MAKE_ENTITY_LOADING_SERVER() \
    GlobalSettings settings {MakeEntityLoadingSettings()}; \
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, MakeEntityLoadingResources())}; \
    auto shutdown {scope_exit([&server]() noexcept { \
        safe_call([&server] { \
            if (server->IsStarted()) { \
                server->Shutdown(); \
            } \
        }); \
    })}; \
    REQUIRE(WaitForEntityLoadingStartup(server)); \
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}})); \
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })}; \
    hstring critter_pid {server->Hashes.to_hashed_string("LoadingCritter")}; \
    hstring item_pid {server->Hashes.to_hashed_string("LoadingItem")}; \
    hstring record_type {server->Hashes.to_hashed_string("LoadingRecord")}; \
    hstring record_entry {server->Hashes.to_hashed_string("HeldRecords")}; \
    ignore_unused(critter_pid, item_pid, record_type, record_entry)

TEST_CASE("ServerNonPersistentInventoryItemDoesNotLeaveRestoreDependency", "[server][entity][database]")
{
    MAKE_ENTITY_LOADING_SERVER();

    auto cr {server->CreateCritter(critter_pid, true)};
    server->EntityMngr.MakePersistent(cr, true, true);
    auto kept {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), false)};
    auto temporary {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), false)};
    ident_t kept_id {kept->GetId()};
    ident_t temporary_id {temporary->GetId()};
    ident_t cr_id {cr->GetId()};
    server->EntityMngr.MakePersistent(temporary, false, true);
    server->DbStorage.WaitCommitChanges();

    CHECK_FALSE(temporary->IsPersistent());
    CHECK(server->DbStorage.Get(server->Hashes.to_hashed_string("Items"), temporary_id).Empty());
    CHECK(cr->GetInvItem(temporary_id) == temporary);
    CHECK(cr->GetItemIds() == vector<ident_t> {kept_id});

    auto cr_doc {server->DbStorage.Get(server->Hashes.to_hashed_string("Critters"), cr_id)};
    REQUIRE_FALSE(cr_doc.Empty());
    const auto& saved_ids {cr_doc["ItemIds"].AsArray()};
    CHECK(saved_ids.Size() == 1);

    REQUIRE_NOTHROW(server->CrMngr.RemoveItemFromCritter(cr, temporary, false));
    CHECK(temporary->GetOwnership() == ItemOwnership::Nowhere);
    server->ItemMngr.DestroyItem(temporary);

    server->UnloadCritter(cr);
    auto result {EntityLoadResult::NotFound};
    auto loaded {server->EntityMngr.LoadCritter(cr_id, false, nullptr, result)};
    REQUIRE(loaded);
    CHECK(result == EntityLoadResult::Loaded);
    CHECK(CollectItemIds(loaded->GetInvItems()) == vector<ident_t> {kept_id});
}

TEST_CASE("ServerNonPersistentContainerItemDoesNotLeaveRestoreDependency", "[server][entity][database]")
{
    MAKE_ENTITY_LOADING_SERVER();

    auto cr {server->CreateCritter(critter_pid, true)};
    server->EntityMngr.MakePersistent(cr, true, true);
    auto bag {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), false)};
    auto kept {bag->AddItemToContainer(server->ItemMngr.CreateItem(item_pid, nullptr), {})};
    auto temporary {bag->AddItemToContainer(server->ItemMngr.CreateItem(item_pid, nullptr), {})};
    ident_t cr_id {cr->GetId()};
    ident_t bag_id {bag->GetId()};
    ident_t kept_id {kept->GetId()};
    ident_t temporary_id {temporary->GetId()};
    server->EntityMngr.MakePersistent(temporary, false, true);
    server->DbStorage.WaitCommitChanges();

    CHECK_FALSE(temporary->IsPersistent());
    CHECK(server->DbStorage.Get(server->Hashes.to_hashed_string("Items"), temporary_id).Empty());
    CHECK(CollectItemIds(bag->GetAllInnerItems()) == vector<ident_t> {kept_id, temporary_id});
    CHECK(bag->GetInnerItemIds() == vector<ident_t> {kept_id});
    auto bag_doc {server->DbStorage.Get(server->Hashes.to_hashed_string("Items"), bag_id)};
    REQUIRE_FALSE(bag_doc.Empty());
    CHECK(bag_doc["InnerItemIds"].AsArray().Size() == 1);

    REQUIRE_NOTHROW(bag->RemoveItemFromContainer(temporary));
    CHECK(temporary->GetOwnership() == ItemOwnership::Nowhere);
    server->ItemMngr.DestroyItem(temporary);
    server->UnloadCritter(cr);
    auto result {EntityLoadResult::NotFound};
    auto loaded {server->EntityMngr.LoadCritter(cr_id, false, nullptr, result)};
    REQUIRE(loaded);
    CHECK(result == EntityLoadResult::Loaded);
    auto loaded_bag {server->EntityMngr.GetItem(bag_id)};
    REQUIRE(loaded_bag);
    CHECK(CollectItemIds(loaded_bag->GetAllInnerItems()) == vector<ident_t> {kept_id});
}

// A restore index lists exactly the items with their own records: demotion of the holder or of one item unlinks them,
// and a later promotion of the holder lists every item it promotes
TEST_CASE("ServerHolderDemotionAndPromotionKeepItemRestoreIndexConsistent", "[server][entity][database]")
{
    MAKE_ENTITY_LOADING_SERVER();

    auto cr {server->CreateCritter(critter_pid, true)};
    server->EntityMngr.MakePersistent(cr, true, true);
    auto kept {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), false)};
    auto temporary {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), false)};
    ident_t cr_id {cr->GetId()};
    ident_t kept_id {kept->GetId()};
    ident_t temporary_id {temporary->GetId()};
    hstring critters_collection {server->Hashes.to_hashed_string("Critters")};
    hstring items_collection {server->Hashes.to_hashed_string("Items")};

    server->EntityMngr.MakePersistent(temporary, false, true);
    REQUIRE(cr->GetItemIds() == vector<ident_t> {kept_id});

    server->EntityMngr.MakePersistent(cr, false, true);
    server->DbStorage.WaitCommitChanges();

    CHECK_FALSE(cr->IsPersistent());
    CHECK_FALSE(kept->IsPersistent());
    CHECK(server->DbStorage.Get(critters_collection, cr_id).Empty());
    CHECK(server->DbStorage.Get(items_collection, kept_id).Empty());
    CHECK(cr->GetItemIds().empty());

    server->EntityMngr.MakePersistent(cr, true, true);
    server->DbStorage.WaitCommitChanges();

    CHECK(kept->IsPersistent());
    CHECK(temporary->IsPersistent());
    CHECK(cr->GetItemIds() == vector<ident_t> {kept_id, temporary_id});
    auto cr_doc {server->DbStorage.Get(critters_collection, cr_id)};
    REQUIRE_FALSE(cr_doc.Empty());
    CHECK(cr_doc["ItemIds"].AsArray().Size() == 2);
    CHECK_FALSE(server->DbStorage.Get(items_collection, kept_id).Empty());
    CHECK_FALSE(server->DbStorage.Get(items_collection, temporary_id).Empty());

    server->UnloadCritter(cr);
    auto result {EntityLoadResult::NotFound};
    auto loaded {server->EntityMngr.LoadCritter(cr_id, false, nullptr, result)};
    REQUIRE(loaded);
    CHECK(result == EntityLoadResult::Loaded);
    CHECK(CollectItemIds(loaded->GetInvItems()) == vector<ident_t> {kept_id, temporary_id});
}

// A custom entity demoted from a persistent entry leaves its holder's restore index, and ordinary destruction finds it unlisted
TEST_CASE("ServerNonPersistentCustomEntityDoesNotLeaveRestoreDependency", "[server][entity][database]")
{
    MAKE_ENTITY_LOADING_SERVER();

    auto cr {server->CreateCritter(critter_pid, true)};
    server->EntityMngr.MakePersistent(cr, true, true);
    auto kept {server->EntityMngr.CreateCustomInnerEntity(cr, record_entry, {})};
    auto temporary {server->EntityMngr.CreateCustomInnerEntity(cr, record_entry, {})};
    ident_t cr_id {cr->GetId()};
    ident_t kept_id {kept->GetId()};
    ident_t temporary_id {temporary->GetId()};
    hstring records_collection {server->Hashes.to_hashed_string("LoadingRecords")};
    auto holder_prop {server->GetEntityHolderIdsProp(cr, record_entry)};
    REQUIRE(temporary->IsPersistent());

    server->EntityMngr.MakePersistent(temporary, false, true);
    server->DbStorage.WaitCommitChanges();

    CHECK_FALSE(temporary->IsPersistent());
    CHECK_FALSE(temporary->IsExplicitlyPersistent());
    auto nested_prop {server->GetEntityHolderIdsProp(temporary, server->Hashes.to_hashed_string("NestedRecords"))};
    CHECK(temporary->GetProperties()->GetValueFast<vector<ident_t>>(nested_prop.get()).empty());
    CHECK(server->DbStorage.Get(records_collection, temporary_id).Empty());
    CHECK(CollectCustomEntityIds(cr, record_entry) == vector<ident_t> {kept_id, temporary_id});
    CHECK(cr->GetProperties()->GetValueFast<vector<ident_t>>(holder_prop.get()) == vector<ident_t> {kept_id});

    REQUIRE_NOTHROW(server->EntityMngr.DestroyCustomEntity(temporary));
    server->UnloadCritter(cr);
    auto result {EntityLoadResult::NotFound};
    auto loaded {server->EntityMngr.LoadCritter(cr_id, false, nullptr, result)};
    REQUIRE(loaded);
    CHECK(result == EntityLoadResult::Loaded);
    CHECK(CollectCustomEntityIds(loaded, record_entry) == vector<ident_t> {kept_id});
    DiscardLoadedCritter(server, loaded);
}

// The engine singleton holds custom entities without a parent link, and its persistent entries follow the same rule
TEST_CASE("ServerNonPersistentGameHeldEntityDoesNotLeaveRestoreDependency", "[server][entity][database]")
{
    MAKE_ENTITY_LOADING_SERVER();
    auto ctx {server->RequireCurrentSyncContext()};
    auto engine_lock {server->GetEntityLock()};
    ctx->LockSingleton(engine_lock);
    auto unlock_singleton {scope_exit([&]() noexcept { safe_call([&] { ctx->UnlockSingleton(engine_lock); }); })};

    hstring records_collection {server->Hashes.to_hashed_string("LoadingRecords")};
    hstring game_entry {server->Hashes.to_hashed_string("PersistentRecords")};
    auto game_record {server->EntityMngr.CreateCustomInnerEntity(server, game_entry, {})};
    ident_t game_record_id {game_record->GetId()};
    auto game_prop {server->GetEntityHolderIdsProp(server, game_entry)};
    REQUIRE(game_record->IsPersistent());
    REQUIRE(server->GetProperties()->GetValueFast<vector<ident_t>>(game_prop.get()) == vector<ident_t> {game_record_id});

    server->EntityMngr.MakePersistent(game_record, false, true);
    server->DbStorage.WaitCommitChanges();

    CHECK_FALSE(game_record->IsExplicitlyPersistent());
    CHECK(server->DbStorage.Get(records_collection, game_record_id).Empty());
    CHECK(server->GetProperties()->GetValueFast<vector<ident_t>>(game_prop.get()).empty());

    server->EntityMngr.MakePersistent(game_record, true, true);
    server->DbStorage.WaitCommitChanges();

    CHECK(game_record->IsExplicitlyPersistent());
    CHECK_FALSE(server->DbStorage.Get(records_collection, game_record_id).Empty());
    CHECK(server->GetProperties()->GetValueFast<vector<ident_t>>(game_prop.get()) == vector<ident_t> {game_record_id});
    REQUIRE_NOTHROW(server->EntityMngr.DestroyCustomEntity(game_record));
    CHECK(server->GetProperties()->GetValueFast<vector<ident_t>>(game_prop.get()).empty());
}

TEST_CASE("ServerItemPersistenceRejectsUncoveredHolderBeforeMutation", "[server][entity][database][sync]")
{
    GlobalSettings settings {MakeEntityLoadingSettings()};
    BakerTests::OverrideSetting(settings.Server.WorkerThreads, int32_t {2});
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, MakeEntityLoadingResources())};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};
    REQUIRE(WaitForEntityLoadingStartup(server));

    bool requested {false};
    SECTION("Demotion")
    {
    }
    SECTION("Promotion")
    {
        requested = true;
    }

    refcount_nptr<Critter> holder {};
    refcount_nptr<Item> held_item {};
    {
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
        auto cr {server->CreateCritter(server->Hashes.to_hashed_string("LoadingCritter"), true)};
        server->EntityMngr.MakePersistent(cr, true, true);
        auto item {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(server->Hashes.to_hashed_string("LoadingItem"), nullptr), false)};
        server->EntityMngr.MakePersistent(item, !requested, true);
        holder = cr.hold_ref();
        held_item = item.hold_ref();
    }
    REQUIRE(holder);
    REQUIRE(held_item);
    auto cr {require_refcount_ptr(holder)};
    auto item {require_refcount_ptr(held_item)};
    hstring items_collection {server->Hashes.to_hashed_string("Items")};

    server->RunScriptContext([&] {
        small_vector<ptr<ServerEntity>, 2> full_cover {cr, item};
        server->RequireCurrentSyncContext()->SyncEntities(full_cover);
        bool persistent_before {item->IsPersistent()};
        bool explicit_before {item->IsExplicitlyPersistent()};
        vector<ident_t> ids_before {cr->GetItemIds()};
        server->DbStorage.WaitCommitChanges();
        bool stored_before {!server->DbStorage.Get(items_collection, item->GetId()).Empty()};

        small_vector<ptr<ServerEntity>, 1> item_cover {item};
        server->RequireCurrentSyncContext()->Release();
        server->RequireCurrentSyncContext()->SyncEntities(item_cover);
        REQUIRE(IsEntityAccessValid(item));
        REQUIRE_FALSE(IsEntityAccessValid(cr));
        CHECK_THROWS_WITH(server->EntityMngr.MakePersistent(item, requested, true), Catch::Matchers::ContainsSubstring("Entity access without sync"));

        server->RequireCurrentSyncContext()->SyncEntities(full_cover);
        CHECK(item->IsPersistent() == persistent_before);
        CHECK(item->IsExplicitlyPersistent() == explicit_before);
        CHECK(cr->GetItemIds() == ids_before);
        server->DbStorage.WaitCommitChanges();
        CHECK(!server->DbStorage.Get(items_collection, item->GetId()).Empty() == stored_before);
    });
}

// A login restores the whole inventory tree, so the reads it costs must follow the depth of the tree, not its size
TEST_CASE("ServerLoadCritterReadsInventoryTreeOneRequestPerLevel", "[server][entity][database]")
{
    MAKE_ENTITY_LOADING_SERVER();

    constexpr size_t top_level_items {20};
    constexpr size_t second_level_items {10};
    constexpr size_t third_level_items {5};

    ptr<Critter> cr {server->CreateCritter(critter_pid, true)};
    vector<ident_t> top_level_ids {};

    for (size_t i {0}; i < top_level_items; i++) {
        ptr<Item> item {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), true)};
        top_level_ids.emplace_back(item->GetId());
    }

    auto outer {server->EntityMngr.GetItem(top_level_ids.front())};
    REQUIRE(outer);
    vector<ident_t> second_level_ids {};

    for (size_t i {0}; i < second_level_items; i++) {
        ptr<Item> inner {outer->AddItemToContainer(server->ItemMngr.CreateItem(item_pid, nullptr), {})};
        second_level_ids.emplace_back(inner->GetId());
    }

    auto middle {server->EntityMngr.GetItem(second_level_ids.back())};
    REQUIRE(middle);
    vector<ident_t> third_level_ids {};

    for (size_t i {0}; i < third_level_items; i++) {
        ptr<Item> inner {middle->AddItemToContainer(server->ItemMngr.CreateItem(item_pid, nullptr), {})};
        third_level_ids.emplace_back(inner->GetId());
    }

    server->EntityMngr.MakePersistent(cr, true, true);
    server->DbStorage.WaitCommitChanges();

    ident_t cr_id {cr->GetId()};
    server->UnloadCritter(cr);
    server->DbStorage.WaitCommitChanges();
    REQUIRE_FALSE(server->EntityMngr.GetItem(third_level_ids.front()));

    size_t requests_before {server->DbStorage.GetDbRequestsTotal()};
    auto result {EntityLoadResult::NotFound};
    auto loaded {server->EntityMngr.LoadCritter(cr_id, false, nullptr, result)};
    size_t requests_after {server->DbStorage.GetDbRequestsTotal()};

    REQUIRE(loaded);
    CHECK(result == EntityLoadResult::Loaded);

    // The critter, then one read per nesting level; a read per item would cost 36 here
    CHECK(requests_after - requests_before == 4);

    CHECK(loaded->GetItemIds() == top_level_ids);
    CHECK(CollectItemIds(loaded->GetInvItems()) == top_level_ids);

    auto loaded_outer {server->EntityMngr.GetItem(top_level_ids.front())};
    REQUIRE(loaded_outer);
    CHECK(loaded_outer->GetInnerItemIds() == second_level_ids);
    CHECK(CollectItemIds(loaded_outer->GetAllInnerItems()) == second_level_ids);

    auto loaded_middle {server->EntityMngr.GetItem(second_level_ids.back())};
    REQUIRE(loaded_middle);
    CHECK(loaded_middle->GetContainerId() == top_level_ids.front());
    CHECK(loaded_middle->GetInnerItemIds() == third_level_ids);
    CHECK(CollectItemIds(loaded_middle->GetAllInnerItems()) == third_level_ids);

    for (ident_t third_level_id : third_level_ids) {
        auto loaded_inner {server->EntityMngr.GetItem(third_level_id)};
        REQUIRE(loaded_inner);
        CHECK(loaded_inner->GetOwnership() == ItemOwnership::ItemContainer);
        CHECK(loaded_inner->GetContainerId() == second_level_ids.back());
    }

    DiscardLoadedCritter(server, loaded);
}

// A record that is missing deep in the inventory refuses the critter as a whole, and nothing in the database changes
TEST_CASE("ServerLoadCritterRefusesMissingNestedItem", "[server][entity][database]")
{
    MAKE_ENTITY_LOADING_SERVER();

    ptr<Critter> cr {server->CreateCritter(critter_pid, true)};
    ptr<Item> outer {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), true)};
    ptr<Item> kept_first {outer->AddItemToContainer(server->ItemMngr.CreateItem(item_pid, nullptr), {})};
    ptr<Item> missing {outer->AddItemToContainer(server->ItemMngr.CreateItem(item_pid, nullptr), {})};
    ptr<Item> kept_last {outer->AddItemToContainer(server->ItemMngr.CreateItem(item_pid, nullptr), {})};

    server->EntityMngr.MakePersistent(cr, true, true);
    server->DbStorage.WaitCommitChanges();

    ident_t cr_id {cr->GetId()};
    ident_t outer_id {outer->GetId()};
    ident_t kept_first_id {kept_first->GetId()};
    ident_t missing_id {missing->GetId()};
    ident_t kept_last_id {kept_last->GetId()};
    hstring items_collection {server->Hashes.to_hashed_string("Items")};

    server->UnloadCritter(cr);
    server->DbStorage.WaitCommitChanges();
    auto outer_doc {server->DbStorage.Get(items_collection, outer_id)};
    auto missing_doc {server->DbStorage.Get(items_collection, missing_id)};
    server->DbStorage.Delete(items_collection, missing_id);
    server->DbStorage.WaitCommitChanges();

    auto result {EntityLoadResult::Loaded};
    CHECK_FALSE(server->EntityMngr.LoadCritter(cr_id, false, nullptr, result));
    CHECK(result == EntityLoadResult::Rejected);

    for (ident_t id : {cr_id, outer_id, kept_first_id, missing_id, kept_last_id}) {
        CHECK_FALSE(server->EntityMngr.GetEntity(id));
    }

    server->DbStorage.WaitCommitChanges();
    CHECK(server->DbStorage.Get(items_collection, outer_id) == outer_doc);

    server->DbStorage.Insert(items_collection, missing_id, missing_doc);
    auto loaded {server->EntityMngr.LoadCritter(cr_id, false, nullptr, result)};
    REQUIRE(loaded);
    CHECK(result == EntityLoadResult::Loaded);

    auto loaded_outer {server->EntityMngr.GetItem(outer_id)};
    REQUIRE(loaded_outer);
    CHECK(loaded_outer->GetInnerItemIds() == vector<ident_t> {kept_first_id, missing_id, kept_last_id});
    CHECK(CollectItemIds(loaded_outer->GetAllInnerItems()) == vector<ident_t> {kept_first_id, missing_id, kept_last_id});

    DiscardLoadedCritter(server, loaded);
}

// Custom inner entities of one holder entry come back with one request as well, whatever their number
TEST_CASE("ServerLoadCritterReadsCustomInnerEntitiesInOneRequest", "[server][entity][database]")
{
    MAKE_ENTITY_LOADING_SERVER();

    constexpr size_t record_count {12};

    ptr<Critter> cr {server->CreateCritter(critter_pid, true)};
    vector<ident_t> record_ids {};

    for (size_t i {0}; i < record_count; i++) {
        record_ids.emplace_back(server->EntityMngr.CreateCustomInnerEntity(cr, record_entry, {})->GetId());
    }

    server->EntityMngr.MakePersistent(cr, true, true);
    server->DbStorage.WaitCommitChanges();

    ident_t cr_id {cr->GetId()};
    server->UnloadCritter(cr);
    server->DbStorage.WaitCommitChanges();
    REQUIRE_FALSE(server->EntityMngr.GetCustomEntity(record_type, record_ids.front()));

    size_t requests_before {server->DbStorage.GetDbRequestsTotal()};
    auto result {EntityLoadResult::NotFound};
    auto loaded {server->EntityMngr.LoadCritter(cr_id, false, nullptr, result)};
    size_t requests_after {server->DbStorage.GetDbRequestsTotal()};

    REQUIRE(loaded);
    CHECK(result == EntityLoadResult::Loaded);

    // The critter and one read for the whole entry; a read per record would cost 13 here
    CHECK(requests_after - requests_before == 2);

    auto holder_prop {server->GetEntityHolderIdsProp(loaded, record_entry)};
    CHECK(loaded->GetProperties()->GetValueFast<vector<ident_t>>(holder_prop.get()) == record_ids);
    CHECK(CollectCustomEntityIds(loaded, record_entry) == record_ids);

    for (ident_t record_id : record_ids) {
        auto record {server->EntityMngr.GetCustomEntity(record_type, record_id)};
        REQUIRE(record);
        CHECK(record->GetCustomHolderId() == cr_id);
        CHECK(record->GetCustomHolderEntry() == record_entry);
    }

    DiscardLoadedCritter(server, loaded);
}

// The same rule for what a holder entry lists
TEST_CASE("ServerLoadCritterRefusesMissingCustomInnerEntity", "[server][entity][database]")
{
    MAKE_ENTITY_LOADING_SERVER();

    ptr<Critter> cr {server->CreateCritter(critter_pid, true)};
    ident_t kept_first_id {server->EntityMngr.CreateCustomInnerEntity(cr, record_entry, {})->GetId()};
    ident_t missing_id {server->EntityMngr.CreateCustomInnerEntity(cr, record_entry, {})->GetId()};
    ident_t kept_last_id {server->EntityMngr.CreateCustomInnerEntity(cr, record_entry, {})->GetId()};

    server->EntityMngr.MakePersistent(cr, true, true);
    server->DbStorage.WaitCommitChanges();

    ident_t cr_id {cr->GetId()};
    hstring critters_collection {server->Hashes.to_hashed_string("Critters")};
    server->UnloadCritter(cr);
    server->DbStorage.WaitCommitChanges();
    auto cr_doc {server->DbStorage.Get(critters_collection, cr_id)};
    server->DbStorage.Delete(server->Hashes.to_hashed_string("LoadingRecords"), missing_id);
    server->DbStorage.WaitCommitChanges();

    auto result {EntityLoadResult::Loaded};
    CHECK_FALSE(server->EntityMngr.LoadCritter(cr_id, false, nullptr, result));
    CHECK(result == EntityLoadResult::Rejected);

    for (ident_t id : {cr_id, kept_first_id, missing_id, kept_last_id}) {
        CHECK_FALSE(server->EntityMngr.GetEntity(id));
    }

    server->DbStorage.WaitCommitChanges();
    CHECK(server->DbStorage.Get(critters_collection, cr_id) == cr_doc);
}

TEST_CASE("ServerFailedCritterLoadKeepsCustomEntityReferencesForRetry", "[server][entity][database]")
{
    MAKE_ENTITY_LOADING_SERVER();

    ptr<Critter> cr {server->CreateCritter(critter_pid, false)};
    ident_t kept_first_id {server->EntityMngr.CreateCustomInnerEntity(cr, record_entry, {})->GetId()};
    ident_t missing_id {server->EntityMngr.CreateCustomInnerEntity(cr, record_entry, {})->GetId()};
    ptr<CustomEntity> kept_last {server->EntityMngr.CreateCustomInnerEntity(cr, record_entry, {})};
    hstring nested_entry {server->Hashes.to_hashed_string("NestedRecords")};
    ident_t nested_id {server->EntityMngr.CreateCustomInnerEntity(kept_last, nested_entry, {})->GetId()};
    vector<ident_t> record_ids {kept_first_id, missing_id, kept_last->GetId()};

    server->EntityMngr.MakePersistent(cr, true, true);
    server->DbStorage.WaitCommitChanges();

    ident_t cr_id {cr->GetId()};
    ident_t kept_last_id {kept_last->GetId()};
    hstring critters_collection {server->Hashes.to_hashed_string("Critters")};
    hstring records_collection {server->Hashes.to_hashed_string("LoadingRecords")};
    hstring children_collection {server->Hashes.to_hashed_string("LoadingChilds")};
    auto original_critter_doc {server->DbStorage.Get(critters_collection, cr_id)};
    auto original_kept_first_doc {server->DbStorage.Get(records_collection, kept_first_id)};
    auto missing_doc {server->DbStorage.Get(records_collection, missing_id)};
    auto original_kept_last_doc {server->DbStorage.Get(records_collection, kept_last_id)};
    auto original_nested_doc {server->DbStorage.Get(children_collection, nested_id)};

    server->UnloadCritter(cr);
    server->DbStorage.WaitCommitChanges();
    server->DbStorage.Delete(records_collection, missing_id);
    server->DbStorage.WaitCommitChanges();

    CHECK_THROWS_AS(server->LoadCritter(cr_id, false), GenericException);
    server->DbStorage.WaitCommitChanges();

    CHECK(server->DbStorage.Get(critters_collection, cr_id) == original_critter_doc);
    CHECK(server->DbStorage.Get(records_collection, kept_first_id) == original_kept_first_doc);
    CHECK(server->DbStorage.Get(records_collection, kept_last_id) == original_kept_last_doc);
    CHECK(server->DbStorage.Get(children_collection, nested_id) == original_nested_doc);
    CHECK_FALSE(server->EntityMngr.GetCritter(cr_id));

    CHECK_THROWS_AS(server->LoadCritter(cr_id, false), GenericException);
    server->DbStorage.WaitCommitChanges();
    CHECK(server->DbStorage.Get(critters_collection, cr_id) == original_critter_doc);

    server->DbStorage.Insert(records_collection, missing_id, std::move(missing_doc));
    server->DbStorage.WaitCommitChanges();

    ptr<Critter> loaded {server->LoadCritter(cr_id, false)};
    auto holder_prop {server->GetEntityHolderIdsProp(loaded, record_entry)};
    CHECK(loaded->GetProperties()->GetValueFast<vector<ident_t>>(holder_prop.get()) == record_ids);
    CHECK(CollectCustomEntityIds(loaded, record_entry) == record_ids);

    auto loaded_last {server->EntityMngr.GetCustomEntity(record_type, kept_last_id)};
    REQUIRE(loaded_last);
    hstring child_type {server->Hashes.to_hashed_string("LoadingChild")};
    auto loaded_nested {server->EntityMngr.GetCustomEntity(child_type, nested_id)};
    REQUIRE(loaded_nested);
    CHECK(loaded_nested->GetCustomHolderId() == kept_last_id);
    CHECK(loaded_nested->GetCustomHolderEntry() == nested_entry);

    DiscardLoadedCritter(server, loaded);
}

static void RetireCustomEntityProto(ptr<ServerEngine> server, hstring collection, ident_t id)
{
    server->DbStorage.Update(collection, id, "_Proto", AnyData::Value {string {"RetiredProtoRecord"}});
    server->DbStorage.WaitCommitChanges();
}

// A custom entity whose proto a Proto Remove migration rule retired is dropped on load without a load error
TEST_CASE("ServerLoadCritterDropsCustomEntityWithProtoRemovedByMigration", "[server][entity][database]")
{
    MAKE_ENTITY_LOADING_SERVER();

    hstring proto_type {server->Hashes.to_hashed_string("LoadingProtoRecord")};
    hstring proto_entry {server->Hashes.to_hashed_string("HeldProtoRecords")};
    hstring proto_pid {server->Hashes.to_hashed_string("LoadingProtoRecordOne")};
    hstring proto_collection {server->Hashes.to_hashed_string("LoadingProtoRecords")};

    ptr<Critter> cr {server->CreateCritter(critter_pid, true)};
    ident_t kept_first_id {server->EntityMngr.CreateCustomInnerEntity(cr, proto_entry, proto_pid)->GetId()};
    ident_t retired_id {server->EntityMngr.CreateCustomInnerEntity(cr, proto_entry, proto_pid)->GetId()};
    ident_t kept_last_id {server->EntityMngr.CreateCustomInnerEntity(cr, proto_entry, proto_pid)->GetId()};

    server->EntityMngr.MakePersistent(cr, true, true);
    server->DbStorage.WaitCommitChanges();

    ident_t cr_id {cr->GetId()};
    server->UnloadCritter(cr);
    server->DbStorage.WaitCommitChanges();
    RetireCustomEntityProto(server, proto_collection, retired_id);

    ptr<Critter> loaded {server->LoadCritter(cr_id, false)};
    CHECK_FALSE(server->EntityMngr.GetCustomEntity(proto_type, retired_id));
    CHECK(CollectCustomEntityIds(loaded, proto_entry) == vector<ident_t> {kept_first_id, kept_last_id});

    auto holder_prop {server->GetEntityHolderIdsProp(loaded, proto_entry)};
    CHECK(loaded->GetProperties()->GetValueFast<vector<ident_t>>(holder_prop.get()) == vector<ident_t> {kept_first_id, kept_last_id});

    // The pruned list is durable, so the next login sees the same critter
    server->UnloadCritter(loaded);
    server->DbStorage.WaitCommitChanges();

    ptr<Critter> reloaded {server->LoadCritter(cr_id, false)};
    CHECK(CollectCustomEntityIds(reloaded, proto_entry) == vector<ident_t> {kept_first_id, kept_last_id});

    DiscardLoadedCritter(server, reloaded);
}

// A genuine failure beside a deliberately dropped custom entity still fails the load and leaves every durable reference intact
TEST_CASE("ServerFailedCritterLoadKeepsReferencesBesideCustomEntityDroppedByMigration", "[server][entity][database]")
{
    MAKE_ENTITY_LOADING_SERVER();

    hstring proto_entry {server->Hashes.to_hashed_string("HeldProtoRecords")};
    hstring proto_pid {server->Hashes.to_hashed_string("LoadingProtoRecordOne")};
    hstring critters_collection {server->Hashes.to_hashed_string("Critters")};
    hstring proto_collection {server->Hashes.to_hashed_string("LoadingProtoRecords")};

    ptr<Critter> cr {server->CreateCritter(critter_pid, true)};
    ident_t kept_id {server->EntityMngr.CreateCustomInnerEntity(cr, proto_entry, proto_pid)->GetId()};
    ident_t retired_id {server->EntityMngr.CreateCustomInnerEntity(cr, proto_entry, proto_pid)->GetId()};
    ident_t missing_id {server->EntityMngr.CreateCustomInnerEntity(cr, proto_entry, proto_pid)->GetId()};

    server->EntityMngr.MakePersistent(cr, true, true);
    server->DbStorage.WaitCommitChanges();

    ident_t cr_id {cr->GetId()};
    auto original_critter_doc {server->DbStorage.Get(critters_collection, cr_id)};
    auto missing_doc {server->DbStorage.Get(proto_collection, missing_id)};

    server->UnloadCritter(cr);
    server->DbStorage.WaitCommitChanges();
    RetireCustomEntityProto(server, proto_collection, retired_id);
    server->DbStorage.Delete(proto_collection, missing_id);
    server->DbStorage.WaitCommitChanges();

    auto retired_doc {server->DbStorage.Get(proto_collection, retired_id)};

    CHECK_THROWS_AS(server->LoadCritter(cr_id, false), GenericException);
    server->DbStorage.WaitCommitChanges();

    CHECK(server->DbStorage.Get(critters_collection, cr_id) == original_critter_doc);
    CHECK(server->DbStorage.Get(proto_collection, retired_id) == retired_doc);
    CHECK_FALSE(server->EntityMngr.GetCritter(cr_id));

    server->DbStorage.Insert(proto_collection, missing_id, std::move(missing_doc));
    server->DbStorage.WaitCommitChanges();

    ptr<Critter> loaded {server->LoadCritter(cr_id, false)};
    CHECK(CollectCustomEntityIds(loaded, proto_entry) == vector<ident_t> {kept_id, missing_id});

    DiscardLoadedCritter(server, loaded);
}

TEST_CASE("ServerGameHolderPersistsDeclaredChildren", "[server][entity][database]")
{
    MAKE_ENTITY_LOADING_SERVER();
    server->LockForPropertyAccess();
    auto unlock_singleton {scope_exit([&server]() noexcept { server->UnlockForPropertyAccess(); })};

    hstring persistent_entry {server->Hashes.to_hashed_string("PersistentRecords")};
    hstring temporary_entry {server->Hashes.to_hashed_string("TemporaryRecords")};
    hstring nested_entry {server->Hashes.to_hashed_string("NestedRecords")};
    auto persistent {server->EntityMngr.CreateCustomInnerEntity(server, persistent_entry, {})};
    auto nested {server->EntityMngr.CreateCustomInnerEntity(persistent, nested_entry, {})};
    auto temporary {server->EntityMngr.CreateCustomInnerEntity(server, temporary_entry, {})};

    CHECK(persistent->IsPersistent());
    CHECK(nested->IsPersistent());
    CHECK_FALSE(temporary->IsPersistent());
    CHECK(persistent->GetEntityLock() == server->GetEntityLock());
    CHECK(nested->GetEntityLock() == server->GetEntityLock());
    CHECK(nested->GetCustomHolderId() == persistent->GetId());
    CHECK(persistent->GetCustomHolderEntry() == persistent_entry);

    server->DbStorage.WaitCommitChanges();
    hstring records_collection {server->Hashes.to_hashed_string("LoadingRecords")};
    hstring children_collection {server->Hashes.to_hashed_string("LoadingChilds")};
    auto persistent_doc {server->DbStorage.Get(records_collection, persistent->GetId())};
    auto nested_doc {server->DbStorage.Get(children_collection, nested->GetId())};
    auto temporary_doc {server->DbStorage.Get(records_collection, temporary->GetId())};
    CHECK_FALSE(persistent_doc.Empty());
    CHECK_FALSE(nested_doc.Empty());
    CHECK(temporary_doc.Empty());
}

TEST_CASE("ServerStartRestoresEntitiesHeldByTheGame", "[server][entity][database]")
{
    string storage_name {strex("Memory entity_loading_{}", std::chrono::steady_clock::now().time_since_epoch().count()).str()};
    GlobalSettings settings {MakeEntityLoadingSettings()};
    BakerTests::OverrideSetting(settings.Server.DbStorage, storage_name);
    hash_storage hashes {};
    hstring children_collection {hashes.to_hashed_string("LoadingChilds")};
    auto collection_schemas {DataBaseCollectionSchemas {{children_collection, DataBaseKeyType::IntId}}};
    DataBase storage {ConnectToDataBase(&settings, storage_name, collection_schemas, {})}; // The records live as long as somebody holds the storage

    auto run_server {[&settings](const function<void(ptr<ServerEngine>)>& action) {
        auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, MakeEntityLoadingResources())};
        bool started {WaitForEntityLoadingStartup(server)};
        auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};

        if (started) {
            REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
            auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
            server->LockForPropertyAccess();
            auto unlock_singleton {scope_exit([&server]() noexcept { server->UnlockForPropertyAccess(); })};
            action(server);
            server->DbStorage.WaitCommitChanges();
        }

        return started;
    }};

    ident_t record_id {};
    ident_t child_id {};
    ident_t temporary_id {};
    vector<ident_t> proto_record_ids {};

    REQUIRE(run_server([&](ptr<ServerEngine> server) {
        auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};
        auto record {server->EntityMngr.CreateCustomInnerEntity(server, fn("PersistentRecords"), {})};
        record_id = record->GetId();
        child_id = server->EntityMngr.CreateCustomInnerEntity(record, fn("NestedRecords"), {})->GetId();
        temporary_id = server->EntityMngr.CreateCustomInnerEntity(server, fn("TemporaryRecords"), {})->GetId();

        for (int32_t i {0}; i < 3; i++) {
            proto_record_ids.emplace_back(server->EntityMngr.CreateCustomInnerEntity(server, fn("GameProtoRecords"), fn("LoadingProtoRecordOne"))->GetId());
        }

        RetireCustomEntityProto(server, fn("LoadingProtoRecords"), proto_record_ids[1]);
    }));

    vector<ident_t> kept_ids {proto_record_ids[0], proto_record_ids[2]};
    auto check_entities {[&](ptr<ServerEngine> server) {
        auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};
        CHECK(server->EntityMngr.GetEntitiesCount() == 4);
        CHECK(CollectCustomEntityIds(server, fn("PersistentRecords")) == vector<ident_t> {record_id});
        CHECK(CollectCustomEntityIds(server, fn("GameProtoRecords")) == kept_ids);
        CHECK(CollectCustomEntityIds(server, fn("TemporaryRecords")).empty());

        auto record {server->EntityMngr.GetCustomEntity(fn("LoadingRecord"), record_id)};
        auto child {server->EntityMngr.GetCustomEntity(fn("LoadingChild"), child_id)};
        REQUIRE(record);
        REQUIRE(child);
        CHECK(record->IsPersistent());
        CHECK(child->IsPersistent());
        CHECK(child->GetParent() == record);
        CHECK(record->GetEntityLock() == server->GetEntityLock());

        // The list has lost the entity whose prototype is gone, in memory and in the database
        auto holder_prop {server->GetEntityHolderIdsProp(server, fn("GameProtoRecords"))};
        CHECK(server->GetProperties()->GetValueFast<vector<ident_t>>(holder_prop) == kept_ids);
        CHECK(AnyData::ValueToString(server->DbStorage.Get(fn("Game"), ident_t {1})[string {holder_prop->GetName()}]) == strex("{} {}", kept_ids[0], kept_ids[1]).str());
    }};

    REQUIRE(run_server(check_entities));

    REQUIRE(run_server([&](ptr<ServerEngine> server) {
        check_entities(server);
        auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};
        auto forget {[&](string_view type_name, ident_t id) { server->EntityMngr.ForgetEntity(require_refcount_ptr(server->EntityMngr.GetCustomEntity(fn(type_name), id))); }};

        for (ident_t id : kept_ids) {
            forget("LoadingProtoRecord", id);
        }

        // An entity that is in memory cannot come up again, and those that came up before it leave the game
        CHECK_THROWS_WITH(server->EntityMngr.LoadEntities(true), Catch::Matchers::ContainsSubstring("Load entities failed"));
        CHECK(CollectCustomEntityIds(server, fn("GameProtoRecords")).empty());
        CHECK(CollectCustomEntityIds(server, fn("PersistentRecords")) == vector<ident_t> {record_id});
        CHECK(server->EntityMngr.GetEntitiesCount() == 2);

        forget("LoadingRecord", record_id);
        CHECK(server->EntityMngr.GetEntitiesCount() == 0);
        REQUIRE_NOTHROW(server->EntityMngr.LoadEntities(true));
        check_entities(server);

        // A record that belongs elsewhere stops the start and changes nothing
        server->DbStorage.Update(fn("LoadingChilds"), child_id, "CustomHolderId", AnyData::Value {int64_t {5}});
    }));
    CHECK_FALSE(run_server([](ptr<ServerEngine>) { FAIL("The start has not stopped"); }));

    storage.StartCommitChanges();
    storage.Update(children_collection, child_id, "CustomHolderId", AnyData::Value {record_id.underlying_value()});
    REQUIRE(storage.WaitCommitChanges());
    REQUIRE(run_server(check_entities));
}

// Unloading a persistent NPC keeps its critter and carried item records for the next load; destroy is what deletes them
TEST_CASE("ServerUnloadLoadKeepsPersistentNpcAndItemRecordsUntilDestroy", "[server][entity][database]")
{
    MAKE_ENTITY_LOADING_SERVER();

    ptr<Critter> cr {server->CreateCritter(critter_pid, false)};
    REQUIRE_FALSE(cr->GetControlledByPlayer());

    ptr<Item> item {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), true)};

    server->EntityMngr.MakePersistent(cr, true, true);
    server->DbStorage.WaitCommitChanges();

    ident_t cr_id {cr->GetId()};
    ident_t item_id {item->GetId()};
    hstring critters_collection {server->Hashes.to_hashed_string("Critters")};
    hstring items_collection {server->Hashes.to_hashed_string("Items")};

    REQUIRE(server->DbStorage.Valid(critters_collection, cr_id));
    REQUIRE(server->DbStorage.Valid(items_collection, item_id));

    server->UnloadCritter(cr);
    server->DbStorage.WaitCommitChanges();

    REQUIRE_FALSE(server->EntityMngr.GetCritter(cr_id));
    REQUIRE_FALSE(server->EntityMngr.GetItem(item_id));

    REQUIRE(server->DbStorage.Valid(critters_collection, cr_id));
    REQUIRE(server->DbStorage.Valid(items_collection, item_id));

    ptr<Critter> loaded {server->LoadCritter(cr_id, false)};
    REQUIRE_FALSE(loaded->GetControlledByPlayer());
    CHECK(loaded->GetId() == cr_id);
    CHECK(loaded->GetItemIds() == vector<ident_t> {item_id});
    CHECK(CollectItemIds(loaded->GetInvItems()) == vector<ident_t> {item_id});

    auto loaded_item {server->EntityMngr.GetItem(item_id)};
    REQUIRE(loaded_item);
    CHECK(loaded_item->GetCritterId() == cr_id);
    CHECK(loaded_item->GetOwnership() == ItemOwnership::CritterInventory);

    server->CrMngr.DestroyCritter(loaded);
    server->DbStorage.WaitCommitChanges();

    CHECK_FALSE(server->EntityMngr.GetCritter(cr_id));
    CHECK_FALSE(server->EntityMngr.GetItem(item_id));
    CHECK_FALSE(server->DbStorage.Valid(critters_collection, cr_id));
    CHECK_FALSE(server->DbStorage.Valid(items_collection, item_id));
}

// The build option decides whether movement writes the critter position to the database and whether a load restores it
TEST_CASE("ServerCritterPositionStorageFollowsBuildOption", "[server][entity][database]")
{
    MAKE_ENTITY_LOADING_SERVER();

    constexpr bool position_stored {FO_PERSISTENT_CRITTER_POSITION != 0};
    hstring critters_collection {server->Hashes.to_hashed_string("Critters")};
    ptr<const Property> hex_offset_prop {server->GetPropertyRegistrar(CritterProperties::ENTITY_TYPE_NAME)->GetPropertyByIndexUnsafe(Critter::HexOffset_RegIndex)};

    ptr<Critter> cr {server->CreateCritter(critter_pid, false)};
    cr->SetHex(mpos {5, 7});
    cr->SetElevation(int16_t {9});
    cr->SetDir(mdir {3});
    server->EntityMngr.MakePersistent(cr, true, true);
    server->DbStorage.WaitCommitChanges();

    ident_t cr_id {cr->GetId()};
    auto inserted_doc {server->DbStorage.Get(critters_collection, cr_id)};
    CHECK(inserted_doc.Contains("Hex") == position_stored);
    CHECK(inserted_doc.Contains("Elevation") == position_stored);
    CHECK(inserted_doc.Contains("Dir") == position_stored);

    size_t requests_before {server->DbStorage.GetDbRequestsTotal()};
    cr->SetHexOffset(ipos16 {4, -2});
    server->DbStorage.WaitCommitChanges();
    size_t requests_after {server->DbStorage.GetDbRequestsTotal()};

    CHECK((requests_after != requests_before) == position_stored);
    CHECK(server->DbStorage.Get(critters_collection, cr_id).Contains("HexOffset") == position_stored);

    // A value left in the record by a build that stored the position is stale and must not come back on load
    if constexpr (!position_stored) {
        server->DbStorage.Update(critters_collection, cr_id, "HexOffset", PropertiesSerializer::SavePropertyToValue(cr->GetProperties(), hex_offset_prop, server->Hashes, *server));
        server->DbStorage.WaitCommitChanges();
    }

    server->UnloadCritter(cr);
    server->DbStorage.WaitCommitChanges();

    ptr<Critter> loaded {server->LoadCritter(cr_id, false)};
    CHECK(loaded->GetHexOffset() == (position_stored ? ipos16 {4, -2} : ipos16 {}));
    CHECK(loaded->GetHex() == (position_stored ? mpos {5, 7} : mpos {}));
    CHECK(loaded->GetElevation() == (position_stored ? int16_t {9} : int16_t {}));

    server->CrMngr.DestroyCritter(loaded);
    server->DbStorage.WaitCommitChanges();
}

TEST_CASE("ServerFailedNpcLoadKeepsRecoverableRecords", "[server][entity][database]")
{
    MAKE_ENTITY_LOADING_SERVER();

    ptr<Critter> cr {server->CreateCritter(critter_pid, false)};
    REQUIRE_FALSE(cr->GetControlledByPlayer());
    ptr<Item> kept {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), true)};
    ptr<Item> missing {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), true)};
    REQUIRE(cr->GetInvItems().size() == 2);

    server->EntityMngr.MakePersistent(cr, true, true);
    server->DbStorage.WaitCommitChanges();

    ident_t cr_id {cr->GetId()};
    ident_t kept_id {kept->GetId()};
    ident_t missing_id {missing->GetId()};
    hstring critters_collection {server->Hashes.to_hashed_string("Critters")};
    hstring items_collection {server->Hashes.to_hashed_string("Items")};
    auto original_critter_doc {server->DbStorage.Get(critters_collection, cr_id)};
    auto original_kept_doc {server->DbStorage.Get(items_collection, kept_id)};
    auto missing_doc {server->DbStorage.Get(items_collection, missing_id)};

    server->UnloadCritter(cr);
    server->DbStorage.Delete(items_collection, missing_id);
    server->DbStorage.WaitCommitChanges();
    REQUIRE_FALSE(server->DbStorage.Valid(items_collection, missing_id));

    CHECK_THROWS_AS(server->LoadCritter(cr_id, false), GenericException);
    server->DbStorage.WaitCommitChanges();
    CHECK_FALSE(server->EntityMngr.GetCritter(cr_id));
    CHECK_FALSE(server->EntityMngr.GetItem(kept_id));
    CHECK(server->DbStorage.Get(critters_collection, cr_id) == original_critter_doc);
    CHECK(server->DbStorage.Get(items_collection, kept_id) == original_kept_doc);

    CHECK_THROWS_AS(server->LoadCritter(cr_id, false), GenericException);
    server->DbStorage.WaitCommitChanges();
    CHECK(server->DbStorage.Get(critters_collection, cr_id) == original_critter_doc);

    server->DbStorage.Insert(items_collection, missing_id, std::move(missing_doc));
    server->DbStorage.WaitCommitChanges();

    ptr<Critter> loaded {server->LoadCritter(cr_id, false)};
    CHECK_FALSE(loaded->GetControlledByPlayer());
    CHECK(loaded->GetItemIds() == vector<ident_t> {kept_id, missing_id});
    auto loaded_item {server->EntityMngr.GetItem(kept_id)};
    REQUIRE(loaded_item);
    CHECK(loaded_item->GetCritterId() == cr_id);
    REQUIRE(server->EntityMngr.GetItem(missing_id));
    server->CrMngr.DestroyCritter(loaded);
    server->DbStorage.WaitCommitChanges();
    CHECK_FALSE(server->DbStorage.Valid(critters_collection, cr_id));
    CHECK_FALSE(server->DbStorage.Valid(items_collection, kept_id));
}

FO_END_NAMESPACE
