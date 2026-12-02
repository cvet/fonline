// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "EntitySync.h"
#include "Server.h"
#include "Test_BakerHelpers.h"
#include "Test_ServerEngineHelpers.h"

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
        {"Entity", {{"LoadingRecord"}, {"LoadingChild"}, {"LoadingEffect", "HasProtos"}}},
        {"MigrationRule", {{"Proto", "LoadingEffect", "Remove", "RetiredEffect"}}},
        {"EntityHolder",
            {
                {"Server", "Critter", "LoadingRecord", "HeldRecords", "Persistent"},
                {"Server", "Critter", "LoadingEffect", "HeldEffects", "Persistent"},
                {"Server", "LoadingRecord", "LoadingEffect", "HeldEffects", "Persistent"},
                {"Server", "Game", "LoadingRecord", "PersistentRecords", "Persistent"},
                {"Server", "Game", "LoadingRecord", "TemporaryRecords"},
                {"Server", "LoadingRecord", "LoadingChild", "NestedRecords", "Persistent"},
            }},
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

    source->AddFile("LoadingEffect.fopro-bin-server", BakerTests::MakeSingleProtoResourceBlob<ProtoCustomEntity>(proto_engine, proto_engine.Hashes.to_hashed_string("LoadingEffect"), "CurrentEffect"));

    source->AddFile("LoadingMap.fopro-bin-server", ServerEngineTests::MakeMapProtoBlob(proto_engine, proto_engine.Hashes.to_hashed_string("Map"), "LoadingMap", msize {16, 16}));
    source->AddFile("LoadingMap.fomap-bin-server", ServerEngineTests::MakeEmptyMapBlob());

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
    cr->MarkAsDestroying();

    if (cr->GetRawGlobalMapGroup()) {
        server->MapMngr.RemoveCritterFromMap(cr, nullptr);
    }

    server->UnloadCritterInnerEntities(cr);
    cr->MarkAsDestroyed();
    server->EntityMngr.UnregisterCritter(cr, false);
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
    ignore_unused(item_pid, record_type, record_entry)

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
    bool is_error {false};
    auto loaded {server->EntityMngr.LoadCritter(cr_id, false, nullptr, is_error)};
    REQUIRE(loaded);
    CHECK_FALSE(is_error);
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
    bool is_error {false};
    auto loaded {server->EntityMngr.LoadCritter(cr_id, false, nullptr, is_error)};
    REQUIRE(loaded);
    CHECK_FALSE(is_error);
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
    bool is_error {false};
    auto loaded {server->EntityMngr.LoadCritter(cr_id, false, nullptr, is_error)};
    REQUIRE(loaded);
    CHECK_FALSE(is_error);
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
    bool is_error {false};
    auto loaded {server->EntityMngr.LoadCritter(cr_id, false, nullptr, is_error)};
    REQUIRE(loaded);
    CHECK_FALSE(is_error);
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
    bool is_error {false};
    auto loaded {server->EntityMngr.LoadCritter(cr_id, false, nullptr, is_error)};
    size_t requests_after {server->DbStorage.GetDbRequestsTotal()};

    REQUIRE(loaded);
    CHECK_FALSE(is_error);

    // The critter, then one read per nesting level; a read per item would cost 36 here
    REQUIRE(requests_after >= requests_before);
    CHECK(requests_after - requests_before <= 8);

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

// A low-level partial load prunes its in-memory container, while the failed top-level load must keep durable IDs
TEST_CASE("ServerLoadCritterPrunesMissingNestedItemAndKeepsItsSiblings", "[server][entity][database]")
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

    server->UnloadCritter(cr);
    server->DbStorage.WaitCommitChanges();
    server->DbStorage.Delete(server->Hashes.to_hashed_string("Items"), missing_id);
    server->DbStorage.WaitCommitChanges();

    bool is_error {false};
    auto loaded {server->EntityMngr.LoadCritter(cr_id, false, nullptr, is_error)};
    REQUIRE(loaded);

    CHECK(is_error);
    CHECK_FALSE(server->EntityMngr.GetItem(missing_id));

    auto loaded_outer {server->EntityMngr.GetItem(outer_id)};
    REQUIRE(loaded_outer);
    CHECK(loaded_outer->GetInnerItemIds() == vector<ident_t> {kept_first_id, kept_last_id});
    CHECK(CollectItemIds(loaded_outer->GetAllInnerItems()) == vector<ident_t> {kept_first_id, kept_last_id});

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
    bool is_error {false};
    auto loaded {server->EntityMngr.LoadCritter(cr_id, false, nullptr, is_error)};
    size_t requests_after {server->DbStorage.GetDbRequestsTotal()};

    REQUIRE(loaded);
    CHECK_FALSE(is_error);

    // The critter and one read for the whole entry; a read per record would cost 13 here
    REQUIRE(requests_after >= requests_before);
    CHECK(requests_after - requests_before <= 3);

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

// A low-level partial load prunes its in-memory holder, while the failed top-level load must keep durable IDs
TEST_CASE("ServerLoadCritterPrunesMissingCustomInnerEntityAndKeepsItsSiblings", "[server][entity][database]")
{
    MAKE_ENTITY_LOADING_SERVER();

    ptr<Critter> cr {server->CreateCritter(critter_pid, true)};
    ident_t kept_first_id {server->EntityMngr.CreateCustomInnerEntity(cr, record_entry, {})->GetId()};
    ident_t missing_id {server->EntityMngr.CreateCustomInnerEntity(cr, record_entry, {})->GetId()};
    ident_t kept_last_id {server->EntityMngr.CreateCustomInnerEntity(cr, record_entry, {})->GetId()};

    server->EntityMngr.MakePersistent(cr, true, true);
    server->DbStorage.WaitCommitChanges();

    ident_t cr_id {cr->GetId()};
    server->UnloadCritter(cr);
    server->DbStorage.WaitCommitChanges();
    server->DbStorage.Delete(server->Hashes.to_hashed_string("LoadingRecords"), missing_id);
    server->DbStorage.WaitCommitChanges();

    bool is_error {false};
    auto loaded {server->EntityMngr.LoadCritter(cr_id, false, nullptr, is_error)};
    REQUIRE(loaded);

    CHECK(is_error);
    CHECK_FALSE(server->EntityMngr.GetCustomEntity(record_type, missing_id));

    auto holder_prop {server->GetEntityHolderIdsProp(loaded, record_entry)};
    CHECK(loaded->GetProperties()->GetValueFast<vector<ident_t>>(holder_prop.get()) == vector<ident_t> {kept_first_id, kept_last_id});
    CHECK(CollectCustomEntityIds(loaded, record_entry) == vector<ident_t> {kept_first_id, kept_last_id});

    DiscardLoadedCritter(server, loaded);
}

TEST_CASE("ServerRetiredCustomChildIsPrunedOnlyAfterSuccessfulRestore", "[server][entity][database]")
{
    MAKE_ENTITY_LOADING_SERVER();

    auto cr {server->CreateCritter(critter_pid, false)};
    hstring entry {server->Hashes.to_hashed_string("HeldEffects")};
    hstring type {server->Hashes.to_hashed_string("LoadingEffect")};
    hstring proto {server->Hashes.to_hashed_string("CurrentEffect")};
    hstring effects {server->Hashes.to_hashed_string("LoadingEffects")};
    hstring critters {server->Hashes.to_hashed_string("Critters")};
    ident_t first {server->EntityMngr.CreateCustomInnerEntity(cr, entry, proto)->GetId()};
    ident_t retired {server->EntityMngr.CreateCustomInnerEntity(cr, entry, proto)->GetId()};
    ident_t last {server->EntityMngr.CreateCustomInnerEntity(cr, entry, proto)->GetId()};
    ident_t cr_id {cr->GetId()};

    server->EntityMngr.MakePersistent(cr, true, true);
    server->DbStorage.WaitCommitChanges();
    auto original_holder {server->DbStorage.Get(critters, cr_id)};
    server->UnloadCritter(cr);
    server->DbStorage.Update(effects, retired, "_Proto", AnyData::Value {string {"RetiredEffect"}});
    server->DbStorage.WaitCommitChanges();

    SECTION("All surviving siblings load on the first attempt")
    {
        CHECK(server->DbStorage.Valid(effects, last));
    }

    SECTION("A malformed sibling keeps the entire durable holder list for retry")
    {
        server->DbStorage.Update(effects, last, "_Proto", AnyData::Value {int64_t {17}});
        server->DbStorage.WaitCommitChanges();

        CHECK_THROWS_AS(server->LoadCritter(cr_id, false), GenericException);
        server->DbStorage.WaitCommitChanges();
        CHECK(server->DbStorage.Get(critters, cr_id) == original_holder);
        CHECK_FALSE(server->EntityMngr.GetCustomEntity(type, first));
        CHECK_FALSE(server->EntityMngr.GetCustomEntity(type, retired));
        CHECK_FALSE(server->EntityMngr.GetCustomEntity(type, last));

        server->DbStorage.Update(effects, last, "_Proto", AnyData::Value {string {"CurrentEffect"}});
        server->DbStorage.WaitCommitChanges();
    }

    auto loaded {server->LoadCritter(cr_id, false)};
    auto holder_prop {server->GetEntityHolderIdsProp(loaded, entry)};
    CHECK(CollectCustomEntityIds(loaded, entry) == vector<ident_t> {first, last});
    CHECK(loaded->GetProperties()->GetValueFast<vector<ident_t>>(holder_prop.get()) == vector<ident_t> {first, last});
    CHECK_FALSE(server->EntityMngr.GetCustomEntity(type, retired));

    server->DbStorage.WaitCommitChanges();
    auto stored_holder {server->DbStorage.Get(critters, cr_id)};
    const auto& ids {stored_holder[string {holder_prop->GetName()}].AsArray()};
    REQUIRE(ids.Size() == 2);
    CHECK(ids[0].AsInt64() == numeric_cast<int64_t>(first.underlying_value()));
    CHECK(ids[1].AsInt64() == numeric_cast<int64_t>(last.underlying_value()));
    DiscardLoadedCritter(server, loaded);

    auto reloaded {server->LoadCritter(cr_id, false)};
    CHECK(CollectCustomEntityIds(reloaded, entry) == vector<ident_t> {first, last});
    CHECK(reloaded->GetProperties()->GetValueFast<vector<ident_t>>(holder_prop.get()) == vector<ident_t> {first, last});
    DiscardLoadedCritter(server, reloaded);
}

TEST_CASE("ServerLaterRestoreFailurePreservesEarlierRetiredChildReferences", "[server][entity][database]")
{
    MAKE_ENTITY_LOADING_SERVER();

    auto cr {server->CreateCritter(critter_pid, false)};
    auto first {server->EntityMngr.CreateCustomInnerEntity(cr, record_entry, {})};
    auto second {server->EntityMngr.CreateCustomInnerEntity(cr, record_entry, {})};
    hstring effect_entry {server->Hashes.to_hashed_string("HeldEffects")};
    hstring effect_type {server->Hashes.to_hashed_string("LoadingEffect")};
    hstring proto {server->Hashes.to_hashed_string("CurrentEffect")};
    hstring effects {server->Hashes.to_hashed_string("LoadingEffects")};
    hstring records {server->Hashes.to_hashed_string("LoadingRecords")};
    ident_t retired {server->EntityMngr.CreateCustomInnerEntity(first, effect_entry, proto)->GetId()};
    ident_t kept {server->EntityMngr.CreateCustomInnerEntity(first, effect_entry, proto)->GetId()};
    ident_t later {server->EntityMngr.CreateCustomInnerEntity(second, effect_entry, proto)->GetId()};
    auto first_effect_prop {server->GetEntityHolderIdsProp(first, effect_entry)};
    ident_t first_id {first->GetId()};
    ident_t cr_id {cr->GetId()};

    server->EntityMngr.MakePersistent(cr, true, true);
    server->DbStorage.WaitCommitChanges();
    auto original_holder {server->DbStorage.Get(records, first_id)};
    server->UnloadCritter(cr);
    server->DbStorage.Update(effects, retired, "_Proto", AnyData::Value {string {"RetiredEffect"}});
    server->DbStorage.WaitCommitChanges();

    vector<ident_t> expected_ids {kept};

    SECTION("The next sibling's nested document is malformed")
    {
        server->DbStorage.Update(effects, later, "_Proto", AnyData::Value {int64_t {17}});
        server->DbStorage.WaitCommitChanges();

        CHECK_THROWS_AS(server->LoadCritter(cr_id, false), GenericException);
        server->DbStorage.WaitCommitChanges();
        CHECK(server->DbStorage.Get(records, first_id) == original_holder);

        server->DbStorage.Update(effects, later, "_Proto", AnyData::Value {string {"CurrentEffect"}});
        server->DbStorage.WaitCommitChanges();
    }

    SECTION("The pre-load handler rejects the complete graph")
    {
        Entity::EventCallbackData reject {};
        reject.SubscriptionPtr = reinterpret_cast<uintptr_t>(&original_holder);
        reject.Callback = [](FuncCallData&) { return Entity::EventResult::StopChain; };
        server->OnCritterPreLoad.Subscribe(std::move(reject));
        auto unsubscribe {scope_exit([&server, &original_holder]() noexcept { server->OnCritterPreLoad.Unsubscribe(reinterpret_cast<uintptr_t>(&original_holder)); })};

        CHECK_THROWS_AS(server->LoadCritter(cr_id, false), GenericException);
        server->DbStorage.WaitCommitChanges();
        CHECK(server->DbStorage.Get(records, first_id) == original_holder);
    }

    SECTION("Rejected pre-load keeps its own membership changes without committing a deferred removal")
    {
        ident_t added_before_rejection {};
        Entity::EventCallbackData reject {};
        reject.SubscriptionPtr = reinterpret_cast<uintptr_t>(&added_before_rejection);
        reject.Callback = [&](FuncCallData&) {
            auto parent {require_refcount_ptr(server->EntityMngr.GetCustomEntity(record_type, first_id))};
            added_before_rejection = server->EntityMngr.CreateCustomInnerEntity(parent, effect_entry, proto)->GetId();
            return Entity::EventResult::StopChain;
        };
        server->OnCritterPreLoad.Subscribe(std::move(reject));
        auto unsubscribe {scope_exit([&server, &added_before_rejection]() noexcept { server->OnCritterPreLoad.Unsubscribe(reinterpret_cast<uintptr_t>(&added_before_rejection)); })};

        CHECK_THROWS_AS(server->LoadCritter(cr_id, false), GenericException);
        server->DbStorage.WaitCommitChanges();
        auto stored {server->DbStorage.Get(records, first_id)};
        const auto& ids {stored[string {first_effect_prop->GetName()}].AsArray()};
        REQUIRE(ids.Size() == 3);
        CHECK(ids[0].AsInt64() == numeric_cast<int64_t>(retired.underlying_value()));
        CHECK(ids[1].AsInt64() == numeric_cast<int64_t>(kept.underlying_value()));
        CHECK(ids[2].AsInt64() == numeric_cast<int64_t>(added_before_rejection.underlying_value()));
        expected_ids.emplace_back(added_before_rejection);
    }

    SECTION("Accepted pre-load removes a surviving child from the earlier holder")
    {
        Entity::EventCallbackData remove {};
        remove.SubscriptionPtr = reinterpret_cast<uintptr_t>(&kept);
        remove.Callback = [&](FuncCallData&) {
            auto child {require_refcount_ptr(server->EntityMngr.GetCustomEntity(effect_type, kept))};
            server->EntityMngr.DestroyCustomEntity(child);
            return Entity::EventResult::ContinueChain;
        };
        server->OnCritterPreLoad.Subscribe(std::move(remove));
        auto unsubscribe {scope_exit([&server, &kept]() noexcept { server->OnCritterPreLoad.Unsubscribe(reinterpret_cast<uintptr_t>(&kept)); })};

        auto loaded {server->LoadCritter(cr_id, false)};
        auto holder {server->EntityMngr.GetCustomEntity(record_type, first_id)};
        REQUIRE(holder);
        CHECK(CollectCustomEntityIds(holder, effect_entry).empty());
        CHECK(holder->GetProperties()->GetValueFast<vector<ident_t>>(first_effect_prop).empty());
        server->DbStorage.WaitCommitChanges();
        auto stored {server->DbStorage.Get(records, first_id)};
        CHECK(stored[string {first_effect_prop->GetName()}].AsArray().Size() == 0);
        CHECK_FALSE(server->DbStorage.Valid(effects, kept));
        DiscardLoadedCritter(server, loaded);
        return;
    }

    ident_t added {};
    Entity::EventCallbackData extend {};
    extend.SubscriptionPtr = reinterpret_cast<uintptr_t>(&added);
    extend.Callback = [&](FuncCallData&) {
        auto parent {require_refcount_ptr(server->EntityMngr.GetCustomEntity(record_type, first_id))};
        added = server->EntityMngr.CreateCustomInnerEntity(parent, effect_entry, proto)->GetId();
        return Entity::EventResult::ContinueChain;
    };
    server->OnCritterPreLoad.Subscribe(std::move(extend));
    auto unsubscribe {scope_exit([&server, &added]() noexcept { server->OnCritterPreLoad.Unsubscribe(reinterpret_cast<uintptr_t>(&added)); })};

    auto loaded {server->LoadCritter(cr_id, false)};
    auto restored_first {server->EntityMngr.GetCustomEntity(record_type, first_id)};
    REQUIRE(restored_first);
    expected_ids.emplace_back(added);
    CHECK(CollectCustomEntityIds(restored_first, effect_entry) == expected_ids);
    CHECK_FALSE(server->EntityMngr.GetCustomEntity(effect_type, retired));
    server->DbStorage.WaitCommitChanges();
    auto stored {server->DbStorage.Get(records, first_id)};
    auto prop {server->GetEntityHolderIdsProp(restored_first, effect_entry)};
    const auto& ids {stored[string {prop->GetName()}].AsArray()};
    REQUIRE(ids.Size() == expected_ids.size());

    for (size_t i {0}; i < expected_ids.size(); i++) {
        CHECK(ids[i].AsInt64() == numeric_cast<int64_t>(expected_ids[i].underlying_value()));
    }

    DiscardLoadedCritter(server, loaded);
}

TEST_CASE("ServerRestoreKeepsHolderIndicesConsistentWhenALaterPostSetterThrows", "[server][entity][database]")
{
    MAKE_ENTITY_LOADING_SERVER();

    auto cr {server->CreateCritter(critter_pid, false)};
    ident_t cr_id {cr->GetId()};
    hstring entry {server->Hashes.to_hashed_string("HeldEffects")};
    hstring proto {server->Hashes.to_hashed_string("CurrentEffect")};
    hstring effects {server->Hashes.to_hashed_string("LoadingEffects")};
    hstring records {server->Hashes.to_hashed_string("LoadingRecords")};
    vector<ident_t> holders {};
    vector<ident_t> kept {};
    vector<ident_t> retired {};

    for (size_t i {0}; i < 3; i++) {
        auto holder {server->EntityMngr.CreateCustomInnerEntity(cr, record_entry, {})};
        holders.emplace_back(holder->GetId());
        retired.emplace_back(server->EntityMngr.CreateCustomInnerEntity(holder, entry, proto)->GetId());
        kept.emplace_back(server->EntityMngr.CreateCustomInnerEntity(holder, entry, proto)->GetId());
    }

    auto first {require_refcount_ptr(server->EntityMngr.GetCustomEntity(record_type, holders.front()))};
    auto index {server->GetEntityHolderIdsProp(first, entry)};
    server->EntityMngr.MakePersistent(cr, true, true);
    server->UnloadCritter(cr);

    for (ident_t id : retired) {
        server->DbStorage.Update(effects, id, "_Proto", AnyData::Value {string {"RetiredEffect"}});
    }

    server->DbStorage.WaitCommitChanges();
    auto calls {safe_alloc::make_shared<vector<ident_t>>()};
    auto accepted_before_notification {safe_alloc::make_shared<bool>(false)};
    nptr<ServerEngine> engine {server.get()};

    index->AddPostSetter([accepted_before_notification, engine, holders, kept, records, entry, record_type](nptr<Entity> entity, ptr<const Property> prop) mutable {
        if (entity && entity->GetId() == holders.front()) {
            auto last {require_refcount_ptr(engine->EntityMngr.GetCustomEntity(record_type, holders.back()))};
            auto stored {engine->DbStorage.Get(records, holders.back())};
            const auto& ids {stored[string {prop->GetName()}].AsArray()};
            *accepted_before_notification = CollectCustomEntityIds(last, entry) == vector<ident_t> {kept.back()} && last->GetProperties()->GetValueFast<vector<ident_t>>(prop) == vector<ident_t> {kept.back()} && ids.Size() == 1 && ids[0].AsInt64() == numeric_cast<int64_t>(kept.back().underlying_value());
        }
    });
    index->AddPostSetter([calls, second = holders[1]](nptr<Entity> entity, ptr<const Property>) mutable {
        if (entity) {
            calls->emplace_back(entity->GetId());

            if (entity->GetId() == second) {
                throw GenericException("Fixture rejected a restored index notification");
            }
        }
    });

    auto loaded {server->LoadCritter(cr_id, false)};
    CHECK(*accepted_before_notification);
    CHECK(*calls == holders);
    server->DbStorage.WaitCommitChanges();

    for (size_t i {0}; i < holders.size(); i++) {
        auto holder {server->EntityMngr.GetCustomEntity(record_type, holders[i])};
        REQUIRE(holder);
        CHECK(CollectCustomEntityIds(holder, entry) == vector<ident_t> {kept[i]});
        CHECK(holder->GetProperties()->GetValueFast<vector<ident_t>>(index) == vector<ident_t> {kept[i]});
        auto stored {server->DbStorage.Get(records, holders[i])};
        const auto& ids {stored[string {index->GetName()}].AsArray()};
        REQUIRE(ids.Size() == 1);
        CHECK(ids[0].AsInt64() == numeric_cast<int64_t>(kept[i].underlying_value()));
    }

    DiscardLoadedCritter(server, loaded);
}

TEST_CASE("ServerMapRestoreHonorsCritterLifecycleFromIndexNotifications", "[server][entity][database]")
{
    MAKE_ENTITY_LOADING_SERVER();

    auto cr {server->CreateCritter(critter_pid, false)};
    ident_t id {cr->GetId()};
    auto holder {server->EntityMngr.CreateCustomInnerEntity(cr, record_entry, {})};
    hstring entry {server->Hashes.to_hashed_string("HeldEffects")};
    hstring proto {server->Hashes.to_hashed_string("CurrentEffect")};
    hstring effects {server->Hashes.to_hashed_string("LoadingEffects")};
    hstring maps {server->Hashes.to_hashed_string("Maps")};
    auto index {server->GetEntityHolderIdsProp(holder, entry)};
    ident_t retired {server->EntityMngr.CreateCustomInnerEntity(holder, entry, proto)->GetId()};
    server->EntityMngr.MakePersistent(cr, true, true);
    server->UnloadCritter(cr);
    server->DbStorage.Update(effects, retired, "_Proto", AnyData::Value {string {"RetiredEffect"}});

    ident_t map_id {700001};
    AnyData::Array children {};
    children.EmplaceBack(AnyData::Value {numeric_cast<int64_t>(id.underlying_value())});
    AnyData::Document document {};
    document.Emplace("_Proto", AnyData::Value {string {"LoadingMap"}});
    document.Emplace("CritterIds", AnyData::Value {std::move(children)});
    server->DbStorage.Insert(maps, map_id, document);
    server->DbStorage.WaitCommitChanges();

    enum class Action
    {
        Destroy,
        EnterGlobal,
        EnterSourceMap,
    };
    auto action {GENERATE(Action::Destroy, Action::EnterGlobal, Action::EnterSourceMap)};
    auto calls {safe_alloc::make_shared<size_t>(0)};
    nptr<ServerEngine> engine {server.get()};
    index->AddPostSetter([calls, engine, id, action, map_id](nptr<Entity>, ptr<const Property>) mutable {
        if (*calls != 0) {
            return;
        }

        ++*calls;
        auto target {require_refcount_ptr(engine->EntityMngr.GetCritter(id))};

        if (action == Action::Destroy) {
            engine->CrMngr.DestroyCritter(target);
        }
        else if (action == Action::EnterGlobal) {
            engine->MapMngr.AddCritterToMap(target, nullptr, {}, mdir {}, {});
        }
        else {
            auto owner {require_refcount_ptr(engine->EntityMngr.GetMap(map_id))};
            engine->MapMngr.AddCritterToMap(target, owner, mpos {5, 5}, mdir {}, {});
        }
    });

    bool error {false};

    SECTION("Direct loader yields an empty result for a destroyed critter")
    {
        if (action != Action::Destroy) {
            return;
        }

        auto restored {server->EntityMngr.LoadCritter(id, false, nullptr, error)};
        CHECK_FALSE(error);
        CHECK_FALSE(restored);
        CHECK_FALSE(server->EntityMngr.GetCritter(id));
        CHECK(*calls == 1);
    }

    SECTION("The map keeps only actual membership after the callback")
    {
        auto map {server->EntityMngr.LoadMap(map_id, error)};
        REQUIRE(map);
        CHECK_FALSE(error);
        CHECK(*calls == 1);
        auto current {server->EntityMngr.GetCritter(id)};
        CHECK(static_cast<bool>(current) == (action != Action::Destroy));
        bool on_source {action == Action::EnterSourceMap};
        CHECK(static_cast<bool>(map->GetCritter(id)) == on_source);
        vector<ident_t> expected_ids {};

        if (on_source) {
            expected_ids.emplace_back(id);
            REQUIRE(current);
            CHECK(current->GetParent<Map>() == map);
        }
        if (action == Action::EnterGlobal) {
            REQUIRE(current);
            CHECK(current->GetRawGlobalMapGroup());
        }

        server->DbStorage.WaitCommitChanges();
        CHECK(map->GetCritterIds() == expected_ids);
        auto stored {server->DbStorage.Get(maps, map_id)};
        const auto& ids {stored["CritterIds"].AsArray()};
        CHECK(ids.Size() == expected_ids.size());

        if (current) {
            server->CrMngr.DestroyCritter(current);
        }

        map->MarkAsDestroying();
        map->MarkAsDestroyed();
        server->EntityMngr.UnregisterMap(map);
    }
}

TEST_CASE("ServerRejectsInvalidLastDatabaseFieldWithoutPublishingTheFirst", "[server][entity][database]")
{
    MAKE_ENTITY_LOADING_SERVER();

    auto cr {server->CreateCritter(critter_pid, false)};
    ident_t id {cr->GetId()};
    hstring critters {server->Hashes.to_hashed_string("Critters")};
    server->EntityMngr.MakePersistent(cr, true, true);
    server->DbStorage.Update(critters, id, "UnrelatedField", AnyData::Value {int64_t {11}});

    vector<DataBaseFieldUpdate> updates {};
    updates.emplace_back(DataBaseFieldUpdate {critters, id, "RejectedField", AnyData::Value {int64_t {7}}});
    updates.emplace_back(DataBaseFieldUpdate {critters, string {"invalid-key-type"}, "RejectedField", AnyData::Value {int64_t {9}}});
    CHECK_THROWS_AS(server->DbStorage.UpdateFields(std::move(updates)), DataBaseException);
    server->DbStorage.WaitCommitChanges();

    auto stored {server->DbStorage.Get(critters, id)};
    CHECK_FALSE(stored.Contains("RejectedField"));
    CHECK(stored["UnrelatedField"].AsInt64() == 11);
    server->CrMngr.DestroyCritter(cr);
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
