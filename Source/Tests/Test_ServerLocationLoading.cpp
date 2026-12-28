// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "DataBase-Memory.h"
#include "MapLoader.h"
#include "NetworkServer.h"
#include "PropertiesSerializer.h"
#include "Server.h"
#include "Test_BakerHelpers.h"

FO_BEGIN_NAMESPACE

void Server_Location_Regenerate(ptr<Location> self);
void Server_Game_MoveItems(ptr<ServerEngine> server, readonly_vector<nptr<Item>> items, ptr<Critter> toCr);
void Server_Game_MoveItems(ptr<ServerEngine> server, readonly_vector<nptr<Item>> items, ptr<Item> toCont, any_t stackId);

// The ids of a world by the names that the tests give to its entities
using StoredWorld = map<string, ident_t>;

// Every record of the world by collection and id
using StoredRecords = map<pair<string, int64_t>, AnyData::Document>;

static constexpr auto CONTINUE_EVENT {Entity::EventResult::ContinueChain};
static constexpr auto STOP_EVENT {Entity::EventResult::StopChain};

// One change as the storage has received it
struct RecordedWrite
{
    DataBaseChangeType Type {};
    pair<string, int64_t> Record {};
    AnyData::Document Doc {};
};

static auto MakeLocationLoadingSettings(string_view storage = "Memory") -> GlobalSettings
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedServerSettings(settings);
    BakerTests::OverrideSetting(settings.Server.DbStorage, string {storage});
    BakerTests::OverrideSetting(settings.DataBase.ReconnectRetryPeriod, int32_t {1});
    BakerTests::OverrideSetting(settings.Server.WriteHealthFile, false);
    BakerTests::OverrideSetting(settings.Server.WorkerThreads, int32_t {1});
    BakerTests::OverrideSetting(settings.Common.Packaged, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
    return settings;
}

static auto MakeLocationLoadingResources(string_view script_source = "void LocationLoadingFixtureEntry() {}") -> FileSystem
{
    // Every kind of entity can hold records, and a record can hold records of its own
    vector<uint8_t> metadata {BakerTests::MakeMetadataBlob({
        {"Entity", {{"StoredRecord"}, {"StoredChild"}}},
        {"EntityHolder",
            {
                {"Server", "Location", "StoredRecord", "LocationRecords", "Persistent"},
                {"Server", "Location", "StoredRecord", "OtherLocationRecords", "Persistent"},
                {"Server", "Location", "StoredRecord", "TemporaryRecords"},
                {"Server", "Map", "StoredRecord", "MapRecords", "Persistent"},
                {"Server", "Critter", "StoredRecord", "CritterRecords", "Persistent"},
                {"Server", "Item", "StoredRecord", "ItemRecords", "Persistent"},
                {"Server", "StoredRecord", "StoredChild", "NestedRecords", "Persistent"},
            }},
        {"MigrationRule",
            {
                {"Proto", "Location", "Remove", "RetiredLocation"},
                {"Proto", "Map", "Remove", "RetiredMap"},
                {"Proto", "Critter", "Remove", "RetiredCritter"},
                {"Proto", "Item", "Remove", "RetiredItem"},
                {"Proto", "Critter", "Rename", "FormerCritter", "StoredCritter"},
                {"Property", "Critter", "Rename", "FormerScaleFactor", "ScaleFactor"},
            }},
    })};
    auto compiler_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("LocationLoadingCompiler")};
    compiler_source->AddFile("Metadata.fometa-server", metadata);

    FileSystem compiler_resources {};
    compiler_resources.AddCustomSource(std::move(compiler_source));
    BakerServerEngine proto_engine {compiler_resources};

    auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("LocationLoadingRuntime")};
    source->AddFile("Metadata.fometa-server", metadata);
#if FO_ANGELSCRIPT_SCRIPTING
    source->AddFile("LocationLoading.fos-bin-server", BakerTests::CompileInlineScripts(&proto_engine, "LocationLoadingScripts", {{"Scripts/LocationLoading.fos", string {script_source}}}, [](string_view message) { FAIL(message); }));
#else
    ignore_unused(script_source);
#endif

    auto type_name {[&proto_engine](string_view name) { return proto_engine.Hashes.to_hashed_string(name); }};
    vector<pair<string, function<void(ProtoLocation&)>>> location_protos {};
    location_protos.emplace_back("StoredLocation", [](ProtoLocation&) { });
    location_protos.emplace_back("DistantLocation", [](ProtoLocation&) { });
    source->AddFile("StoredLocation.fopro-bin-server", BakerTests::MakeMultiProtoResourceBlob<ProtoLocation>(proto_engine, type_name("Location"), location_protos));
    source->AddFile("StoredCritter.fopro-bin-server", BakerTests::MakeSingleProtoResourceBlob<ProtoCritter>(proto_engine, type_name("Critter"), "StoredCritter"));
    source->AddFile("StoredItem.fopro-bin-server", BakerTests::MakeSingleProtoResourceBlob<ProtoItem>(proto_engine, type_name("Item"), "StoredItem"));

    vector<pair<string, function<void(ProtoMap&)>>> map_protos {};
    map_protos.emplace_back("StoredMap", [](ProtoMap& proto) { proto.SetSize(msize {50, 50}); });
    source->AddFile("StoredMap.fopro-bin-server", BakerTests::MakeMultiProtoResourceBlob<ProtoMap>(proto_engine, type_name("Map"), map_protos));

    vector<uint8_t> map_data {};
    data_writer writer {data_writer(map_data)};
    writer.write<uint32_t>(BAKED_MAP_FILE_MAGIC);
    writer.write<uint32_t>(BAKED_MAP_FILE_VERSION);
    writer.write<uint32_t>(uint32_t {0}); // Hashes
    writer.write<uint32_t>(uint32_t {0}); // Critters
    writer.write<uint32_t>(uint32_t {0}); // Items
    source->AddFile("StoredMap.fomap-bin-server", map_data);

    FileSystem resources {};
    resources.AddCustomSource(std::move(source));
    return resources;
}

static auto WaitForLocationLoadingStartup(ptr<ServerEngine> server) -> bool
{
    nanotime deadline {nanotime::now() + std::chrono::seconds {30}};

    while (nanotime::now() < deadline) {
        if (server->IsStartingError()) {
            return false;
        }
        if (server->IsStarted()) {
            return true;
        }

        coarse_sleep(std::chrono::milliseconds {5});
    }

    return false;
}

#define MAKE_LOCATION_LOADING_SERVER() MAKE_LOCATION_LOADING_SERVER_IN("Memory")

#define MAKE_LOCATION_LOADING_SERVER_IN(storage) \
    GlobalSettings settings {MakeLocationLoadingSettings(storage)}; \
    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, MakeLocationLoadingResources())}; \
    auto shutdown {scope_exit([&server]() noexcept { \
        safe_call([&server] { \
            if (server->IsStarted()) { \
                server->Shutdown(); \
            } \
        }); \
    })}; \
    REQUIRE(WaitForLocationLoadingStartup(server)); \
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}})); \
    bool server_locked {true}; \
    auto unlock {scope_exit([&server, &server_locked]() noexcept { \
        if (server_locked) { \
            safe_call([&server] { server->Unlock(); }); \
        } \
    })}; \
    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }}; \
    size_t empty_count {server->EntityMngr.GetEntitiesCount()}; \
    ignore_unused(fn, empty_count)

// A persistent location with something in every place that can hold an entity
static auto CreateStoredWorld(ptr<ServerEngine> server, string_view loc_pid = "StoredLocation") -> StoredWorld
{
    auto fn {[&server](string_view name) { return server->Hashes.to_hashed_string(name); }};
    auto make_item {[&] { return server->ItemMngr.CreateItem(fn("StoredItem"), nullptr); }};
    auto make_record {[&](ptr<Entity> holder, string_view entry) { return server->EntityMngr.CreateCustomInnerEntity(holder, fn(entry), {}); }};

    auto loc {server->MapMngr.CreateLocation(fn(loc_pid), vector<hstring> {fn("StoredMap"), fn("StoredMap")})};
    auto maps {loc->GetMaps()};
    REQUIRE(maps.size() == 2);
    ptr<Map> map {maps[0]};
    ptr<Map> other_map {maps[1]};
    auto guard {server->CrMngr.CreateCritterOnMap(fn("StoredCritter"), nullptr, map, mpos {10, 10}, mdir {})};
    auto trader {server->CrMngr.CreateCritterOnMap(fn("StoredCritter"), nullptr, map, mpos {20, 10}, mdir {})};
    auto stranger {server->CrMngr.CreateCritterOnMap(fn("StoredCritter"), nullptr, other_map, mpos {30, 10}, mdir {})};
    auto bag {server->CrMngr.AddItemToCritter(trader, make_item(), false)};
    auto coin {bag->AddItemToContainer(make_item(), {})};
    auto chest {server->ItemMngr.CreateItemOnHex(map, mpos {40, 10}, mdir {}, fn("StoredItem"), nullptr)};
    auto jewel {chest->AddItemToContainer(make_item(), {})};
    auto location_record {make_record(loc, "LocationRecords")};
    auto map_record {make_record(map, "MapRecords")};
    auto trader_record {make_record(trader, "CritterRecords")};
    auto nested_record {make_record(trader_record, "NestedRecords")};
    auto jewel_record {make_record(jewel, "ItemRecords")};
    guard->SetScaleFactor(11);
    guard->SetLookDistance(50);
    trader->SetScaleFactor(22);

    server->EntityMngr.MakePersistent(loc, true, true);
    server->DbStorage.WaitCommitChanges();

    return {
        {"Location", loc->GetId()},
        {"Map", map->GetId()},
        {"OtherMap", other_map->GetId()},
        {"Guard", guard->GetId()},
        {"Trader", trader->GetId()},
        {"Stranger", stranger->GetId()},
        {"Bag", bag->GetId()},
        {"Coin", coin->GetId()},
        {"Chest", chest->GetId()},
        {"Jewel", jewel->GetId()},
        {"LocationRecord", location_record->GetId()},
        {"MapRecord", map_record->GetId()},
        {"TraderRecord", trader_record->GetId()},
        {"NestedRecord", nested_record->GetId()},
        {"JewelRecord", jewel_record->GetId()},
    };
}

static auto ReadRecords(ptr<ServerEngine> server) -> StoredRecords
{
    server->DbStorage.WaitCommitChanges();
    StoredRecords records {};

    for (string_view collection : {"Locations", "Maps", "Critters", "Items", "StoredRecords", "StoredChilds"}) {
        hstring collection_name {server->Hashes.to_hashed_string(collection)};

        for (ident_t id : server->DbStorage.GetAllIntIds(collection_name)) {
            records.emplace(pair {string {collection}, id.underlying_value()}, server->DbStorage.Get(collection_name, id));
        }
    }

    return records;
}

// What has changed between two states of the database, one line per record or field
static auto CompareRecords(const StoredWorld& world, const StoredRecords& before, const StoredRecords& after) -> string
{
    auto name_record {[&world](const pair<string, int64_t>& key) -> string {
        for (const auto& [name, id] : world) {
            if (id.underlying_value() == key.second) {
                return name;
            }
        }

        return strex("{} {}", key.first, key.second).str();
    }};
    string changes {};

    for (const auto& [key, doc] : before) {
        auto it {after.find(key)};

        if (it == after.end()) {
            changes += strex("-{}\n", name_record(key)).str();
            continue;
        }

        for (const auto& [field, value] : doc) {
            if (!it->second.Contains(field) || !(it->second[field] == value)) {
                changes += strex("{}.{}: {} -> {}\n", name_record(key), field, AnyData::ValueToString(value), it->second.Contains(field) ? AnyData::ValueToString(it->second[field]) : "none").str();
            }
        }

        for (const auto& [field, value] : it->second) {
            if (!doc.Contains(field)) {
                changes += strex("{}.{}: none -> {}\n", name_record(key), field, AnyData::ValueToString(value)).str();
            }
        }
    }

    for (const auto& [key, doc] : after) {
        if (!before.contains(key)) {
            changes += strex("+{}\n", name_record(key)).str();
        }
    }

    return changes;
}

// What the record of a critter says about its place, nothing in a record of an older world
static auto ReadPlacement(const StoredRecords& records, ident_t cr_id) -> optional<bool>
{
    const auto& record {records.at(pair {string {"Critters"}, cr_id.underlying_value()})};
    return record.Contains("_InLocation") ? optional<bool> {record["_InLocation"].AsBool()} : std::nullopt;
}

// Follows the lists from the locations to the critters, as the loader does
static auto IsListedInLocation(const StoredRecords& records, ident_t cr_id) -> bool
{
    auto lists {[](const AnyData::Document& doc, const string& field, int64_t id) { //
        return doc.Contains(field) && std::ranges::any_of(doc[field].AsArray(), [id](const AnyData::Value& listed_id) { return listed_id.AsInt64() == id; });
    }};

    for (const auto& [loc_key, loc_doc] : records) {
        for (const auto& [map_key, map_doc] : records) {
            if (loc_key.first == "Locations" && map_key.first == "Maps" && lists(loc_doc, "MapIds", map_key.second) && lists(map_doc, "CritterIds", cr_id.underlying_value())) {
                return true;
            }
        }
    }

    return false;
}

// Leaves the records of critters as they were before they told their place
static void ForgetPlacements(ptr<ServerEngine> server, const optional<AnyData::Value>& damaged_value)
{
    hstring collection_name {server->Hashes.to_hashed_string("Critters")};

    for (ident_t id : server->DbStorage.GetAllIntIds(collection_name)) {
        auto record {server->DbStorage.Get(collection_name, id)};
        record.Erase("_InLocation");

        if (damaged_value) {
            record.Assign("_InLocation", damaged_value->Copy());
        }

        server->DbStorage.Delete(collection_name, id);
        server->DbStorage.Insert(collection_name, id, record);
    }
}

// The names of the entities that are in memory
static auto GetLoadedNames(ptr<ServerEngine> server, const StoredWorld& world) -> vector<string>
{
    vector<string> names {};

    for (const auto& [name, id] : world) {
        if (server->EntityMngr.GetEntity(id)) {
            names.emplace_back(name);
        }
    }

    return names;
}

// Everything that is logged while the object lives
class LogRecorder final
{
public:
    LogRecorder()
    {
        logging::set_callback(NAME, [this](logging::type, string_view message, nptr<const stack_trace::catched_data>) {
            scoped_lock locker {_locker};
            _log += message;
        });
    }
    LogRecorder(const LogRecorder&) = delete;
    LogRecorder(LogRecorder&&) noexcept = delete;
    auto operator=(const LogRecorder&) = delete;
    auto operator=(LogRecorder&&) noexcept = delete;
    ~LogRecorder() { logging::set_callback(NAME, {}); }

    [[nodiscard]] auto Contains(string_view message) const -> bool
    {
        scoped_lock locker {_locker};
        return _log.find(message) != string::npos;
    }

private:
    static constexpr string_view NAME {"location-loading-test"};

    mutable mutex _locker {};
    string _log {};
};

// Runs the callback on every fire of the event while the returned guard lives
template<typename Event>
static auto OnFire(Event& event, Entity::EventCallback callback)
{
    static uintptr_t last_subscription {};
    uintptr_t subscription {++last_subscription};

    Entity::EventCallbackData callback_data {};
    callback_data.Callback = std::move(callback);
    callback_data.SubscriptionPtr = subscription;
    callback_data.HasExplicitResult = true;
    event.Subscribe(std::move(callback_data));

    return scope_exit([&event, subscription]() noexcept { event.Unsubscribe(subscription); });
}

// Runs the action with the entity that the event is about
template<typename Event, typename Action>
static auto OnEvent(Event& event, Action action)
{
    return OnFire(event, [action = std::move(action)](FuncCallData& call) mutable {
        ptr<void> entity_data {call.ArgsData[0]};
        return action(make_nptr(*cast_from_void<Entity**>(entity_data.get())));
    });
}

TEST_CASE("ServerLocationComesBackAsItWas", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    auto records {ReadRecords(server)};
    REQUIRE(records.size() == world.size());
    REQUIRE(GetLoadedNames(server, world).size() == world.size());

    LogRecorder log {};

    // Repeated, because a leftover of one round would show in the next one
    for (int32_t round {0}; round < 3; round++) {
        CAPTURE(round);
        auto loc {server->EntityMngr.GetLocation(world.at("Location"))};
        REQUIRE(loc);

        // The lock of the location covers everything in it
        auto sync {server->RequireCurrentSyncContext()};
        sync->SyncEntity(loc);
        auto old_entities {server->EntityMngr.GetEntityTree(loc)};
        REQUIRE(old_entities.size() == world.size());

        server->UnloadLocation(loc);
        CHECK(sync->GetHeldEntities().size() == 1);
        CHECK(loc->IsDestroyed());

        // Nobody else has the old entities any more, and nothing is left behind them
        for (auto& entity : old_entities) {
            CAPTURE(entity->GetTypeName(), entity->GetId());
            CHECK(entity->IsDestroyed());
            CHECK_FALSE(entity->GetParentRaw());
            CHECK_FALSE(entity->HasInnerEntities());
            CHECK((entity == loc || entity->GetRefCount() == 1));
        }

        // The last reference reports every link that an entity still has
        old_entities.clear();
        CHECK_FALSE(log.Contains("during destruction"));

        CHECK(GetLoadedNames(server, world).empty());
        CHECK(server->EntityMngr.GetEntitiesCount() == empty_count);
        CHECK(CompareRecords(world, records, ReadRecords(server)).empty());

        size_t requests_before {server->DbStorage.GetDbRequestsTotal()};
        auto result {OwnershipResult::NotFound};
        auto loaded {server->TryLoadLocation(world.at("Location"), result)};
        REQUIRE(loaded);
        CHECK(result == OwnershipResult::Granted);
        CHECK(loaded != loc);

        CHECK(sync->GetHeldEntities().size() == 2);
        CHECK(sync->GetHeldEntities().back() == loaded);

        // One read per type and level: the location; maps and its record; critters, items and the record of the map;
        // items and records; items, records and the nested record. Nothing is written
        server->DbStorage.WaitCommitChanges();
        CHECK(server->DbStorage.GetDbRequestsTotal() - requests_before == 11);
        CHECK(GetLoadedNames(server, world).size() == world.size());
        CHECK(server->EntityMngr.GetEntitiesCount() == empty_count + world.size());
        CHECK(CompareRecords(world, records, ReadRecords(server)).empty());

        // The memory holds what the records say
        for (auto& entity : server->EntityMngr.GetEntityTree(loaded)) {
            CAPTURE(entity->GetTypeName(), entity->GetId());
            CHECK(entity->IsPersistent());

            nptr<const Properties> base {};
            auto with_proto {entity.dyn_cast<EntityWithProto>()};

            if (with_proto) {
                base = with_proto->GetProto()->GetProperties();
            }

            auto doc {PropertiesSerializer::SaveToDocument(entity->GetProperties(), base, server->Hashes, *server)};

            if (with_proto) {
                doc.Emplace("_Proto", AnyData::Value {string {with_proto->GetProto()->GetName()}});
            }
            if (entity.dyn_cast<Critter>()) {
                doc.Emplace("_InLocation", AnyData::Value {true});
            }

            CHECK(doc == records.at(pair {string {entity->GetTypeNamePlural().as_str()}, entity->GetId().underlying_value()}));
        }

        auto map {server->EntityMngr.GetMap(world.at("Map"))};
        auto guard {server->EntityMngr.GetCritter(world.at("Guard"))};
        auto trader {server->EntityMngr.GetCritter(world.at("Trader"))};
        auto coin {server->EntityMngr.GetItem(world.at("Coin"))};
        auto nested_record {server->EntityMngr.GetCustomEntity(fn("StoredChild"), world.at("NestedRecord"))};
        REQUIRE(map);
        REQUIRE(guard);
        REQUIRE(trader);
        REQUIRE(coin);
        REQUIRE(nested_record);
        CHECK(map->GetLocation() == loaded);
        CHECK(map->GetCritters().size() == 2);
        CHECK(trader->GetParent<Map>() == map);
        CHECK(trader->GetMapId() == map->GetId());
        CHECK(map->IsCritterOnHex(trader->GetHex(), trader));
        CHECK(coin->GetParent()->GetId() == world.at("Bag"));
        CHECK(nested_record->GetParent()->GetId() == world.at("TraderRecord"));
        CHECK(guard->GetScaleFactor() == 11);
        CHECK(guard->IsSeeCritter(trader->GetId()));
        // Critters without a stored position come back side by side
        CHECK(trader->IsSeeCritter(guard->GetId()) == (FO_PERSISTENT_CRITTER_POSITION == 0));
        CHECK(guard->CanSeeItemOnMap(require_refcount_ptr(server->EntityMngr.GetItem(world.at("Chest")))));
        CHECK(loaded->IsInitCalled());
        CHECK(map->IsInitCalled());
        CHECK(trader->IsInitCalled());
        CHECK(coin->IsInitCalled());
        CHECK_FALSE(trader->IsMapTransfersLocked());
    }

    auto loc {server->EntityMngr.GetLocation(world.at("Location"))};
    REQUIRE(loc);
    auto repeated_result {OwnershipResult::None};
    CHECK_FALSE(server->TryLoadLocation(world.at("Location"), repeated_result));
    CHECK(repeated_result == OwnershipResult::AlreadyLoaded);

    server->MapMngr.DestroyLocation(loc);
    CHECK(ReadRecords(server).empty());
    CHECK(server->EntityMngr.GetEntitiesCount() == empty_count);
}

TEST_CASE("ServerLocationLoadingReportsEventsInOrder", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    vector<string> log {};
    auto note {[&log, &world](string_view event_name) {
        return [&log, &world, event_name](nptr<Entity> entity) {
            for (const auto& [name, id] : world) {
                if (id == entity->GetId()) {
                    log.emplace_back(strex("{} {}", event_name, name).str());
                }
            }

            return CONTINUE_EVENT;
        };
    }};
    auto on_location_init {OnEvent(server->OnLocationInit, note("Init"))};
    auto on_location_finish {OnEvent(server->OnLocationFinish, note("Finish"))};
    auto on_location_load {OnEvent(server->OnLocationLoad, note("Load"))};
    auto on_location_unload {OnEvent(server->OnLocationUnload, note("Unload"))};
    auto on_map_init {OnEvent(server->OnMapInit, note("Init"))};
    auto on_map_finish {OnEvent(server->OnMapFinish, note("Finish"))};
    auto on_map_critter_out {OnEvent(server->OnMapCritterOut, note("CritterOut"))};
    auto on_critter_pre_load {OnEvent(server->OnCritterPreLoad, note("PreLoad"))};
    auto on_critter_init {OnEvent(server->OnCritterInit, note("Init"))};
    auto on_critter_finish {OnEvent(server->OnCritterFinish, note("Finish"))};
    auto on_critter_load {OnEvent(server->OnCritterLoad, note("Load"))};
    auto on_critter_unload {OnEvent(server->OnCritterUnload, note("Unload"))};
    auto on_item_init {OnEvent(server->OnItemInit, note("Init"))};
    auto on_item_finish {OnEvent(server->OnItemFinish, note("Finish"))};

    server->UnloadLocation(require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location"))));
    CHECK(log == vector<string> {"Unload Location", "Unload Guard", "Unload Trader", "Unload Stranger"});
    log.clear();

    // The rest of the location is in place when scripts see a critter that waits for its map
    auto on_ready_critter {OnEvent(server->OnCritterPreLoad, [&](nptr<Entity> entity) {
        auto cr {require_refcount_ptr(entity.dyn_cast<Critter>().try_hold_ref())};
        CHECK(cr->IsPersistent());
        CHECK_FALSE(cr->IsInitCalled());
        CHECK_FALSE(cr->GetMapId());
        CHECK(cr->GetPendingMap());
        CHECK(cr->IsMapTransfersLocked());
        CHECK(GetLoadedNames(server, world).size() == world.size());
        CHECK_FALSE(cr->GetPendingMap()->GetCritter(cr->GetId()));
        CHECK(vec_exists(cr->GetPendingMap()->GetCritterIds(), cr->GetId()));
        CHECK(cr->GetInvItems().size() == (cr->GetId() == world.at("Trader") ? 1 : 0));
        return CONTINUE_EVENT;
    })};

    auto result {OwnershipResult::NotFound};
    REQUIRE(server->TryLoadLocation(world.at("Location"), result));
    CHECK(log == vector<string> {"PreLoad Guard", "PreLoad Trader", "PreLoad Stranger", "Init Location", "Init Map", "Init Guard", "Init Trader", "Init Bag", "Init Coin", "Init Chest", "Init Jewel", "Init OtherMap", "Init Stranger", "Load Location"});
}

TEST_CASE("ServerLocationLoadingFollowsPreLoadHandlers", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    auto records {ReadRecords(server)};
    server->UnloadLocation(require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location"))));

    vector<string> pre_loaded {};
    map<string, function<Entity::EventResult(ptr<Critter>)>> actions {};
    auto on_pre_load {OnEvent(server->OnCritterPreLoad, [&](nptr<Entity> entity) {
        auto cr {require_refcount_ptr(entity.dyn_cast<Critter>().try_hold_ref())};

        for (const auto& [name, id] : world) {
            if (id == cr->GetId()) {
                pre_loaded.emplace_back(name);

                if (auto it {actions.find(name)}; it != actions.end()) {
                    return it->second(cr);
                }
            }
        }

        return CONTINUE_EVENT;
    })};

    auto get_map {[&](string_view name) { return require_refcount_ptr(server->EntityMngr.GetMap(world.at(string {name}))); }};
    auto get_critter {[&](string_view name) { return require_refcount_ptr(server->EntityMngr.GetCritter(world.at(string {name}))); }};
    LogRecorder log {};
    auto load {[&](OwnershipResult expected_result) -> refcount_nptr<Location> {
        auto result {OwnershipResult::Unavailable};
        auto loc {server->TryLoadLocation(world.at("Location"), result)};
        CHECK(result == expected_result);
        CHECK(static_cast<bool>(loc) == (expected_result == OwnershipResult::Granted));
        CHECK_FALSE(log.Contains("during destruction"));

        if (!loc) {
            CHECK(GetLoadedNames(server, world).empty());
            CHECK(server->EntityMngr.GetEntitiesCount() == empty_count);
        }

        return loc;
    }};

    // A world that has come up with changes goes away and comes back as its records say
    auto check_reload {[&](const vector<string>& stored_names, string_view expected_changes) {
        actions.clear();
        auto changed_records {ReadRecords(server)};
        CHECK(changed_records.size() == stored_names.size());
        server->UnloadLocation(require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location"))));
        CHECK(server->EntityMngr.GetEntitiesCount() == empty_count);
        (void)load(OwnershipResult::Granted);
        CHECK(GetLoadedNames(server, world) == stored_names);
        CHECK(CompareRecords(world, changed_records, ReadRecords(server)) == expected_changes);
    }};

    SECTION("RefusalLeavesNothingInMemory")
    {
        string expected_changes {"Guard.ScaleFactor: 11 -> 12\n"};
        actions["Guard"] = [](ptr<Critter> cr) {
            cr->SetScaleFactor(12);
            return CONTINUE_EVENT;
        };

        SECTION("ByResult")
        {
            actions["Trader"] = [](ptr<Critter>) { return STOP_EVENT; };
        }
        SECTION("ByException")
        {
            actions["Trader"] = [](ptr<Critter>) -> Entity::EventResult { throw GenericException("The trader stays away"); };
        }
        SECTION("AfterChanges")
        {
            expected_changes += "Trader.ScaleFactor: 22 -> 23\n";
            actions["Trader"] = [&](ptr<Critter> cr) {
                cr->SetScaleFactor(23);
                return STOP_EVENT;
            };
        }

        (void)load(OwnershipResult::Rejected);
        CHECK(pre_loaded == vector<string> {"Guard", "Trader"});

        // What handlers have changed until then is saved, as in any other event
        CHECK(CompareRecords(world, records, ReadRecords(server)) == expected_changes);
        actions.clear();
        (void)load(OwnershipResult::Granted);
        CHECK(GetLoadedNames(server, world).size() == world.size());
        CHECK(get_critter("Guard")->GetScaleFactor() == 12);
    }

    SECTION("CritterIsDestroyed")
    {
        SECTION("ByItsOwnHandler")
        {
            actions["Trader"] = [&](ptr<Critter> cr) {
                server->CrMngr.DestroyCritter(cr);
                return CONTINUE_EVENT;
            };
        }
        SECTION("WhileItWaits")
        {
            actions["Guard"] = [&](ptr<Critter>) {
                server->CrMngr.DestroyCritter(get_critter("Trader"));
                return CONTINUE_EVENT;
            };
        }

        (void)load(OwnershipResult::Granted);
        vector<string> names {"Chest", "Guard", "Jewel", "JewelRecord", "Location", "LocationRecord", "Map", "MapRecord", "OtherMap", "Stranger"};
        CHECK(GetLoadedNames(server, world) == names);
        CHECK(CompareRecords(world, records, ReadRecords(server)) == strex("-Trader\n-Bag\n-Coin\nMap.CritterIds: {} {} -> {}\n-NestedRecord\n-TraderRecord\n", world.at("Guard"), world.at("Trader"), world.at("Guard")).str());
        check_reload(names, "");
    }

    SECTION("ContentGrows")
    {
        ident_t purse_id {};
        ident_t barrel_id {};
        actions["Trader"] = [&](ptr<Critter> cr) {
            purse_id = server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(fn("StoredItem"), nullptr), false)->GetId();
            barrel_id = server->ItemMngr.CreateItemOnHex(get_map("OtherMap"), mpos {1, 1}, mdir {}, fn("StoredItem"), nullptr)->GetId();
            return CONTINUE_EVENT;
        };

        (void)load(OwnershipResult::Granted);
        CHECK(get_critter("Trader")->GetInvItems().size() == 2);
        CHECK(get_map("OtherMap")->GetItems().size() == 1);
        world.emplace("Purse", purse_id);
        world.emplace("Barrel", barrel_id);
        check_reload(GetLoadedNames(server, world), "");
        CHECK(GetLoadedNames(server, world).size() == world.size());
    }

    SECTION("PositionLeavesTheMap")
    {
        actions["Trader"] = [&](ptr<Critter> cr) {
            cr->SetHex(mpos {7, 300});
            return CONTINUE_EVENT;
        };

        (void)load(OwnershipResult::Granted);
        CHECK(get_critter("Trader")->GetHex() == mpos {7, 49});
        CHECK(get_map("Map")->IsCritterOnHex(mpos {7, 49}, get_critter("Trader")));
    }

    // The one who has got to his place already goes with the refused location too
    SECTION("NobodyOfTheLocationBecomesTemporary")
    {
        actions["Trader"] = [&](ptr<Critter>) {
            CHECK_THROWS_WITH(server->EntityMngr.MakePersistent(get_critter("Guard"), false, true), Catch::Matchers::ContainsSubstring("Entity can't become temporary while its location is being loaded"));
            return STOP_EVENT;
        };

        (void)load(OwnershipResult::Rejected);
        CHECK(CompareRecords(world, records, ReadRecords(server)).empty());
        actions.clear();
        (void)load(OwnershipResult::Granted);
        CHECK(GetLoadedNames(server, world).size() == world.size());
    }

    // Whatever another handler refuses later, the records bring back the same location
    SECTION("EverybodyComesToTheStoredPlace")
    {
        int32_t refusals {0};
        auto expect_refusal {[&refusals](string_view reason, const function<void()>& action) {
            CHECK_THROWS_WITH(action(), Catch::Matchers::ContainsSubstring(std::string {reason}));
            refusals++;
        }};

        actions["Trader"] = [&](ptr<Critter> cr) {
            auto loc {require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location")))};
            expect_refusal("Location can't be destroyed while it is being loaded", [&] { server->MapMngr.DestroyLocation(loc); });
            expect_refusal("Map can't be destroyed while its location is being loaded", [&] { server->MapMngr.DestroyMap(get_map("Map")); });
            expect_refusal("Map can't be destroyed while its location is being loaded", [&] { server->MapMngr.DestroyMap(get_map("OtherMap")); });

            auto map {get_map("Map")};
            auto stranger {get_critter("Stranger")};

            for (ptr<ServerEntity> entity : vector<ptr<ServerEntity>> {loc, map, cr, stranger}) {
                expect_refusal("Entity can't become temporary while its location is being loaded", [&] { server->EntityMngr.MakePersistent(entity, false, true); });
            }

            expect_refusal("Critter transfers locked", [&] { server->MapMngr.TransferToMap(cr, get_map("OtherMap"), mpos {1, 1}, mdir {}, std::nullopt); });
            expect_refusal("Critter transfers locked", [&] { server->MapMngr.TransferOffMap(cr, {}); });
            expect_refusal("Critter is still being loaded and has no place yet", [&] { server->UnloadCritter(cr); });
            expect_refusal("Critter that is being loaded with its map cannot be given to a player", [&] { cr->MarkIsForPlayer(); });
            expect_refusal("Critter transfers locked", [&] { server->MapMngr.TransferToMap(get_critter("Stranger"), get_map("Map"), mpos {1, 1}, mdir {}, std::nullopt); });
            expect_refusal("Critter is still being loaded and has no place yet", [&] { server->UnloadCritter(get_critter("Stranger")); });
            expect_refusal("Location is not initialized yet", [&] { server->UnloadLocation(loc); });
            return CONTINUE_EVENT;
        };

        (void)load(OwnershipResult::Granted);
        CHECK(refusals == 14);
        CHECK(GetLoadedNames(server, world).size() == world.size());
        CHECK(CompareRecords(world, records, ReadRecords(server)).empty());
        CHECK(get_critter("Trader")->GetParent<Map>() == get_map("Map"));
        CHECK(get_critter("Stranger")->GetParent<Map>() == get_map("OtherMap"));
    }
}

// Whoever is on a map of a refused location leaves the memory with it, so nobody else may be there by then
TEST_CASE("ServerLocationIsClosedUntilEverybodyIsInPlace", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    server->UnloadLocation(require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location"))));

    auto visitor {server->CreateCritter(fn("StoredCritter"), false)};
    auto hero {server->CreateCritter(fn("StoredCritter"), true)};
    ident_t hero_id {hero->GetId()};
    server->EntityMngr.MakePersistent(hero, true, true);
    server->UnloadCritter(hero);

    auto get_map {[&](string_view name) { return require_refcount_ptr(server->EntityMngr.GetMap(world.at(string {name}))); }};
    auto get_critter {[&](string_view name) { return require_refcount_ptr(server->EntityMngr.GetCritter(world.at(string {name}))); }};
    int32_t refusals {0};
    auto expect_refusal {[&refusals](string_view reason, const function<void()>& action) {
        CHECK_THROWS_WITH(action(), Catch::Matchers::ContainsSubstring(std::string {reason}));
        refusals++;
    }};

    bool accept {GENERATE(true, false)};
    CAPTURE(accept);
    auto result {OwnershipResult::Unavailable};

    {
        auto on_pre_load {OnEvent(server->OnCritterPreLoad, [&](nptr<Entity> entity) {
            if (entity->GetId() != world.at("Trader")) {
                return CONTINUE_EVENT;
            }

            // The guard is in its place already
            auto guard {get_critter("Guard")};
            auto map {get_map("Map")};
            expect_refusal("Critter can't enter or leave a location that is still being loaded", [&] { server->MapMngr.TransferToMap(visitor, map, mpos {1, 1}, mdir {}, std::nullopt); });
            expect_refusal("Critter can't enter or leave a location that is still being loaded", [&] { server->MapMngr.TransferOffMap(guard, visitor->GetId()); });
            expect_refusal("Critter of a location that is still being loaded cannot be given to a player", [&] { guard->MarkIsForPlayer(); });
            expect_refusal("Cannot restore critter in a location that is still being loaded", [&] { (void)server->LoadCritter(hero_id, true, map); });

            // Inside of the location everybody moves as ever
            server->MapMngr.TransferToMap(guard, get_map("OtherMap"), mpos {1, 1}, mdir {}, std::nullopt);
            return accept ? CONTINUE_EVENT : STOP_EVENT;
        })};

        CHECK(static_cast<bool>(server->TryLoadLocation(world.at("Location"), result)) == accept);
    }

    CHECK(refusals == 4);
    CHECK(result == (accept ? OwnershipResult::Granted : OwnershipResult::Rejected));
    CHECK_FALSE(visitor->IsDestroying());
    CHECK_FALSE(visitor->GetMapId());
    CHECK(visitor->GetOffMapGroup() == vector<ptr<Critter>> {visitor});
    CHECK_FALSE(server->EntityMngr.GetCritter(hero_id));

    if (!accept) {
        CHECK(GetLoadedNames(server, world).empty());
        CHECK(server->EntityMngr.GetEntitiesCount() == empty_count + 1);
        REQUIRE(server->TryLoadLocation(world.at("Location"), result));
    }

    CHECK(GetLoadedNames(server, world).size() == world.size());
    CHECK(get_map("Map")->GetCritterIds() == vector<ident_t> {world.at("Trader")});
    CHECK(get_map("OtherMap")->GetCritterIds() == vector<ident_t> {world.at("Stranger"), world.at("Guard")});

    // The location is complete, and the way in and out is open
    server->MapMngr.TransferToMap(visitor, get_map("Map"), mpos {1, 1}, mdir {}, std::nullopt);
    server->MapMngr.TransferOffMap(get_critter("Guard"), {});
    get_critter("Trader")->MarkIsForPlayer();
    CHECK(visitor->GetParent<Map>() == get_map("Map"));
    CHECK_FALSE(get_critter("Guard")->GetMapId());
}

// The records of a dying entity are gone already, and nobody would delete new ones
TEST_CASE("ServerDyingEntitiesGetNothingNew", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto loc {server->MapMngr.CreateLocation(fn("StoredLocation"), vector<hstring> {fn("StoredMap"), fn("StoredMap")})};
    auto maps {loc->GetMaps()};
    ptr<Map> map {maps[0]};
    ptr<Map> other_map {maps[1]};
    ident_t other_map_id {other_map->GetId()};
    auto cr {server->CrMngr.CreateCritterOnMap(fn("StoredCritter"), nullptr, map, mpos {10, 10}, mdir {})};
    int32_t events {0};

    auto check_records {[&](const vector<ident_t>& locs, const vector<ident_t>& stored_maps, const vector<ident_t>& critters) {
        server->DbStorage.WaitCommitChanges();
        CHECK(server->DbStorage.GetAllIntIds(fn("Locations")) == locs);
        CHECK(server->DbStorage.GetAllIntIds(fn("Maps")) == stored_maps);
        CHECK(server->DbStorage.GetAllIntIds(fn("Critters")) == critters);
    }};

    SECTION("RecordOfACritterWhoseMapBecomesPersistent")
    {
        server->EntityMngr.MakePersistent(cr, true, true);
        check_records({}, {}, {cr->GetId()});

        auto on_out {OnEvent(server->OnMapCritterOut, [&](nptr<Entity>) {
            server->EntityMngr.MakePersistent(map, true, true);
            events++;
            return CONTINUE_EVENT;
        })};
        server->CrMngr.DestroyCritter(cr);
        CHECK(events == 1);
        CHECK(map->GetCritterIds().empty());
        check_records({}, {map->GetId()}, {});
    }

    SECTION("RecordOfAMapWhoseLocationBecomesPersistent")
    {
        auto on_finish {OnEvent(server->OnMapFinish, [&](nptr<Entity> entity) {
            CHECK(entity == other_map);
            server->EntityMngr.MakePersistent(loc, true, true);
            events++;
            return CONTINUE_EVENT;
        })};
        server->MapMngr.DestroyMap(other_map);
        CHECK(events == 1);
        CHECK(loc->GetMapIds() == vector<ident_t> {map->GetId()});
        CHECK_FALSE(server->EntityMngr.GetMap(other_map_id));
        check_records({loc->GetId()}, {map->GetId()}, {cr->GetId()});
    }

    SECTION("InnerEntityOfACritter")
    {
        auto refuse {[&](nptr<Entity> entity) {
            size_t count {server->EntityMngr.GetEntitiesCount()};
            CHECK(entity == cr);
            CHECK_THROWS_WITH(server->EntityMngr.CreateCustomInnerEntity(cr, fn("CritterRecords"), {}), Catch::Matchers::ContainsSubstring("Cannot add an inner entity to an object that is being destroyed"));
            CHECK(server->EntityMngr.GetEntitiesCount() == count);
            events++;
            return CONTINUE_EVENT;
        }};
        auto on_finish {OnEvent(server->OnCritterFinish, refuse)};
        auto on_unload {OnEvent(server->OnCritterUnload, refuse)};

        SECTION("Destroyed")
        {
            server->CrMngr.DestroyCritter(cr);
        }
        SECTION("Unloaded")
        {
            server->UnloadCritter(cr);
        }

        CHECK(events == 1);
        CHECK(server->EntityMngr.GetEntitiesCount() == empty_count + 3);
    }
}

// The caller covers the critter that it loads, and not the place where a handler has sent it
TEST_CASE("ServerLoadedCritterStaysWhereHandlersSendIt", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto cr {server->CreateCritter(fn("StoredCritter"), false)};
    ident_t cr_id {cr->GetId()};
    server->EntityMngr.MakePersistent(cr, true, true);
    server->UnloadCritter(cr);

    refcount_nptr<Location> camp_loc {};
    refcount_nptr<Map> camp {};

    {
        ScopedSyncContext creation_sync {};
        camp_loc = server->MapMngr.CreateLocation(fn("StoredLocation"), vector<hstring> {fn("StoredMap")}).hold_ref();
        camp = camp_loc->GetMaps().front().hold_ref();
    }

    REQUIRE_FALSE(IsEntityAccessValid(camp, false));

    auto on_init {OnEvent(server->OnCritterInit, [&](nptr<Entity> entity) {
        ScopedSyncContext handler_sync {};
        handler_sync.Sync(camp_loc);
        server->MapMngr.TransferToMap(require_refcount_ptr(entity.dyn_cast<Critter>().try_hold_ref()), require_refcount_ptr(camp), mpos {5, 5}, mdir {}, std::nullopt);
        return CONTINUE_EVENT;
    })};
    refcount_nptr<Critter> loaded_cr {};

    SECTION("Tried")
    {
        auto result {OwnershipResult::Unavailable};
        loaded_cr = server->TryLoadCritter(cr_id, false, result);
        CHECK(result == OwnershipResult::Granted);
    }
    SECTION("Demanded")
    {
        loaded_cr = server->LoadCritter(cr_id, false).hold_ref();
    }

    REQUIRE(loaded_cr);
    CHECK_FALSE(loaded_cr->IsDestroying());
    CHECK(loaded_cr->GetMapId() == camp->GetId());

    // Without the map the unload is refused, and the critter plays on
    CHECK_THROWS_AS(server->UnloadCritter(require_refcount_ptr(loaded_cr)), ScriptException);
    CHECK_FALSE(loaded_cr->IsDestroying());

    {
        ScopedSyncContext unload_sync {};
        unload_sync.Sync(camp);
        CHECK(camp->GetCritter(cr_id) == loaded_cr);
        server->UnloadCritter(require_refcount_ptr(loaded_cr));
        CHECK_FALSE(camp->HasCritters());
    }

    CHECK(loaded_cr->IsDestroyed());
}

// Off the map nothing but the attachment holds these critters together, so the cover of one is not the cover of the other
TEST_CASE("ServerCritterIsUnloadedOnlyWithTheCoverOfItsCompany", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    vector<refcount_ptr<Critter>> company {};

    {
        ScopedSyncContext creation_sync {};

        for (int32_t i {0}; i < 2; i++) {
            auto cr {server->CreateCritter(fn("StoredCritter"), false)};
            server->EntityMngr.MakePersistent(cr, true, true);
            company.emplace_back(cr.hold_ref());
        }

        company[1]->AttachToCritter(company[0]);
    }

    for (auto& cr : company) {
        ScopedSyncContext single_sync {};
        single_sync.Sync(cr);
        CHECK_THROWS_AS(server->UnloadCritter(cr), ScriptException);
        CHECK_FALSE(cr->IsDestroying());
    }

    ScopedSyncContext company_sync {};
    company_sync.GetContext().SyncEntities(vector<ptr<ServerEntity>> {company[0], company[1]});
    CHECK(company[1]->GetIsAttached());
    server->UnloadCritter(company[1]);
    CHECK_FALSE(company[0]->HasAttachedCritters());
    server->UnloadCritter(company[0]);
    CHECK(server->EntityMngr.GetEntitiesCount() == empty_count);
}

// The record of an unloaded critter keeps its place, but not what scripts take from it on its way out. That belongs to somebody else by
// then or is gone, and a list that still names it would keep the critter out of the game
TEST_CASE("ServerUnloadedCritterKeepsNothingThatItGivesAway", "[server][entity][loading]")
{
    bool is_on_map {GENERATE(true, false)};
    CAPTURE(is_on_map);
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    auto loc {require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location")))};
    auto trader {require_refcount_ptr(server->EntityMngr.GetCritter(world.at("Trader")))};
    server->RequireCurrentSyncContext()->SyncEntities(vector<ptr<ServerEntity>> {loc, trader});

    auto map {require_refcount_ptr(server->EntityMngr.GetMap(world.at("Map")))};
    auto guard {require_refcount_ptr(server->EntityMngr.GetCritter(world.at("Guard")))};
    auto bag {require_refcount_ptr(server->EntityMngr.GetItem(world.at("Bag")))};
    auto record {require_refcount_ptr(server->EntityMngr.GetCustomEntity(fn("StoredRecord"), world.at("TraderRecord")))};
    auto give_item {[&] { return server->CrMngr.AddItemToCritter(trader, server->ItemMngr.CreateItem(fn("StoredItem"), nullptr), false).hold_ref(); }};
    auto kept_item {give_item()};
    auto dropped_item {give_item()};
    auto lost_item {give_item()};

    if (!is_on_map) {
        server->EntityMngr.MakePersistent(trader, true, true);
        server->MapMngr.TransferOffMap(trader, {});
    }

    int32_t events {};
    auto give_away {[&](nptr<Entity>) {
        (void)server->ItemMngr.MoveItem(bag, guard);
        (void)server->ItemMngr.MoveItem(dropped_item, map, mpos {25, 10}, mdir {});
        server->ItemMngr.DestroyItem(lost_item);
        server->EntityMngr.DestroyEntity(record);
        trader->SetScaleFactor(33);
        events++;
        return CONTINUE_EVENT;
    }};

    {
        auto on_map_out {OnEvent(server->OnMapCritterOut, give_away)};
        auto on_off_map_out {OnEvent(server->OnOffMapCritterOut, give_away)};
        server->UnloadCritter(trader);
    }

    CHECK(events == 1);
    CHECK(trader->IsDestroyed());
    CHECK(bag->GetCritterId() == guard->GetId());
    CHECK(dropped_item->GetMapId() == map->GetId());

    auto result {OwnershipResult::None};
    auto loaded {server->TryLoadCritter(world.at("Trader"), false, result)};
    CHECK(result == OwnershipResult::Granted);
    REQUIRE(loaded);
    CHECK(loaded->GetItemIds() == vector<ident_t> {kept_item->GetId()});
    CHECK(loaded->GetInvItems().size() == 1);
    CHECK_FALSE(loaded->HasInnerEntities());
    CHECK(loaded->GetScaleFactor() == 22); // The rest of what scripts change that late does not count

    // What he has given away comes back with its new holders
    server->UnloadLocation(loc);
    CHECK(server->TryLoadLocation(world.at("Location"), result));
    CHECK(result == OwnershipResult::Granted);
    CHECK(server->EntityMngr.GetItem(world.at("Coin")));
    CHECK(server->EntityMngr.GetItem(dropped_item->GetId()));
}

// Whoever unloads a critter covers the place that it is in, and not the one where a handler would like to send it. The way out of
// the place stays open, also together with the place itself
TEST_CASE("ServerCritterEntersNoMapDuringItsUnload", "[server][entity][loading]")
{
    bool for_player {GENERATE(false, true)};
    bool is_carried {GENERATE(false, true)};
    CAPTURE(for_player, is_carried);
    MAKE_LOCATION_LOADING_SERVER();

    auto camp_loc {server->MapMngr.CreateLocation(fn("StoredLocation"), vector<hstring> {fn("StoredMap")}).hold_ref()};
    auto camp {camp_loc->GetMaps().front().hold_ref()};
    auto place_critter {[&](mpos hex) {
        auto cr {server->CreateCritter(fn("StoredCritter"), for_player).hold_ref()};
        server->MapMngr.TransferToMap(cr, camp, hex, mdir {}, std::nullopt);
        return cr;
    }};
    auto cr {place_critter(mpos {10, 10})};
    ident_t cr_id {cr->GetId()};
    server->EntityMngr.MakePersistent(cr, true, true);
    auto traveller {cr};

    if (is_carried) {
        traveller = place_critter(mpos {11, 10});
        cr->AttachToCritter(traveller);
    }

    refcount_nptr<Location> shelter_loc {};
    refcount_nptr<Map> shelter {};

    {
        ScopedSyncContext creation_sync {};
        shelter_loc = server->MapMngr.CreateLocation(fn("StoredLocation"), vector<hstring> {fn("StoredMap")}).hold_ref();
        shelter = shelter_loc->GetMaps().front().hold_ref();
    }

    REQUIRE_FALSE(IsEntityAccessValid(shelter, false));

    int32_t events {0};
    auto unload_with {[&](const function<void()>& handler) {
        auto on_unload {OnEvent(server->OnCritterUnload, [&](nptr<Entity>) {
            handler();
            events++;
            return CONTINUE_EVENT;
        })};
        server->UnloadCritter(cr);
    }};
    auto get_stored_map {[&]() {
        auto record {server->DbStorage.Get(fn("Critters"), cr_id)};
        return record.Contains("MapId") ? ident_t {record["MapId"].AsInt64()} : ident_t {};
    }};

    SECTION("NoOtherMap")
    {
        unload_with([&]() {
            ScopedSyncContext handler_sync {};
            handler_sync.Sync(shelter_loc);

            if (is_carried) {
                server->MapMngr.TransferToMap(traveller, require_refcount_ptr(shelter), mpos {5, 5}, mdir {}, std::nullopt);
            }
            else {
                CHECK_THROWS_WITH(server->MapMngr.TransferToMap(traveller, require_refcount_ptr(shelter), mpos {5, 5}, mdir {}, std::nullopt), Catch::Matchers::ContainsSubstring("Critter that is being unloaded or destroyed can't enter another map"));
            }
        });
        CHECK(get_stored_map() == camp->GetId());
        CHECK_FALSE(camp->HasCritters());
    }
    SECTION("OffTheMap")
    {
        // A rider who is being unloaded lets the others go on alone
        unload_with([&]() { server->MapMngr.TransferOffMap(traveller, {}); });
        CHECK(get_stored_map() == (is_carried ? camp->GetId() : ident_t {}));
        CHECK_FALSE(camp->HasCritters());
    }
    SECTION("WithoutItsLocation")
    {
        unload_with([&]() { server->MapMngr.DestroyLocation(camp_loc); });
        CHECK_FALSE(get_stored_map());
        CHECK(camp->IsDestroyed());
    }

    CHECK(events == 1);
    CHECK(cr->IsDestroyed());

    if (is_carried) {
        CHECK(traveller->IsDestroyed() == (camp->IsDestroyed() && !for_player));
    }
    if (!traveller->IsDestroyed()) {
        CHECK_FALSE(traveller->HasAttachedCritters());
    }

    {
        ScopedSyncContext shelter_sync {};
        shelter_sync.Sync(shelter_loc);
        CHECK_FALSE(shelter->GetCritter(cr_id));
    }

    auto result {OwnershipResult::Unavailable};
    CHECK(server->TryLoadCritter(cr_id, for_player, result));
    CHECK(result == OwnershipResult::Granted);
}

// On its way into the world a critter is nowhere yet, so nobody travels with it and no player plays it
TEST_CASE("ServerLoadedCritterGetsCompanyOnlyInItsPlace", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto net_connection {NetworkServer::CreateDummyConnection(server->Settings, NetworkServer::DummyConnectionState::Connected)};
    auto connection {safe_alloc::make_shared<ServerConnection>(server->Settings, std::move(net_connection), BakerTests::MakeTestChannelIdentity())};
    auto player {safe_alloc::make_refcounted<Player>(server, ident_t {}, std::move(connection))};
    auto cr {server->CreateCritter(fn("StoredCritter"), true)};
    ident_t cr_id {cr->GetId()};
    server->EntityMngr.MakePersistent(cr, true, true);
    server->UnloadCritter(cr);
    auto guide {server->CreateCritter(fn("StoredCritter"), false).hold_ref()};
    server->RequireCurrentSyncContext()->SyncEntities(vector<ptr<ServerEntity>> {guide, player});

    int32_t events {0};
    auto on_pre_load {OnEvent(server->OnCritterPreLoad, [&](nptr<Entity> entity) {
        auto loaded_cr {require_refcount_ptr(entity.dyn_cast<Critter>().try_hold_ref())};
        CHECK_FALSE(loaded_cr->HasPlace());
        CHECK_THROWS_WITH(loaded_cr->AttachToCritter(guide), Catch::Matchers::ContainsSubstring("Critter that is still being loaded cannot be attached"));
        CHECK_THROWS_WITH(guide->AttachToCritter(loaded_cr), Catch::Matchers::ContainsSubstring("Critter that is still being loaded cannot be attached"));
        CHECK_THROWS_WITH(server->SwitchPlayerCritter(player, loaded_cr), Catch::Matchers::ContainsSubstring("Critter is still being loaded and has no place yet"));
        events++;
        return CONTINUE_EVENT;
    })};

    auto loaded_cr {server->LoadCritter(cr_id, true)};
    CHECK(events == 1);
    CHECK(loaded_cr->HasPlace());
    CHECK_FALSE(loaded_cr->GetIsAttached());
    CHECK_FALSE(loaded_cr->HasAttachedCritters());
    CHECK_FALSE(loaded_cr->GetPlayer());
    CHECK_FALSE(guide->GetIsAttached());

    server->SwitchPlayerCritter(player, loaded_cr);
    CHECK(loaded_cr->GetPlayer() == player);
    server->SwitchPlayerCritter(player, nullptr);
    guide->AttachToCritter(loaded_cr);
    CHECK(loaded_cr->HasAttachedCritters());
    server->UnloadCritter(loaded_cr);
    CHECK_FALSE(guide->GetIsAttached());
    server->CrMngr.DestroyCritter(guide);
    CHECK(server->EntityMngr.GetEntitiesCount() == empty_count);
}

// A handler can take away the map where the critter is about to come back. The critter goes with nothing lost and can be loaded
// without the map
TEST_CASE("ServerCritterIsNotRestoredOnAMapThatIsGone", "[server][entity][loading]")
{
    bool for_player {GENERATE(false, true)};
    CAPTURE(for_player);
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    ident_t cr_id {world.at("Trader")};
    auto loc {require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location")))};
    auto map {require_refcount_ptr(server->EntityMngr.GetMap(world.at("Map")))};
    server->UnloadCritter(require_refcount_ptr(server->EntityMngr.GetCritter(cr_id)));
    auto record {server->DbStorage.Get(fn("Critters"), cr_id)};
    CHECK(record["MapId"].AsInt64() == map->GetId().underlying_value());

    auto load_without_map {[&](const function<void()>& handler) {
        auto on_pre_load {OnEvent(server->OnCritterPreLoad, [&](nptr<Entity>) {
            handler();
            return CONTINUE_EVENT;
        })};
        CHECK_THROWS_WITH(server->LoadCritter(cr_id, for_player, map), Catch::Matchers::ContainsSubstring("Target map is gone"));
    }};

    SECTION("DestroyedAlone")
    {
        load_without_map([&]() { server->MapMngr.DestroyMap(map); });
        CHECK_FALSE(loc->IsDestroyed());
    }
    SECTION("DestroyedWithItsLocation")
    {
        load_without_map([&]() { server->MapMngr.DestroyLocation(loc); });
        CHECK(loc->IsDestroyed());
    }
    SECTION("Unloaded")
    {
        load_without_map([&]() { server->UnloadLocation(loc); });
        CHECK(loc->IsDestroyed());
    }

    CHECK(map->IsDestroyed());
    CHECK_FALSE(server->EntityMngr.GetCritter(cr_id));
    CHECK_FALSE(server->EntityMngr.GetItem(world.at("Bag")));
    CHECK(server->DbStorage.Get(fn("Critters"), cr_id) == record);

    auto result {OwnershipResult::Unavailable};
    auto cr {server->TryLoadCritter(cr_id, for_player, result)};
    CHECK(result == OwnershipResult::Granted);
    REQUIRE(cr);
    CHECK_FALSE(cr->GetMapId());
    CHECK(server->EntityMngr.GetItem(world.at("Coin")));
}

// A handler empties the map while an unloaded critter is on its way out of it
TEST_CASE("ServerUnloadedCritterLeavesAMapThatIsRegenerated", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto camp_loc {server->MapMngr.CreateLocation(fn("StoredLocation"), vector<hstring> {fn("StoredMap")}).hold_ref()};
    auto camp {camp_loc->GetMaps().front().hold_ref()};
    auto observer {server->CrMngr.CreateCritterOnMap(fn("StoredCritter"), nullptr, camp, mpos {6, 5}, mdir {}).hold_ref()};
    observer->SetLookDistance(20);
    auto cr {server->CrMngr.CreateCritterOnMap(fn("StoredCritter"), nullptr, camp, mpos {5, 5}, mdir {}).hold_ref()};
    ident_t cr_id {cr->GetId()};
    server->EntityMngr.MakePersistent(cr, true, true);
    server->MapMngr.ProcessVisibleCritters(observer);

    bool is_seen_off {GENERATE(false, true)};
    CAPTURE(is_seen_off);
    bool is_regenerated {};
    auto regenerate {[&](nptr<Entity>) {
        if (!std::exchange(is_regenerated, true)) {
            server->MapMngr.RegenerateMap(camp);
        }

        return CONTINUE_EVENT;
    }};

    if (is_seen_off) {
        // The observer goes with the content of the map, so nobody takes this back
        Entity::EventCallbackData on_disappeared {.Callback = [&](FuncCallData&) { return regenerate(nullptr); }, .HasExplicitResult = true};
        observer->OnCritterDisappeared.Subscribe(std::move(on_disappeared));
        CHECK_NOTHROW(server->UnloadCritter(cr));
    }
    else {
        auto on_out {OnEvent(server->OnMapCritterOut, regenerate)};
        CHECK_NOTHROW(server->UnloadCritter(cr));
    }

    CHECK(is_regenerated);
    CHECK(cr->IsDestroyed());
    CHECK_FALSE(camp->HasCritters());

    auto result {OwnershipResult::Unavailable};
    CHECK(server->TryLoadCritter(cr_id, false, result));
    CHECK(result == OwnershipResult::Granted);
}

// The critter of a player outlives its map, but in the middle of a transfer nobody can send it anywhere else
TEST_CASE("ServerMapOutlivesTheTransferOfAPlayer", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto camp_loc {server->MapMngr.CreateLocation(fn("StoredLocation"), vector<hstring> {fn("StoredMap"), fn("StoredMap")}).hold_ref()};
    auto camp {camp_loc->GetMaps().front().hold_ref()};
    auto player_cr {server->CreateCritter(fn("StoredCritter"), true).hold_ref()};
    server->MapMngr.TransferToMap(player_cr, camp, mpos {5, 5}, mdir {}, std::nullopt);

    int32_t refusals {};
    auto destroy_place {[&](nptr<Entity>) {
        CHECK_THROWS_AS(server->MapMngr.DestroyMap(camp), GenericException);
        CHECK_THROWS_AS(server->MapMngr.DestroyLocation(camp_loc), GenericException);
        CHECK_THROWS_AS(server->MapMngr.RegenerateMap(camp), GenericException);
        CHECK_FALSE(camp->IsDestroying());
        CHECK_FALSE(camp_loc->IsDestroying());
        refusals++;
        return CONTINUE_EVENT;
    }};

    SECTION("OnItsWayOut")
    {
        auto on_out {OnEvent(server->OnMapCritterOut, destroy_place)};
        server->MapMngr.TransferOffMap(player_cr, {});
        CHECK_FALSE(player_cr->GetMapId());
    }
    SECTION("OnItsWayIn")
    {
        server->MapMngr.TransferOffMap(player_cr, {});
        auto on_in {OnEvent(server->OnMapCritterIn, destroy_place)};
        server->MapMngr.TransferToMap(player_cr, camp, mpos {5, 5}, mdir {}, std::nullopt);
        CHECK(player_cr->GetMapId() == camp->GetId());
    }

    CHECK(refusals == 1);

    // Afterwards the map goes, and its last guest stays
    server->MapMngr.DestroyMap(camp);
    CHECK(camp->IsDestroyed());
    CHECK_FALSE(player_cr->IsDestroying());
    CHECK_FALSE(player_cr->GetMapId());

    server->MapMngr.DestroyLocation(camp_loc);
    server->UnloadCritter(player_cr);
    CHECK(server->EntityMngr.GetEntitiesCount() == empty_count);
}

// A passenger who comes back with the location would need a claim of his own to leave with the player, and it can be refused
TEST_CASE("ServerMapGoesWithoutAClaimOfItsPassengers", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    auto loc {require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location")))};
    auto map {require_refcount_ptr(server->EntityMngr.GetMap(world.at("Map")))};
    auto player_cr {server->CreateCritter(fn("StoredCritter"), true).hold_ref()};
    server->MapMngr.TransferToMap(player_cr, map, mpos {5, 5}, mdir {}, std::nullopt);
    auto passenger {server->CrMngr.CreateCritterOnMap(fn("StoredCritter"), nullptr, map, mpos {6, 5}, mdir {}).hold_ref()};
    server->EntityMngr.MakePersistent(passenger, true, true);
    passenger->AttachToCritter(player_cr);

    // Another job is looking for him
    REQUIRE(server->Node.ClaimPart(fn("Critters"), passenger->GetId()).Status == NodeClaimStatus::Owned);
    auto give_back {scope_exit([&]() noexcept { safe_call([&] { server->Node.ReleasePart(passenger->GetId()); }); })};

    SECTION("Destroyed")
    {
        server->MapMngr.DestroyMap(map);
        CHECK(map->IsDestroyed());
    }
    SECTION("DestroyedWithItsLocation")
    {
        server->MapMngr.DestroyLocation(loc);
        CHECK(loc->IsDestroyed());
    }
    SECTION("Regenerated")
    {
        server->MapMngr.RegenerateMap(map);
        CHECK_FALSE(map->HasCritters());
        CHECK_FALSE(map->HasItems());
    }

    CHECK(passenger->IsDestroyed());
    CHECK_FALSE(player_cr->IsDestroying());
    CHECK_FALSE(player_cr->GetMapId());
    CHECK_FALSE(player_cr->HasAttachedCritters());
}

// A map that is emptied for its new content is not dying, so a handler can still take it away
TEST_CASE("ServerRegeneratedMapCanBeTakenAway", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    auto loc {require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location")))};
    auto map {require_refcount_ptr(server->EntityMngr.GetMap(world.at("Map")))};
    auto player_cr {server->CreateCritter(fn("StoredCritter"), true).hold_ref()};
    server->MapMngr.TransferToMap(player_cr, map, mpos {5, 5}, mdir {}, std::nullopt);

    int32_t calls {};
    auto at_call {[&calls](int32_t number, auto action) {
        return [&calls, number, action](nptr<Entity>) {
            if (++calls == number) {
                action();
            }

            return CONTINUE_EVENT;
        };
    }};

    SECTION("DestroyedByItsFirstCritter")
    {
        auto on_finish {OnEvent(server->OnCritterFinish, at_call(1, [&] { server->MapMngr.DestroyMap(map); }))};
        CHECK_NOTHROW(server->MapMngr.RegenerateMap(map));
    }
    SECTION("DestroyedByItsLastCritter")
    {
        auto on_finish {OnEvent(server->OnCritterFinish, at_call(2, [&] { server->MapMngr.DestroyLocation(loc); }))};
        CHECK_NOTHROW(server->MapMngr.RegenerateMap(map));
    }
    SECTION("DestroyedBehindAPlayer")
    {
        auto on_transfer {OnEvent(server->OnCritterTransfer, at_call(1, [&] { server->MapMngr.DestroyMap(map); }))};
        CHECK_NOTHROW(server->MapMngr.RegenerateMap(map));
    }
    SECTION("UnloadedBehindAPlayer")
    {
        auto on_transfer {OnEvent(server->OnCritterTransfer, at_call(1, [&] { server->UnloadLocation(loc); }))};
        CHECK_NOTHROW(server->MapMngr.RegenerateMap(map));

        auto result {OwnershipResult::None};
        CHECK(server->TryLoadLocation(world.at("Location"), result));
    }
    SECTION("DestroyedByItsItems")
    {
        int32_t number {GENERATE(1, 2, 3, 4)}; // In a bag, on a hex, in a chest
        CAPTURE(number);
        auto on_finish {OnEvent(server->OnItemFinish, at_call(number, [&] { server->MapMngr.DestroyMap(map); }))};
        CHECK_NOTHROW(server->MapMngr.RegenerateMap(map));
    }

    CHECK(map->IsDestroyed());
    CHECK_FALSE(player_cr->IsDestroying());
    CHECK_FALSE(player_cr->GetMapId());
}

// The finish event of an item can end whoever holds it, and he has to get rid of the item although it is dying already
TEST_CASE("ServerDyingItemLetsItsHolderGo", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    auto map {require_refcount_ptr(server->EntityMngr.GetMap(world.at("Map")))};
    auto trader {require_refcount_ptr(server->EntityMngr.GetCritter(world.at("Trader")))};
    auto chest {require_refcount_ptr(server->EntityMngr.GetItem(world.at("Chest")))};
    auto bag {require_refcount_ptr(server->EntityMngr.GetItem(world.at("Bag")))};
    auto coin {require_refcount_ptr(server->EntityMngr.GetItem(world.at("Coin")))};

    SECTION("Map")
    {
        auto on_finish {OnEvent(server->OnItemFinish, [&](nptr<Entity>) {
            server->MapMngr.DestroyMap(map);
            return CONTINUE_EVENT;
        })};
        server->ItemMngr.DestroyItem(chest);
        CHECK(map->IsDestroyed());
        CHECK(chest->IsDestroyed());
    }
    SECTION("RegeneratedMap")
    {
        auto on_finish {OnEvent(server->OnItemFinish, [&](nptr<Entity> entity) {
            if (entity.dyn_cast<Item>() == nptr<Item> {chest}) {
                server->MapMngr.RegenerateMap(map);
            }

            return CONTINUE_EVENT;
        })};
        server->ItemMngr.DestroyItem(chest);
        CHECK_FALSE(map->IsDestroyed());
        CHECK_FALSE(map->HasItems());
        CHECK_FALSE(vec_exists(map->GetItemIds(), world.at("Chest")));
        CHECK(chest->IsDestroyed());
        CHECK(trader->IsDestroyed());
    }
    SECTION("Critter")
    {
        auto on_finish {OnEvent(server->OnItemFinish, [&](nptr<Entity>) {
            server->CrMngr.DestroyCritter(trader);
            return CONTINUE_EVENT;
        })};
        server->ItemMngr.DestroyItem(bag);
        CHECK(trader->IsDestroyed());
        CHECK(bag->IsDestroyed());
    }
    SECTION("Container")
    {
        auto on_finish {OnEvent(server->OnItemFinish, [&](nptr<Entity>) {
            server->ItemMngr.DestroyItem(bag);
            return CONTINUE_EVENT;
        })};
        server->ItemMngr.DestroyItem(coin);
        CHECK(bag->IsDestroyed());
        CHECK(coin->IsDestroyed());
    }
}

// Whoever is on the way out takes nothing any more, so what a handler gives him stays with its holder and is not lost
TEST_CASE("ServerItemsStayWithTheirHolderWhenTheNextOneIsLeaving", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    auto home {CreateStoredWorld(server)};
    bool from_home {GENERATE(false, true)};
    CAPTURE(from_home);
    auto get_critter {[&](const StoredWorld& holder_world, const string& name) { return require_refcount_ptr(server->EntityMngr.GetCritter(holder_world.at(name))); }};
    auto get_item {[&](const StoredWorld& holder_world, const string& name) { return require_refcount_ptr(server->EntityMngr.GetItem(holder_world.at(name))); }};
    auto guard {get_critter(world, "Guard")};
    auto map {require_refcount_ptr(server->EntityMngr.GetMap(world.at("Map")))};
    auto chest {get_item(world, "Chest")};
    auto bag {get_item(from_home ? home : world, "Bag")};
    int32_t moves {0};

    // Scripts give the units of a split piece back when they get null, so the piece stays with them
    auto check_refusal {[&](auto... target) {
        CHECK_FALSE(server->ItemMngr.MoveItem(bag, target...));
        CHECK(bag->GetOwnership() == ItemOwnership::CritterInventory);
        auto piece {server->ItemMngr.CreateItem(fn("StoredItem"), nullptr).hold_ref()};
        CHECK_FALSE(server->ItemMngr.MoveItem(piece, target...));
        CHECK_FALSE(piece->IsDestroyed());
        CHECK(piece->GetOwnership() == ItemOwnership::Nowhere);
        server->ItemMngr.DestroyItem(piece);
    }};

    auto on_critter_unload {OnEvent(server->OnCritterUnload, [&](nptr<Entity> entity) {
        if (entity.dyn_cast<Critter>() == nptr<Critter> {guard}) {
            moves++;
            check_refusal(guard);
            check_refusal(map, mpos {5, 5}, mdir {});
        }

        return CONTINUE_EVENT;
    })};
    auto on_item_finish {OnEvent(server->OnItemFinish, [&](nptr<Entity> entity) {
        if (entity.dyn_cast<Item>() == nptr<Item> {chest}) {
            moves++;
            check_refusal(chest, any_t {});
        }

        return CONTINUE_EVENT;
    })};

    server->ItemMngr.DestroyItem(chest);
    CHECK(bag->GetOwnership() == ItemOwnership::CritterInventory);

    server->UnloadLocation(require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location"))));
    CHECK(moves == 2);
    CHECK(server->EntityMngr.GetEntitiesCount() == empty_count + home.size());

    // The chest is gone with the jewel and its record
    auto result {OwnershipResult::None};
    CHECK(server->TryLoadLocation(world.at("Location"), result));
    CHECK(GetLoadedNames(server, world).size() == world.size() - 3);
    CHECK(get_critter(world, "Trader")->GetInvItem(world.at("Bag")));
    CHECK(get_critter(home, "Trader")->GetInvItem(home.at("Bag")));
}

// A map that gets new content is not dying, so a handler can give an NPC of it to a player before its turn
TEST_CASE("ServerRegeneratedMapSparesWhomAPlayerGets", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    auto map {require_refcount_ptr(server->EntityMngr.GetMap(world.at("Map")))};
    auto guard {require_refcount_ptr(server->EntityMngr.GetCritter(world.at("Guard")))};
    auto trader {require_refcount_ptr(server->EntityMngr.GetCritter(world.at("Trader")))};
    refcount_nptr<Critter> given {};
    auto on_finish {OnEvent(server->OnCritterFinish, [&](nptr<Entity> entity) {
        if (!given) {
            given = entity.dyn_cast<Critter>() == nptr<Critter> {guard} ? trader : guard;
            EnsureEntitySynced(given);
            given->MarkIsForPlayer();
        }

        return CONTINUE_EVENT;
    })};

    CHECK_NOTHROW(server->MapMngr.RegenerateMap(map));
    REQUIRE(given);
    CHECK_FALSE(given->IsDestroyed());
    CHECK_FALSE(given->GetMapId());
    CHECK(given->GetInvItems().size() == (given == nptr<Critter> {trader} ? 1 : 0));
    CHECK_FALSE(map->HasCritters());
    CHECK_FALSE(map->HasItems());
}

// The handlers of the first move take the target away, and the rest of the items stays where it is
TEST_CASE("ServerItemsStayWhenTheirNextHolderHasGone", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    auto home {CreateStoredWorld(server)};
    auto guard {require_refcount_ptr(server->EntityMngr.GetCritter(world.at("Guard")))};
    auto chest {require_refcount_ptr(server->EntityMngr.GetItem(world.at("Chest")))};
    auto trader {require_refcount_ptr(server->EntityMngr.GetCritter(home.at("Trader")))};
    vector<refcount_ptr<Item>> items {};

    for (int32_t i {0}; i < 3; i++) {
        items.emplace_back(server->CrMngr.AddItemToCritter(trader, server->ItemMngr.CreateItem(fn("StoredItem"), nullptr), false).hold_ref());
    }

    vector<nptr<Item>> moved_items {items.begin(), items.end()};
    bool is_container {GENERATE(false, true)};
    CAPTURE(is_container);
    auto on_moved {OnEvent(server->OnCritterItemMoved, [&](nptr<Entity> entity) {
        if (entity.dyn_cast<Critter>() == nptr<Critter> {trader}) {
            if (is_container) {
                server->ItemMngr.DestroyItem(chest);
            }
            else {
                server->CrMngr.DestroyCritter(guard);
            }
        }

        return CONTINUE_EVENT;
    })};

    if (is_container) {
        Server_Game_MoveItems(server, moved_items, chest, any_t {});
        CHECK(chest->IsDestroyed());
    }
    else {
        Server_Game_MoveItems(server, moved_items, guard);
        CHECK(guard->IsDestroyed());
    }

    CHECK(items[1]->GetOwnership() == ItemOwnership::CritterInventory);
    CHECK(items[2]->GetOwnership() == ItemOwnership::CritterInventory);
}

// An item that is being destroyed still has its record, so its holder waits for its end
TEST_CASE("ServerCritterStaysUntilItsDyingItemIsGone", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    auto trader {require_refcount_ptr(server->EntityMngr.GetCritter(world.at("Trader")))};
    auto bag {require_refcount_ptr(server->EntityMngr.GetItem(world.at("Bag")))};
    int32_t refusals {0};
    auto on_finish {OnEvent(server->OnItemFinish, [&](nptr<Entity> entity) {
        if (entity.dyn_cast<Item>() == nptr<Item> {bag}) {
            CHECK_THROWS_WITH(server->UnloadCritter(trader), Catch::Matchers::ContainsSubstring("Critter has content that is being destroyed"));
            refusals++;
        }

        return CONTINUE_EVENT;
    })};

    server->ItemMngr.DestroyItem(bag);
    CHECK(refusals == 1);
    CHECK(bag->IsDestroyed());

    server->UnloadCritter(trader);
    auto result {OwnershipResult::None};
    auto loaded_trader {server->TryLoadCritter(world.at("Trader"), false, result)};
    REQUIRE(loaded_trader);
    CHECK_FALSE(loaded_trader->HasItems());
}

// The other maps can go before their turn, and the location with all of them
TEST_CASE("ServerRegeneratedLocationCanLoseItsMaps", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    auto loc {require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location")))};
    auto map {require_refcount_ptr(server->EntityMngr.GetMap(world.at("Map")))};
    auto other_map {require_refcount_ptr(server->EntityMngr.GetMap(world.at("OtherMap")))};
    bool whole_location {GENERATE(false, true)};
    CAPTURE(whole_location);
    bool is_asked {false};
    auto on_finish {OnEvent(server->OnCritterFinish, [&](nptr<Entity>) {
        if (!std::exchange(is_asked, true)) {
            if (whole_location) {
                server->MapMngr.DestroyLocation(loc);
            }
            else {
                server->MapMngr.DestroyMap(other_map);
            }
        }

        return CONTINUE_EVENT;
    })};

    CHECK_NOTHROW(Server_Location_Regenerate(loc));
    CHECK(is_asked);
    CHECK(other_map->IsDestroyed());
    CHECK(map->IsDestroyed() == whole_location);
    CHECK(loc->IsDestroyed() == whole_location);
}

TEST_CASE("ServerLocationLoadingRejectsDamagedRecords", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    auto records {ReadRecords(server)};
    server->UnloadLocation(require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location"))));

    auto make_id {[&world](string_view name) { return AnyData::Value {world.at(string {name}).underlying_value()}; }};
    auto make_ids {[&world](std::initializer_list<string_view> names) {
        AnyData::Array ids {};

        for (string_view name : names) {
            ids.EmplaceBack(AnyData::Value {name == "None" ? int64_t {0} : name == "Missing" ? int64_t {900001} : world.at(string {name}).underlying_value()});
        }

        return AnyData::Value {std::move(ids)};
    }};

    // The message is about the damaged record itself, unless it names another entity
    auto check_damage {[&](string_view collection, string_view name, const string& field, optional<AnyData::Value> value, string_view message, string_view named = "") {
        CAPTURE(collection, name, field, value ? AnyData::ValueToString(*value) : string {});
        hstring collection_name {fn(collection)};
        ident_t id {world.at(string {name})};
        const auto& record {records.at(pair {string {collection}, id.underlying_value()})};
        auto damaged_record {record.Copy()};
        LogRecorder log {};

        if (value) {
            damaged_record.Assign(field, std::move(*value));
        }
        else {
            damaged_record.Erase(field);
        }

        server->DbStorage.Delete(collection_name, id);
        server->DbStorage.Insert(collection_name, id, damaged_record);
        auto damaged_records {ReadRecords(server)};

        auto result {OwnershipResult::Granted};
        CHECK_FALSE(server->TryLoadLocation(world.at("Location"), result));
        CHECK(result == OwnershipResult::Rejected);
        CHECK(server->EntityMngr.GetEntitiesCount() == empty_count);
        CHECK(CompareRecords(world, damaged_records, ReadRecords(server)).empty());

        string expected_message {message};
        size_t id_pos {expected_message.find('#')};
        REQUIRE(id_pos != string::npos);
        ident_t named_id {named.empty() ? id : named == "None" ? ident_t {} : named == "Missing" ? ident_t {900001} : world.at(string {named})};
        expected_message.replace(id_pos, 1, strex("{}", named_id).str());
        CAPTURE(expected_message);
        CHECK(log.Contains(expected_message));

        server->DbStorage.Delete(collection_name, id);
        server->DbStorage.Insert(collection_name, id, record);
    }};

    // A record that nothing can be made of
    check_damage("Locations", "Location", "_Proto", AnyData::Value {string {"UnknownLocation"}}, "Location # proto UnknownLocation not found");
    check_damage("Maps", "OtherMap", "_Proto", AnyData::Value {string {"UnknownMap"}}, "Map # proto UnknownMap not found");
    check_damage("Critters", "Stranger", "_Proto", AnyData::Value {string {"UnknownCritter"}}, "Critter # proto UnknownCritter not found");
    check_damage("Items", "Coin", "_Proto", AnyData::Value {string {"UnknownItem"}}, "Item # proto UnknownItem not found");
    check_damage("Items", "Jewel", "_Proto", AnyData::Value {int64_t {5}}, "'_Proto' section of Item # is not string type");
    check_damage("Critters", "Guard", "_Proto", AnyData::Value {string {}}, "'_Proto' section of Critter # is empty");
    check_damage("Maps", "Map", "_Proto", std::nullopt, "'_Proto' section of Map # not found");
    check_damage("Maps", "Map", "LocId", AnyData::Value {string {"somewhere"}}, "Failed to restore properties of Map #");

    // An entity that belongs to another holder
    string_view foreign_map {"Map # is listed by a holder that its record does not name"};
    string_view foreign_item {"Item # is listed by a holder that its record does not name"};
    check_damage("Maps", "Map", "LocId", make_id("OtherMap"), foreign_map);
    check_damage("Items", "Chest", "MapId", make_id("OtherMap"), foreign_item);
    check_damage("Items", "Chest", "Ownership", AnyData::Value {string {"Nowhere"}}, foreign_item);
    check_damage("Items", "Bag", "CritterId", make_id("Guard"), foreign_item);
    check_damage("Items", "Coin", "ContainerId", make_id("Chest"), foreign_item);
    check_damage("StoredRecords", "LocationRecord", "CustomHolderId", make_id("Map"), "StoredRecord # is listed by a holder that its record does not name");
    check_damage("StoredRecords", "TraderRecord", "CustomHolderId", make_id("Guard"), "StoredRecord # is listed by a holder that its record does not name");
    check_damage("StoredChilds", "NestedRecord", "CustomHolderId", make_id("JewelRecord"), "StoredChild # is listed by a holder that its record does not name");

    // A list that names nothing, or something that already has a place
    check_damage("Locations", "Location", "MapIds", make_ids({"Map", "None"}), "Map # is listed without an id", "None");
    check_damage("Locations", "Location", "MapIds", make_ids({"Map", "OtherMap", "Missing"}), "Map # has no record", "Missing");
    check_damage("Locations", "Location", "MapIds", make_ids({"Map", "OtherMap", "Map"}), "Map # is listed twice", "Map");
    check_damage("Maps", "Map", "CritterIds", make_ids({"Guard", "Trader", "Stranger"}), "Critter # is listed twice", "Stranger");
    check_damage("Maps", "Map", "ItemIds", make_ids({"Chest", "Coin"}), foreign_item, "Coin");
    check_damage("Critters", "Trader", "ItemIds", make_ids({"Bag", "Missing"}), "Item # has no record", "Missing");
    check_damage("Items", "Coin", "InnerItemIds", make_ids({"Bag"}), "Item # is listed twice", "Bag");
    check_damage("StoredRecords", "TraderRecord", "NestedRecordsIds", make_ids({"NestedRecord", "Missing"}), "StoredChild # has no record", "Missing");

    CHECK(CompareRecords(world, records, ReadRecords(server)).empty());
    auto result {OwnershipResult::NotFound};
    CHECK(server->TryLoadLocation(world.at("Location"), result));
    CHECK(result == OwnershipResult::Granted);
    CHECK(GetLoadedNames(server, world).size() == world.size());
}

// The place of an entity follows from the lists, and what a record says against them is put right once. Only the record of a
// critter has the last word, because its place may be in another location by now
TEST_CASE("ServerLocationLoadingCorrectsOutdatedRecords", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    auto records {ReadRecords(server)};
    server->UnloadLocation(require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location"))));

    string expected_changes {};
    vector<string> expected_names {};

    for (const auto& [name, id] : world) {
        expected_names.emplace_back(name);
    }

    SECTION("Places")
    {
        // The records of critters in an older world leave it to the lists as well
        ForgetPlacements(server, std::nullopt);
        records = ReadRecords(server);
        server->DbStorage.Update(fn("Maps"), world.at("Map"), "LocMapIndex", AnyData::Value {int64_t {7}});
        server->DbStorage.Update(fn("Critters"), world.at("Guard"), "MapId", AnyData::Value {world.at("OtherMap").underlying_value()});
        server->DbStorage.Update(fn("StoredRecords"), world.at("LocationRecord"), "CustomHolderEntry", AnyData::Value {string {"OtherLocationRecords"}});
        server->DbStorage.Update(fn("Items"), world.at("Chest"), "Hex", AnyData::Value {string {"300 -5"}});
        expected_changes = "Chest.Hex: 40 10 -> 49 0\nMap.LocMapIndex: none -> 0\n";
    }
    SECTION("RemovedPrototypes")
    {
        server->DbStorage.Update(fn("Items"), world.at("Coin"), "_Proto", AnyData::Value {string {"RetiredItem"}});
        server->DbStorage.Update(fn("Critters"), world.at("Guard"), "_Proto", AnyData::Value {string {"RetiredCritter"}});
        server->DbStorage.Update(fn("Maps"), world.at("OtherMap"), "_Proto", AnyData::Value {string {"RetiredMap"}});
        records = ReadRecords(server);
        expected_changes = strex("Bag.InnerItemIds: {} -> \nLocation.MapIds: {} {} -> {}\nMap.CritterIds: {} {} -> {}\n", world.at("Coin"), world.at("Map"), world.at("OtherMap"), world.at("Map"), world.at("Guard"), world.at("Trader"), world.at("Trader")).str();
        std::erase_if(expected_names, [](const string& name) { return name == "Coin" || name == "Guard" || name == "OtherMap" || name == "Stranger"; });
    }
    SECTION("RemovedPrototypeOfTheFirstMap")
    {
        server->DbStorage.Update(fn("Maps"), world.at("Map"), "_Proto", AnyData::Value {string {"RetiredMap"}});
        records = ReadRecords(server);
        expected_changes = strex("Location.MapIds: {} {} -> {}\nOtherMap.LocMapIndex: 1 -> 0\n", world.at("Map"), world.at("OtherMap"), world.at("OtherMap")).str();
        expected_names = {"Location", "LocationRecord", "OtherMap", "Stranger"};
    }
    SECTION("CritterThatIsElsewhere")
    {
        SECTION("Alone")
        {
            server->DbStorage.Update(fn("Critters"), world.at("Guard"), "_InLocation", AnyData::Value {false});
        }
        SECTION("OnAnotherMap")
        {
            server->DbStorage.Update(fn("Critters"), world.at("Guard"), "MapId", AnyData::Value {world.at("OtherMap").underlying_value()});
        }
        SECTION("Destroyed")
        {
            server->DbStorage.Delete(fn("Critters"), world.at("Guard"));
        }

        records = ReadRecords(server);
        expected_changes = strex("Map.CritterIds: {} {} -> {}\n", world.at("Guard"), world.at("Trader"), world.at("Trader")).str();
        std::erase(expected_names, "Guard");
    }
    SECTION("RenamedPrototypeAndField")
    {
        auto trader_record {records.at(pair {string {"Critters"}, world.at("Trader").underlying_value()}).Copy()};
        trader_record.Erase("ScaleFactor");
        trader_record.Assign("FormerScaleFactor", AnyData::Value {int64_t {33}});
        server->DbStorage.Delete(fn("Critters"), world.at("Trader"));
        server->DbStorage.Insert(fn("Critters"), world.at("Trader"), trader_record);
        server->DbStorage.Update(fn("Critters"), world.at("Guard"), "_Proto", AnyData::Value {string {"FormerCritter"}});
        records = ReadRecords(server);
        expected_changes = "Guard._Proto: FormerCritter -> StoredCritter\nTrader.ScaleFactor: none -> 33\n";
    }

    auto result {OwnershipResult::NotFound};
    auto loc {server->TryLoadLocation(world.at("Location"), result)};
    REQUIRE(loc);
    CHECK(result == OwnershipResult::Granted);
    CHECK(GetLoadedNames(server, world) == expected_names);
    CHECK(CompareRecords(world, records, ReadRecords(server)) == expected_changes);

    // Nothing is left to be corrected, so the next load only reads
    server->UnloadLocation(loc);
    records = ReadRecords(server);
    size_t requests_before {server->DbStorage.GetDbRequestsTotal()};
    REQUIRE(server->TryLoadLocation(world.at("Location"), result));
    server->DbStorage.WaitCommitChanges();
    CHECK(server->DbStorage.GetDbRequestsTotal() - requests_before <= 11);
    CHECK(GetLoadedNames(server, world) == expected_names);
    CHECK(CompareRecords(world, records, ReadRecords(server)).empty());
}

TEST_CASE("ServerLocationWithRemovedPrototypeIsDropped", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    server->UnloadLocation(require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location"))));
    server->DbStorage.Update(fn("Locations"), world.at("Location"), "_Proto", AnyData::Value {string {"RetiredLocation"}});
    auto records {ReadRecords(server)};

    auto result {OwnershipResult::Granted};
    CHECK_FALSE(server->TryLoadLocation(world.at("Location"), result));
    CHECK(result == OwnershipResult::NotFound);
    CHECK(server->EntityMngr.GetEntitiesCount() == empty_count);
    CHECK(CompareRecords(world, records, ReadRecords(server)).empty());
}

// Nobody brings back a place whose prototype is gone, so whoever was there can be loaded alone, as before
TEST_CASE("ServerCritterOutlivesTheRemovedPrototypeOfItsPlace", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    auto other_world {CreateStoredWorld(server)};
    server->UnloadLocation(require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location"))));
    bool is_location {GENERATE(false, true)};
    bool is_everything_loaded {GENERATE(false, true)};
    bool is_older_record {GENERATE(false, true)};
    CAPTURE(is_location, is_everything_loaded, is_older_record);

    if (is_older_record) {
        ForgetPlacements(server, std::nullopt);
    }
    if (is_location) {
        server->DbStorage.Update(fn("Locations"), world.at("Location"), "_Proto", AnyData::Value {string {"RetiredLocation"}});
    }
    else {
        server->DbStorage.Update(fn("Maps"), world.at("OtherMap"), "_Proto", AnyData::Value {string {"RetiredMap"}});
    }
    if (!is_everything_loaded) {
        server->UnloadLocation(require_refcount_ptr(server->EntityMngr.GetLocation(other_world.at("Location"))));
    }

    auto result {OwnershipResult::None};
    CHECK(static_cast<bool>(server->TryLoadLocation(world.at("Location"), result)) != is_location);
    CHECK_FALSE(server->EntityMngr.GetCritter(world.at("Stranger")));

    // Its record becomes one of its own, so it comes back every time
    for (int32_t i {0}; i < 2; i++) {
        CAPTURE(i);
        auto stranger {server->TryLoadCritter(world.at("Stranger"), false, result)};
        CHECK(result == OwnershipResult::Granted);
        REQUIRE(stranger);
        CHECK_FALSE(ReadPlacement(ReadRecords(server), world.at("Stranger")).value_or(false));
        server->UnloadCritter(stranger);
    }

    server->DestroyUnloadedCritter(world.at("Stranger"));
    CHECK_FALSE(ReadRecords(server).contains(pair {string {"Critters"}, world.at("Stranger").underlying_value()}));

    // Critters of places that come back still wait for them
    CHECK_FALSE(server->TryLoadCritter(other_world.at("Stranger"), false, result));
    CHECK(result == (is_everything_loaded ? OwnershipResult::AlreadyLoaded : OwnershipResult::Rejected));
}

// Whoever loads a critter gets one that is ready, also while the map still waits for its own init
TEST_CASE("ServerCritterLoadedOnAMapIsInitializedAtOnce", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    ident_t cr_id {world.at("Trader")};
    server->UnloadCritter(require_refcount_ptr(server->EntityMngr.GetCritter(cr_id)));
    server->UnloadLocation(require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location"))));

    vector<string> events {};
    auto note {[&](string_view event) {
        return [&events, cr_id, event](nptr<Entity> entity) {
            if (require_refcount_ptr(entity.dyn_cast<Critter>().try_hold_ref())->GetId() == cr_id) {
                events.emplace_back(event);
            }

            return CONTINUE_EVENT;
        };
    }};
    auto on_critter_init {OnEvent(server->OnCritterInit, note("Init"))};
    auto on_critter_load {OnEvent(server->OnCritterLoad, note("Load"))};
    auto on_location_init {OnEvent(server->OnLocationInit, [&](nptr<Entity>) {
        auto cr {server->LoadCritter(cr_id, false, server->EntityMngr.GetMap(world.at("Map")))};
        CHECK(cr->IsInitCalled());
        CHECK(events == vector<string> {"Init", "Load"});
        return CONTINUE_EVENT;
    })};

    auto result {OwnershipResult::None};
    CHECK(server->TryLoadLocation(world.at("Location"), result));
    CHECK(events == vector<string> {"Init", "Load"});
    CHECK(GetLoadedNames(server, world).size() == world.size());
}

TEST_CASE("ServerLocationThatCannotBeInitializedLeavesAgain", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    server->UnloadLocation(require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location"))));

    string holder {GENERATE(as<string> {}, "Location", "Map", "Trader", "Coin")};
    CAPTURE(holder);
    hstring collection {fn(holder == "Location" ? "Locations" : holder == "Map" ? "Maps" : holder == "Trader" ? "Critters" : "Items")};
    server->DbStorage.Update(collection, world.at(holder), "InitScript", AnyData::Value {string {"Missing::InitScript"}});
    auto records {ReadRecords(server)};

    int32_t load_events {0};
    int32_t unload_events {0};
    auto on_load {OnEvent(server->OnLocationLoad, [&](nptr<Entity>) {
        load_events++;
        return CONTINUE_EVENT;
    })};
    auto on_unload {OnEvent(server->OnLocationUnload, [&](nptr<Entity>) {
        unload_events++;
        return CONTINUE_EVENT;
    })};

    auto result {OwnershipResult::Granted};
    CHECK_FALSE(server->TryLoadLocation(world.at("Location"), result));
    CHECK(result == OwnershipResult::Rejected);
    CHECK(load_events == 0);
    CHECK(unload_events == 1);
    CHECK(server->EntityMngr.GetEntitiesCount() == empty_count);
    CHECK(CompareRecords(world, records, ReadRecords(server)).empty());
}

// The caller has nothing in its hands after an exception, so nothing may stay in the memory
TEST_CASE("ServerCritterThatCannotBeInitializedLeavesAgain", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto camp_loc {server->MapMngr.CreateLocation(fn("StoredLocation"), vector<hstring> {fn("StoredMap")}).hold_ref()};
    auto camp {camp_loc->GetMaps().front().hold_ref()};
    auto cr {server->CrMngr.CreateCritterOnMap(fn("StoredCritter"), nullptr, camp, mpos {5, 5}, mdir {}).hold_ref()};
    auto coin {server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(fn("StoredItem"), nullptr), false).hold_ref()};
    ident_t cr_id {cr->GetId()};
    ident_t coin_id {coin->GetId()};
    server->EntityMngr.MakePersistent(cr, true, true);
    server->UnloadCritter(cr);
    size_t count {server->EntityMngr.GetEntitiesCount()};

    bool on_map {GENERATE(false, true)};
    bool in_item {GENERATE(false, true)};
    CAPTURE(on_map, in_item);
    nptr<Map> target {};

    if (on_map) {
        target = camp;
    }

    hstring collection {fn(in_item ? "Items" : "Critters")};
    ident_t broken_id {in_item ? coin_id : cr_id};
    server->DbStorage.Update(collection, broken_id, "InitScript", AnyData::Value {string {"Missing::InitScript"}});

    for (int32_t i {0}; i < 2; i++) {
        CHECK_THROWS_WITH(server->LoadCritter(cr_id, false, target), Catch::Matchers::ContainsSubstring("Missing::InitScript"));
        CHECK_FALSE(server->EntityMngr.GetCritter(cr_id));
        CHECK_FALSE(camp->HasCritters());
        CHECK(server->EntityMngr.GetEntitiesCount() == count);
    }

    // A repaired record is enough
    server->DbStorage.Update(collection, broken_id, "InitScript", AnyData::Value {string {}});
    CHECK_NOTHROW(server->LoadCritter(cr_id, false, target));
    CHECK(server->EntityMngr.GetItem(coin_id));
}

TEST_CASE("ServerLocationWithContentInMemoryIsRejected", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    server->UnloadLocation(require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location"))));

    // Only a wrong record lets a critter come back alone while the map lists it
    server->DbStorage.Update(fn("Critters"), world.at("Guard"), "_InLocation", AnyData::Value {false});
    auto guard {server->LoadCritter(world.at("Guard"), false).hold_ref()};
    server->DbStorage.Update(fn("Critters"), world.at("Guard"), "_InLocation", AnyData::Value {true});
    server->DbStorage.Update(fn("Maps"), world.at("Map"), "LocMapIndex", AnyData::Value {int64_t {7}});
    auto records {ReadRecords(server)};

    auto result {OwnershipResult::Granted};
    CHECK_FALSE(server->TryLoadLocation(world.at("Location"), result));
    CHECK(result == OwnershipResult::Rejected);
    CHECK(CompareRecords(world, records, ReadRecords(server)).empty());
    CHECK(GetLoadedNames(server, world) == vector<string> {"Guard"});
    CHECK(server->EntityMngr.GetCritter(world.at("Guard")) == guard);
    CHECK_FALSE(guard->IsDestroying());

    server->UnloadCritter(guard);
    CHECK(server->TryLoadLocation(world.at("Location"), result));
    CHECK(GetLoadedNames(server, world).size() == world.size());
}

// Whoever wants to load a critter alone asks nothing but its record, so the record and the lists always say the same
TEST_CASE("ServerCritterRecordTellsWhetherItComesWithALocation", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    auto map {require_refcount_ptr(server->EntityMngr.GetMap(world.at("Map")))};
    auto other_map {require_refcount_ptr(server->EntityMngr.GetMap(world.at("OtherMap")))};
    auto guard {require_refcount_ptr(server->EntityMngr.GetCritter(world.at("Guard")))};

    auto check_place {[&](ident_t cr_id, bool in_location) {
        auto records {ReadRecords(server)};
        CHECK(ReadPlacement(records, cr_id) == in_location);
        CHECK(IsListedInLocation(records, cr_id) == in_location);
    }};

    // An NPC that has a record of its own
    auto make_settler {[&] {
        auto settler {server->CreateCritter(fn("StoredCritter"), false).hold_ref()};
        server->EntityMngr.MakePersistent(settler, true, true);
        return settler;
    }};

    SECTION("ContentOfALocation")
    {
        for (string_view name : {"Guard", "Trader", "Stranger"}) {
            CAPTURE(name);
            check_place(world.at(string {name}), true);
        }

        auto recruit {server->CrMngr.CreateCritterOnMap(fn("StoredCritter"), nullptr, map, mpos {2, 2}, mdir {}).hold_ref()};
        check_place(recruit->GetId(), true);
        server->MapMngr.TransferToMap(recruit, other_map, mpos {2, 2}, mdir {}, std::nullopt);
        check_place(recruit->GetId(), true);
        server->MapMngr.TransferOffMap(recruit, {});
        CHECK_FALSE(recruit->IsPersistent());
        CHECK_FALSE(ReadRecords(server).contains(pair {string {"Critters"}, recruit->GetId().underlying_value()}));

        // It gets a record again, this time one of its own
        server->EntityMngr.MakePersistent(recruit, true, true);
        check_place(recruit->GetId(), false);
    }
    SECTION("CritterWithItsOwnRecord")
    {
        auto settler {make_settler()};
        check_place(settler->GetId(), false);
        server->MapMngr.TransferToMap(settler, map, mpos {2, 2}, mdir {}, std::nullopt);
        check_place(settler->GetId(), true);
        server->MapMngr.TransferToMap(settler, other_map, mpos {2, 2}, mdir {}, std::nullopt);
        check_place(settler->GetId(), true);
        server->MapMngr.TransferOffMap(settler, {});
        check_place(settler->GetId(), false);
    }
    SECTION("LocationIsStoredLater")
    {
        auto camp {server->MapMngr.CreateLocation(fn("StoredLocation"), vector<hstring> {fn("StoredMap"), fn("StoredMap")}).hold_ref()};
        auto camp_map {camp->GetMaps()[0].hold_ref()};
        auto camp_other_map {camp->GetMaps()[1].hold_ref()};
        auto settler {make_settler()};
        auto other_settler {make_settler()};
        server->MapMngr.TransferToMap(settler, camp_map, mpos {2, 2}, mdir {}, std::nullopt);
        server->MapMngr.TransferToMap(other_settler, camp_other_map, mpos {2, 2}, mdir {}, std::nullopt);
        check_place(settler->GetId(), false);

        // The record of a map alone brings nobody back
        server->EntityMngr.MakePersistent(camp_map, true, true);
        auto native {server->CrMngr.CreateCritterOnMap(fn("StoredCritter"), nullptr, camp_map, mpos {4, 4}, mdir {}).hold_ref()};
        check_place(settler->GetId(), false);
        check_place(native->GetId(), false);

        server->EntityMngr.MakePersistent(camp, true, true);
        check_place(settler->GetId(), true);
        check_place(other_settler->GetId(), true);
        check_place(native->GetId(), true);

        ident_t settler_id {settler->GetId()};
        server->UnloadLocation(camp);
        CHECK_THROWS_WITH(server->LoadCritter(settler_id, false), Catch::Matchers::ContainsSubstring("Critter belongs to a location and is loaded with it"));
        CHECK_FALSE(server->EntityMngr.GetCritter(settler_id));
    }
    SECTION("PlayerTakesAndLeavesIt")
    {
        guard->MarkIsForPlayer();
        check_place(guard->GetId(), false);
        guard->UnmarkIsForPlayer();
        check_place(guard->GetId(), true);
    }
    SECTION("CritterOfAPlayer")
    {
        auto player_cr {server->CreateCritter(fn("StoredCritter"), true).hold_ref()};
        server->EntityMngr.MakePersistent(player_cr, true, true);
        server->MapMngr.TransferToMap(player_cr, map, mpos {2, 2}, mdir {}, std::nullopt);
        check_place(player_cr->GetId(), false);
        server->MapMngr.TransferOffMap(player_cr, {});
        check_place(player_cr->GetId(), false);
    }
    SECTION("UnloadedAlone")
    {
        server->UnloadCritter(guard);
        check_place(world.at("Guard"), false);
        auto loaded_guard {server->LoadCritter(world.at("Guard"), false, map).hold_ref()};
        CHECK(loaded_guard->GetScaleFactor() == 11);
        check_place(world.at("Guard"), true);
    }
    SECTION("OutlivesItsMap")
    {
        auto settler {make_settler()};
        server->MapMngr.TransferToMap(settler, map, mpos {2, 2}, mdir {}, std::nullopt);
        check_place(settler->GetId(), true);
        auto on_finish {OnEvent(server->OnMapFinish, [&](nptr<Entity>) {
            server->MapMngr.TransferToMap(settler, other_map, mpos {2, 2}, mdir {}, std::nullopt);
            return CONTINUE_EVENT;
        })};
        server->MapMngr.DestroyMap(map);
        CHECK_FALSE(settler->IsDestroying());
        check_place(settler->GetId(), true);
        server->MapMngr.TransferOffMap(settler, {});
        check_place(settler->GetId(), false);
    }
}

// A critter that was stored before its record told the place belongs where the map says
TEST_CASE("ServerLoadsCrittersOfAnOlderWorld", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    auto settler {server->CreateCritter(fn("StoredCritter"), false).hold_ref()};
    server->EntityMngr.MakePersistent(settler, true, true);
    ident_t settler_id {settler->GetId()};
    server->UnloadCritter(settler);
    server->UnloadLocation(require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location"))));

    ForgetPlacements(server, GENERATE(false, true) ? optional<AnyData::Value> {string {"somewhere"}} : std::nullopt);

    // The map where a separate critter was last does not list it
    server->DbStorage.Update(fn("Critters"), settler_id, "MapId", AnyData::Value {world.at("Map").underlying_value()});
    auto records {ReadRecords(server)};

    CHECK_THROWS_WITH(server->LoadCritter(world.at("Guard"), false), Catch::Matchers::ContainsSubstring("Critter belongs to a location and is loaded with it"));
    settler = server->LoadCritter(settler_id, false).hold_ref();

    auto result {OwnershipResult::NotFound};
    CHECK(server->TryLoadLocation(world.at("Location"), result));
    CHECK(GetLoadedNames(server, world).size() == world.size());

    // One server alone has nobody to tell it to, so only a change of the place is written down
    CHECK(CompareRecords(world, records, ReadRecords(server)).empty());

    server->MapMngr.TransferToMap(settler, require_refcount_ptr(server->EntityMngr.GetMap(world.at("Map"))), mpos {2, 2}, mdir {}, std::nullopt);
    CHECK(ReadPlacement(ReadRecords(server), settler_id) == true);
    server->UnloadCritter(require_refcount_ptr(server->EntityMngr.GetCritter(world.at("Guard"))));
    CHECK(ReadPlacement(ReadRecords(server), world.at("Guard")) == false);
}

TEST_CASE("ServerLocationUnloadingIsRefusedWithoutChanges", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    auto loc {require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location")))};
    auto map {require_refcount_ptr(server->EntityMngr.GetMap(world.at("Map")))};
    int32_t unload_events {0};
    auto on_unload {OnEvent(server->OnLocationUnload, [&](nptr<Entity>) {
        unload_events++;
        return CONTINUE_EVENT;
    })};

    SECTION("CritterOfAPlayer")
    {
        auto player_cr {server->CreateCritter(fn("StoredCritter"), true)};
        server->MapMngr.TransferToMap(player_cr, map, mpos {5, 5}, mdir {}, std::nullopt);
        CHECK_THROWS_WITH(server->UnloadLocation(loc), Catch::Matchers::ContainsSubstring("Location has a critter of a player"));
        CHECK(map->GetCritter(player_cr->GetId()) == player_cr);
        server->MapMngr.TransferOffMap(player_cr, {});
    }
    SECTION("DyingContent")
    {
        bool asked {false};
        auto on_finish {OnEvent(server->OnCritterFinish, [&](nptr<Entity>) {
            CHECK_THROWS_WITH(server->UnloadLocation(loc), Catch::Matchers::ContainsSubstring("Location has content that is being destroyed"));
            asked = true;
            return CONTINUE_EVENT;
        })};
        server->CrMngr.DestroyCritter(require_refcount_ptr(server->EntityMngr.GetCritter(world.at("Guard"))));
        CHECK(asked);
        world.erase("Guard");
    }
    SECTION("Temporary")
    {
        server->EntityMngr.MakePersistent(loc, false, true);
        CHECK_THROWS_WITH(server->UnloadLocation(loc), Catch::Matchers::ContainsSubstring("Location is not persistent"));
        server->EntityMngr.MakePersistent(loc, true, true);
    }

    CHECK(unload_events == 0);
    CHECK_FALSE(loc->IsDestroying());
    CHECK_FALSE(map->IsDestroying());
    CHECK(GetLoadedNames(server, world).size() == world.size());

    REQUIRE_NOTHROW(server->UnloadLocation(loc));
    CHECK(unload_events == 1);
    CHECK(GetLoadedNames(server, world).empty());
}

TEST_CASE("ServerLocationLeavesTheMemoryOnce", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    auto loc {server->EntityMngr.GetLocation(world.at("Location"))};
    REQUIRE(loc);

    int32_t refusals {0};
    auto refuse {[&](nptr<Entity>) {
        CHECK_THROWS_WITH(server->UnloadLocation(loc), Catch::Matchers::ContainsSubstring("Location is being destroyed or unloaded"));
        refusals++;
        return CONTINUE_EVENT;
    }};
    auto on_unload {OnEvent(server->OnLocationUnload, refuse)};
    auto on_critter_unload {OnEvent(server->OnCritterUnload, refuse)};
    auto on_finish {OnEvent(server->OnLocationFinish, refuse)};

    // Nobody becomes or stops being the critter of a player on a map that is on its way out
    auto guard {require_refcount_ptr(server->EntityMngr.GetCritter(world.at("Guard")))};
    refcount_nptr<Critter> player_cr {};
    auto change_control {[&] {
        if (player_cr) {
            player_cr->UnmarkIsForPlayer();
        }
        else {
            guard->MarkIsForPlayer();
        }
    }};
    auto refuse_control {[&](nptr<Entity>) {
        CHECK_THROWS_WITH(change_control(), Catch::Matchers::ContainsSubstring("Cannot change the player control of a critter on a map that is being destroyed"));
        refusals++;
        return CONTINUE_EVENT;
    }};
    auto on_unload_control {OnEvent(server->OnLocationUnload, refuse_control)};
    auto on_finish_control {OnEvent(server->OnLocationFinish, refuse_control)};

    server->UnloadLocation(loc);
    CHECK(refusals == 5);
    CHECK(GetLoadedNames(server, world).empty());

    auto result {OwnershipResult::NotFound};
    loc = server->TryLoadLocation(world.at("Location"), result);
    REQUIRE(loc);
    player_cr = server->CreateCritter(fn("StoredCritter"), true).hold_ref();
    server->MapMngr.TransferToMap(player_cr, require_refcount_ptr(server->EntityMngr.GetMap(world.at("Map"))), mpos {5, 5}, mdir {}, std::nullopt);
    refusals = 0;
    server->MapMngr.DestroyLocation(loc);
    CHECK(refusals == 2);
    CHECK_FALSE(player_cr->IsDestroyed());
    CHECK(player_cr->GetControlledByPlayer());
    CHECK(ReadRecords(server).empty());
}

TEST_CASE("ServerLocationUnloadingFollowsHandlers", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    auto loc {require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location")))};
    auto map {require_refcount_ptr(server->EntityMngr.GetMap(world.at("Map")))};
    auto guard {require_refcount_ptr(server->EntityMngr.GetCritter(world.at("Guard")))};
    auto trader {require_refcount_ptr(server->EntityMngr.GetCritter(world.at("Trader")))};
    auto shelter {server->MapMngr.CreateLocation(fn("StoredLocation"), vector<hstring> {fn("StoredMap")})};
    auto shelter_map {shelter->GetMaps().front()};
    server->EntityMngr.MakePersistent(shelter, true, true);
    auto visitor {server->CrMngr.CreateCritterOnMap(fn("StoredCritter"), nullptr, shelter_map, mpos {3, 3}, mdir {})};
    int32_t refusals {0};
    auto expect_refusal {[&refusals](string_view reason, const function<void()>& action) {
        CHECK_THROWS_WITH(action(), Catch::Matchers::ContainsSubstring(std::string {reason}));
        refusals++;
    }};

    auto on_unload {OnEvent(server->OnLocationUnload, [&](nptr<Entity> entity) {
        CHECK(entity == loc);
        CHECK(loc->IsUnloading());
        CHECK(map->IsUnloading());
        CHECK_FALSE(trader->IsDestroying());

        // Values are still saved, and the way out is open
        trader->SetScaleFactor(23);
        server->MapMngr.TransferToMap(guard, shelter_map, mpos {5, 5}, mdir {}, std::nullopt);
        server->CrMngr.DestroyCritter(require_refcount_ptr(server->EntityMngr.GetCritter(world.at("Stranger"))));

        // Nothing comes in any more, and the location neither dies nor leaves a second time
        expect_refusal("Cannot transfer a critter to a map that is being destroyed", [&] { server->MapMngr.TransferToMap(visitor, map, mpos {6, 6}, mdir {}, std::nullopt); });
        expect_refusal("being destroyed", [&] { (void)server->CrMngr.CreateCritterOnMap(fn("StoredCritter"), nullptr, map, mpos {6, 6}, mdir {}); });
        expect_refusal("Location is being destroyed or unloaded", [&] { server->UnloadLocation(loc); });
        server->MapMngr.DestroyLocation(loc);
        server->MapMngr.DestroyMap(map);
        CHECK(loc->IsUnloading());
        CHECK(map->IsUnloading());
        return CONTINUE_EVENT;
    })};
    auto on_critter_unload {OnEvent(server->OnCritterUnload, [&](nptr<Entity> entity) {
        CHECK(entity == trader);
        CHECK(trader->IsUnloading());
        trader->SetElevation(int16_t {4});
        trader->SetHideSprite(!trader->GetHideSprite());
        return CONTINUE_EVENT;
    })};
    bool hide_sprite {trader->GetHideSprite()};

    server->UnloadLocation(loc);
    CHECK(refusals == 3);
    CHECK(GetLoadedNames(server, world) == vector<string> {"Guard"});
    CHECK_FALSE(guard->IsDestroying());
    CHECK(guard->GetParent<Map>() == shelter_map);
    CHECK(shelter_map->GetCritterIds() == vector<ident_t> {visitor->GetId(), guard->GetId()});

    auto result {OwnershipResult::NotFound};
    REQUIRE(server->TryLoadLocation(world.at("Location"), result));
    auto loaded_map {server->EntityMngr.GetMap(world.at("Map"))};
    auto loaded_trader {server->EntityMngr.GetCritter(world.at("Trader"))};
    REQUIRE(loaded_map);
    REQUIRE(loaded_trader);
    CHECK(loaded_map->GetCritterIds() == vector<ident_t> {world.at("Trader")});
    CHECK(loaded_trader->GetScaleFactor() == 23);
    CHECK(loaded_trader->GetHideSprite() != hide_sprite);
    CHECK_FALSE(server->EntityMngr.GetCritter(world.at("Stranger")));
}

// A job that is still queued for the critter of before would take the place of the next one
TEST_CASE("ServerReloadedCritterMovesAgain", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    auto start_moving {[&] {
        auto trader {require_refcount_ptr(server->EntityMngr.GetCritter(world.at("Trader")))};
        server->StartCritterMoving(trader, uint16_t {1000}, vector<mdir> {hdir::East, hdir::East, hdir::East}, vector<uint16_t> {3}, ipos16 {}, nullptr);
        CHECK(trader->IsMoving());
        return trader;
    }};

    auto old_trader {start_moving()};
    mpos start_hex {old_trader->GetHex()};
    server->UnloadLocation(require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location"))));
    CHECK(old_trader->IsDestroyed());

    auto result {OwnershipResult::NotFound};
    REQUIRE(server->TryLoadLocation(world.at("Location"), result));

    if (FO_PERSISTENT_CRITTER_POSITION == 0) {
        server->MapMngr.TransferToMap(require_refcount_ptr(server->EntityMngr.GetCritter(world.at("Trader"))), require_refcount_ptr(server->EntityMngr.GetMap(world.at("Map"))), start_hex, mdir {}, std::nullopt);
    }

    auto trader {start_moving()};
    CHECK(trader != old_trader);
    CHECK(trader->GetHex() == start_hex);

    bool arrived {false};

    for (int32_t attempt {0}; attempt < 1000 && !arrived; attempt++) {
        server->Unlock();
        server_locked = false;
        coarse_sleep(std::chrono::milliseconds {5});
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        server_locked = true;
        server->RequireCurrentSyncContext()->SyncEntity(trader);
        arrived = !trader->IsMoving() && trader->GetHex() != start_hex;
    }

    CHECK(arrived);
}

TEST_CASE("ServerReloadedEntitiesHaveNoOldTimers", "[server][entity][loading]")
{
    ScriptFuncDesc timer_desc {};
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    timer_desc = BakerTests::MakeNoopCallbackDesc(fn("LocationLoading::Timer"));
    vector<uint32_t> scheduled {};
    vector<uint32_t> cancelled {};
    TimeEventManager::DispatcherHooks hooks {};
    hooks.Schedule = [&](refcount_ptr<Entity>, uint32_t event_id, timespan) { scheduled.emplace_back(event_id); };
    hooks.Cancel = [&](uint32_t event_id) { cancelled.emplace_back(event_id); };
    server->TimeEventMngr.SetDispatcherHooks(std::move(hooks));
    auto clear_hooks {scope_exit([&server]() noexcept { safe_call([&server] { server->TimeEventMngr.ClearDispatcherHooks(); }); })};

    auto start_timer {[&](ptr<Entity> entity) {
        ScriptFunc<void> timer_func {&timer_desc};
        (void)server->TimeEventMngr.StartTimeEvent(entity, Entity::TimeEventData::FuncType {std::move(timer_func)}, std::chrono::seconds {1}, std::chrono::seconds {1}, {});
    }};

    auto unload {[&] {
        auto loc {require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location")))};

        for (auto& entity : server->EntityMngr.GetEntityTree(loc)) {
            start_timer(entity);
        }

        REQUIRE(scheduled.size() == world.size());
        server->UnloadLocation(loc);
        std::ranges::sort(scheduled);
        std::ranges::sort(cancelled);
        CHECK(cancelled == scheduled);
        scheduled.clear();
        cancelled.clear();
    }};

    unload();
    auto result {OwnershipResult::NotFound};
    REQUIRE(server->TryLoadLocation(world.at("Location"), result));
    CHECK(scheduled.empty());
    unload();
}

TEST_CASE("ServerLocationUnloadingEjectsSpectators", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    auto loc {require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location")))};
    auto map {require_refcount_ptr(server->EntityMngr.GetMap(world.at("Map")))};
    auto net_connection {NetworkServer::CreateDummyConnection(server->Settings, NetworkServer::DummyConnectionState::Connected)};
    auto connection {safe_alloc::make_shared<ServerConnection>(server->Settings, std::move(net_connection), BakerTests::MakeTestChannelIdentity())};
    auto spectator {safe_alloc::make_refcounted<Player>(server, ident_t {}, std::move(connection))};

    auto ctx {server->RequireCurrentSyncContext()};
    small_vector<ptr<ServerEntity>, 2> cover {loc, spectator};
    ctx->SyncEntities(cover);
    spectator->SetViewMap(map, mpos {10, 10});
    REQUIRE(spectator->GetViewMapTarget());

    // Nobody can be sent away without the cover of the spectator, so nothing begins
    ctx->SyncEntity(loc);
    CHECK_THROWS_WITH(server->UnloadLocation(loc), Catch::Matchers::ContainsSubstring("Entity access without sync"));
    CHECK_FALSE(loc->IsDestroying());
    CHECK_FALSE(map->IsDestroying());
    CHECK(GetLoadedNames(server, world).size() == world.size());

    ctx->SyncEntities(cover);
    CHECK(spectator->GetViewMapTarget());
    server->UnloadLocation(loc);
    CHECK_FALSE(spectator->GetViewMapTarget());
    CHECK(GetLoadedNames(server, world).empty());
}

// A start asks about every stored location that is not in memory yet
TEST_CASE("ServerStartupLoadsWhatHandlersChoose", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    auto distant_world {CreateStoredWorld(server, "DistantLocation")};
    auto present_world {CreateStoredWorld(server)};
    server->UnloadLocation(require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location"))));
    server->UnloadLocation(require_refcount_ptr(server->EntityMngr.GetLocation(distant_world.at("Location"))));
    auto records {ReadRecords(server)};

    map<ident_t, string> questions {};
    auto answer {CONTINUE_EVENT};
    auto on_startup_load {OnFire(server->OnLocationStartupLoad, [&](FuncCallData& call) {
        ptr<void> loc_id_data {call.ArgsData[0]};
        ptr<void> loc_pid_data {call.ArgsData[1]};
        ptr<void> load_data {call.ArgsData[2]};
        ident_t loc_id {*cast_from_void<ident_t*>(loc_id_data)};
        hstring loc_pid {*cast_from_void<hstring*>(loc_pid_data)};
        questions.emplace(loc_id, string {loc_pid.as_str()});
        *cast_from_void<bool*>(load_data) = loc_pid != fn("DistantLocation");
        return answer;
    })};
    map<ident_t, string> all_questions {{world.at("Location"), "StoredLocation"}, {distant_world.at("Location"), "DistantLocation"}};

    LogRecorder log {};

    auto damage {[&](const StoredWorld& damaged_world) {
        server->DbStorage.Update(fn("Maps"), damaged_world.at("Map"), "LocId", AnyData::Value {int64_t {5}});
        records = ReadRecords(server);
        return strex("Map {} is listed by a holder that its record does not name", damaged_world.at("Map")).str();
    }};

    SECTION("TheRestStaysInTheDatabase")
    {
        // What nobody wants cannot fail the start either
        (void)damage(distant_world);
        REQUIRE_NOTHROW(server->EntityMngr.LoadEntities(false));
        CHECK(questions == all_questions);
        CHECK(GetLoadedNames(server, world).size() == world.size());
        CHECK(GetLoadedNames(server, distant_world).empty());
        CHECK(server->EntityMngr.GetEntitiesCount() == empty_count + world.size() + present_world.size());
        CHECK(log.Contains("Left 1 locations in the database"));
        CHECK(CompareRecords(world, records, ReadRecords(server)).empty());
    }

    SECTION("HandlerLoadsItItself")
    {
        auto on_second_question {OnFire(server->OnLocationStartupLoad, [&](FuncCallData& call) {
            ptr<void> loc_id_data {call.ArgsData[0]};
            auto result {OwnershipResult::None};
            (void)server->TryLoadLocation(*cast_from_void<ident_t*>(loc_id_data), result);
            return CONTINUE_EVENT;
        })};

        REQUIRE_NOTHROW(server->EntityMngr.LoadEntities(false));
        CHECK(GetLoadedNames(server, world).size() == world.size());
        CHECK(GetLoadedNames(server, distant_world).size() == distant_world.size());
        CHECK(server->EntityMngr.GetUnloadedLocationsCount() == 0);
    }

    // The answer belongs to the location as the handler has left it
    SECTION("HandlerChangesWhatItIsAskedAbout")
    {
        ident_t new_map_id {};
        auto on_second_question {OnFire(server->OnLocationStartupLoad, [&](FuncCallData& call) {
            ptr<void> loc_id_data {call.ArgsData[0]};
            auto result {OwnershipResult::None};
            auto loc {require_refcount_ptr(server->TryLoadLocation(*cast_from_void<ident_t*>(loc_id_data), result))};

            if (loc->GetId() == world.at("Location")) {
                new_map_id = server->MapMngr.CreateMap(fn("StoredMap"), loc)->GetId();
                server->UnloadLocation(loc);
            }
            else {
                server->MapMngr.DestroyLocation(loc);
            }

            return CONTINUE_EVENT;
        })};

        REQUIRE_NOTHROW(server->EntityMngr.LoadEntities(false));
        CHECK(questions == all_questions);
        CHECK(GetLoadedNames(server, world).size() == world.size());
        REQUIRE(server->EntityMngr.GetMap(new_map_id));
        CHECK(server->EntityMngr.GetMap(new_map_id)->GetLocation() == server->EntityMngr.GetLocation(world.at("Location")));
        CHECK(GetLoadedNames(server, distant_world).empty());
        CHECK(server->EntityMngr.GetUnloadedLocationsCount() == 0);
    }

    SECTION("HandlerDestroysWhatIsStillToCome")
    {
        bool loads_it_itself {GENERATE(false, true)};
        CAPTURE(loads_it_itself);
        ident_t destroyed_id {};
        auto on_second_question {OnFire(server->OnLocationStartupLoad, [&](FuncCallData& call) {
            ptr<void> loc_id_data {call.ArgsData[0]};

            if (!destroyed_id) {
                destroyed_id = *cast_from_void<ident_t*>(loc_id_data) == world.at("Location") ? distant_world.at("Location") : world.at("Location");
                auto result {OwnershipResult::None};
                server->MapMngr.DestroyLocation(require_refcount_ptr(server->TryLoadLocation(destroyed_id, result)));

                if (loads_it_itself) {
                    CHECK(server->TryLoadLocation(*cast_from_void<ident_t*>(loc_id_data), result));
                }
            }

            return CONTINUE_EVENT;
        })};

        REQUIRE_NOTHROW(server->EntityMngr.LoadEntities(false));
        CHECK(questions.size() == 1);
        CHECK_FALSE(questions.contains(destroyed_id));
        CHECK(GetLoadedNames(server, destroyed_id == world.at("Location") ? world : distant_world).empty());
        CHECK_FALSE(log.Contains("has no record"));
    }

    // Scripts can have loaded or created it before the start asks for the others
    SECTION("HandlerDestroysWhatIsInMemory")
    {
        auto on_second_question {OnFire(server->OnLocationStartupLoad, [&](FuncCallData&) {
            if (auto loc {server->EntityMngr.GetLocation(present_world.at("Location"))}) {
                server->MapMngr.DestroyLocation(loc);
            }

            return CONTINUE_EVENT;
        })};

        REQUIRE_NOTHROW(server->EntityMngr.LoadEntities(false));
        CHECK(questions == all_questions);
        CHECK(GetLoadedNames(server, world).size() == world.size());
        CHECK(GetLoadedNames(server, present_world).empty());
    }

    SECTION("WholeWorldNeedsNoQuestions")
    {
        REQUIRE_NOTHROW(server->EntityMngr.LoadEntities(true));
        CHECK(server->EntityMngr.GetUnloadedLocationsCount() == 0);
        CHECK(questions.empty());
        CHECK(GetLoadedNames(server, world).size() == world.size());
        CHECK(GetLoadedNames(server, distant_world).size() == distant_world.size());
        CHECK_FALSE(log.Contains("locations in the database"));
        CHECK(CompareRecords(world, records, ReadRecords(server)).empty());
    }

    SECTION("HandlerStopsTheStart")
    {
        answer = STOP_EVENT;
        CHECK_THROWS_AS(server->EntityMngr.LoadEntities(false), ServerInitException);
        CHECK(questions.size() == 1);
        CHECK(server->EntityMngr.GetEntitiesCount() == empty_count + present_world.size());
    }

    SECTION("EveryDamagedLocationIsReported")
    {
        string first_report {damage(world)};
        string second_report {damage(distant_world)};
        CHECK_THROWS_WITH(server->EntityMngr.LoadEntities(true), Catch::Matchers::ContainsSubstring("Load entities failed") && Catch::Matchers::ContainsSubstring("\n- 2\n- "));
        CHECK(log.Contains(first_report));
        CHECK(log.Contains(second_report));
        CHECK(server->EntityMngr.GetEntitiesCount() == empty_count + present_world.size());
    }
}

// At a start the handlers of one location can send away what belongs to another one whose turn is still to come
TEST_CASE("ServerStartInitializesWhoeverHasLeftBeforeItsTurn", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    vector<StoredWorld> worlds {CreateStoredWorld(server), CreateStoredWorld(server)};

    for (const auto& world : worlds) {
        server->UnloadLocation(require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location"))));
    }

    bool during_init {GENERATE(false, true)};
    CAPTURE(during_init);
    map<ident_t, int32_t> init_events {};
    bool has_left {false};
    auto get_id {[](nptr<Entity> entity) { return require_refcount_ptr(entity.dyn_cast<ServerEntity>().try_hold_ref())->GetId(); }};
    auto get_critter {[&](const StoredWorld& world, string_view name) { return require_refcount_ptr(server->EntityMngr.GetCritter(world.at(string {name}))); }};

    // The first one who is asked while the other location is in memory
    auto send_away {[&](ident_t asked_id, string_view asked_name) {
        for (size_t i {0}; i < worlds.size() && !has_left; i++) {
            const auto& world {worlds[i]};
            const auto& other_world {worlds[1 - i]};

            if (world.at(string {asked_name}) != asked_id || !server->EntityMngr.GetLocation(other_world.at("Location"))) {
                continue;
            }

            has_left = true;
            server->MapMngr.TransferOffMap(get_critter(other_world, "Trader"), {});

            // The guard and his map have had their turn
            if (during_init) {
                auto map {require_refcount_ptr(server->EntityMngr.GetMap(world.at("Map")))};
                auto chest {require_refcount_ptr(server->EntityMngr.GetItem(other_world.at("Chest")))};
                server->MapMngr.TransferToMap(get_critter(other_world, "Stranger"), map, mpos {7, 7}, mdir {}, std::nullopt);
                (void)server->ItemMngr.MoveItem(chest, get_critter(world, "Guard"));
            }
        }
    }};

    auto on_pre_load {OnEvent(server->OnCritterPreLoad, [&](nptr<Entity> entity) {
        if (!during_init) {
            send_away(get_id(entity), "Guard");
        }

        return CONTINUE_EVENT;
    })};
    auto on_critter_init {OnEvent(server->OnCritterInit, [&](nptr<Entity> entity) {
        init_events[get_id(entity)]++;

        if (during_init) {
            send_away(get_id(entity), "Stranger");
        }

        return CONTINUE_EVENT;
    })};
    auto on_item_init {OnEvent(server->OnItemInit, [&](nptr<Entity> entity) {
        init_events[get_id(entity)]++;
        return CONTINUE_EVENT;
    })};

    server->EntityMngr.LoadEntities(true);
    server->EntityMngr.InitLoadedEntities();
    CHECK(has_left);

    for (const auto& world : worlds) {
        for (string_view name : {"Guard", "Trader", "Stranger", "Bag", "Coin", "Chest", "Jewel"}) {
            CAPTURE(name);
            CHECK(init_events[world.at(string {name})] == 1);
        }
    }
}

#if FO_DATABASE_JSON
// Silence of the database says nothing about the location, so it is told apart from a damaged one
TEST_CASE("ServerLocationWithoutAnswerOfTheDatabaseIsUnavailable", "[server][entity][loading]")
{
    string dir {fs::path_to_string(std::filesystem::temp_directory_path() / std::format("fo_location_loading_{}", std::chrono::steady_clock::now().time_since_epoch().count()))};
    auto remove_dir {scope_exit([&dir]() noexcept {
        std::error_code ec {};
        std::filesystem::remove_all(std::filesystem::path {fs::make_path(dir)}, ec);
    })};
    MAKE_LOCATION_LOADING_SERVER_IN(strex("JSON {}", dir).str());

    auto world {CreateStoredWorld(server)};
    auto records {ReadRecords(server)};
    server->UnloadLocation(require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location"))));
    server->DbStorage.WaitCommitChanges();

    // A read without an answer closes the storage until it is reached again
    auto wait_for_storage {[&] {
        for (int32_t attempt {0}; attempt < 1000; attempt++) {
            try {
                (void)server->DbStorage.GetAllIntIds(fn("Locations"));
                return true;
            }
            catch (const DataBaseException&) {
                coarse_sleep(std::chrono::milliseconds {5});
            }
        }

        return false;
    }};

    for (const auto& [collection, name] : vector<pair<string, string>> {{"Locations", "Location"}, {"Maps", "Map"}, {"Items", "Coin"}, {"StoredChilds", "NestedRecord"}}) {
        CAPTURE(name);
        string path {strex("{}/{}/{}.json", dir, collection, world.at(name)).str()};
        auto file {fs::read_file(path)};
        REQUIRE(file);
        REQUIRE(fs::write_file(path, string_view {"{"}));

        auto result {OwnershipResult::Granted};
        CHECK_FALSE(server->TryLoadLocation(world.at("Location"), result));
        CHECK(result == OwnershipResult::Unavailable);
        CHECK(server->EntityMngr.GetEntitiesCount() == empty_count);

        REQUIRE(wait_for_storage());
        CHECK_THROWS_WITH(server->EntityMngr.LoadEntities(true), Catch::Matchers::ContainsSubstring("the database has not answered"));
        CHECK(server->EntityMngr.GetEntitiesCount() == empty_count);

        REQUIRE(fs::write_file(path, *file));
        REQUIRE(wait_for_storage());
    }

    auto result {OwnershipResult::NotFound};
    CHECK(server->TryLoadLocation(world.at("Location"), result));
    CHECK(result == OwnershipResult::Granted);
    CHECK(CompareRecords(world, records, ReadRecords(server)).empty());
}
#endif

#if FO_ANGELSCRIPT_SCRIPTING
TEST_CASE("ServerStartsWithTheLocationsThatScriptsChoose", "[server][entity][loading]")
{
    string storage_name {strex("Memory location_loading_{}", std::chrono::steady_clock::now().time_since_epoch().count()).str()};
    GlobalSettings storage_settings {MakeLocationLoadingSettings()};
    DataBase storage {ConnectToDataBase(&storage_settings, storage_name, {}, {})}; // The records live as long as somebody holds the storage
    StoredWorld world {};
    StoredWorld distant_world {};

    auto run_server {[&](string_view handler, const function<void(ptr<ServerEngine>)>& action) {
        GlobalSettings settings {MakeLocationLoadingSettings(storage_name)};
        string script {strex(R"(
namespace LocationLoading
{{

[[ModuleInit]]
void InitModule()
{{
    Game.OnLocationStartupLoad.Subscribe(OnLocationStartupLoad);
}}

[[Event]]
EventResult OnLocationStartupLoad(ident locId, hstring locPid, bool& load)
{{
    {}
}}

}}
)",
            handler)
                .str()};
        auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, MakeLocationLoadingResources(script))};
        bool started {WaitForLocationLoadingStartup(server)};
        auto shutdown {scope_exit([&]() noexcept { safe_call([&] { server->Shutdown(); }); })};

        if (started) {
            REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
            auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
            action(server);
        }

        return started;
    }};

    REQUIRE(run_server("return EventResult::ContinueChain;", [&](ptr<ServerEngine> server) {
        world = CreateStoredWorld(server);
        distant_world = CreateStoredWorld(server, "DistantLocation");
    }));

    REQUIRE(run_server(R"(load = locPid != "DistantLocation".hstr(); return EventResult::ContinueChain;)", [&](ptr<ServerEngine> server) {
        CHECK(GetLoadedNames(server, world).size() == world.size());
        CHECK(GetLoadedNames(server, distant_world).empty());

        auto result {OwnershipResult::NotFound};
        CHECK(server->TryLoadLocation(distant_world.at("Location"), result));
        CHECK(GetLoadedNames(server, distant_world).size() == distant_world.size());
    }));

    CHECK_FALSE(run_server("return EventResult::StopChain;", [](ptr<ServerEngine>) { FAIL("The start has not stopped"); }));

    // Nobody decides anything, so the whole world comes back
    REQUIRE(run_server("return EventResult::ContinueChain;", [&](ptr<ServerEngine> server) {
        CHECK(GetLoadedNames(server, world).size() == world.size());
        CHECK(GetLoadedNames(server, distant_world).size() == distant_world.size());
    }));
}
#endif

// The critter of a player only visits a location, so its record outlives the persistence of the place
TEST_CASE("ServerTemporaryLocationKeepsRecordOfVisitingPlayerCritter", "[server][entity][loading]")
{
    MAKE_LOCATION_LOADING_SERVER();

    auto world {CreateStoredWorld(server)};
    auto loc {require_refcount_ptr(server->EntityMngr.GetLocation(world.at("Location")))};
    auto map {require_refcount_ptr(server->EntityMngr.GetMap(world.at("Map")))};
    auto player_cr {server->CreateCritter(fn("StoredCritter"), true)};
    server->EntityMngr.MakePersistent(player_cr, true, true);
    auto item {server->CrMngr.AddItemToCritter(player_cr, server->ItemMngr.CreateItem(fn("StoredItem"), nullptr), false)};
    server->MapMngr.TransferToMap(player_cr, map, mpos {5, 5}, mdir {}, std::nullopt);
    REQUIRE(map->GetCritterIds() == vector<ident_t> {world.at("Guard"), world.at("Trader")});

    server->EntityMngr.MakePersistent(loc, false, true);
    CHECK(player_cr->IsPersistent());
    CHECK(player_cr->IsExplicitlyPersistent());
    CHECK(item->IsPersistent());
    CHECK_FALSE(map->IsPersistent());

    auto records {ReadRecords(server)};
    CHECK(records.size() == 2);
    CHECK(records.contains(pair {string {"Critters"}, player_cr->GetId().underlying_value()}));
    CHECK(records.contains(pair {string {"Items"}, item->GetId().underlying_value()}));

    server->EntityMngr.MakePersistent(loc, true, true);
    CHECK(map->GetCritterIds() == vector<ident_t> {world.at("Guard"), world.at("Trader")});
    CHECK(ReadRecords(server).size() == world.size() + 2);
}

static void ApplyRecordedWrite(StoredRecords& records, const RecordedWrite& write)
{
    if (write.Type == DataBaseChangeType::Insert) {
        records.insert_or_assign(write.Record, write.Doc.Copy());
    }
    else if (write.Type == DataBaseChangeType::Delete) {
        records.erase(write.Record);
    }
    else if (auto it {records.find(write.Record)}; it != records.end()) {
        for (const auto& [field, value] : write.Doc) {
            it->second.Assign(field, value.Copy());
        }
    }
}

// A crash keeps the changes up to some moment, and whatever moment that is, the world comes up again
TEST_CASE("ServerWorldLoadsAfterACrashAtAnyMoment", "[server][entity][loading]")
{
    string storage_name {strex("location_loading_{}", std::chrono::steady_clock::now().time_since_epoch().count()).str()};
    MAKE_LOCATION_LOADING_SERVER_IN(strex("Memory {}", storage_name).str());

    auto world {CreateStoredWorld(server)};
    auto other_world {CreateStoredWorld(server)};
    auto get_location {[&](const StoredWorld& stored_world) { return require_refcount_ptr(server->EntityMngr.GetLocation(stored_world.at("Location"))); }};
    auto get_map {[&](string_view name) { return require_refcount_ptr(server->EntityMngr.GetMap(world.at(string {name}))); }};
    auto get_other_map {[&](string_view name) { return require_refcount_ptr(server->EntityMngr.GetMap(other_world.at(string {name}))); }};
    auto get_critter {[&](string_view name) { return require_refcount_ptr(server->EntityMngr.GetCritter(world.at(string {name}))); }};
    auto get_item {[&](string_view name) { return require_refcount_ptr(server->EntityMngr.GetItem(world.at(string {name}))); }};
    auto get_record {[&](string_view name) { return require_refcount_ptr(server->EntityMngr.GetEntity(world.at(string {name}))); }};
    auto make_item {[&] { return server->ItemMngr.CreateItem(fn("StoredItem"), nullptr); }};
    auto make_record {[&](ptr<Entity> holder, string_view entry) { return server->EntityMngr.CreateCustomInnerEntity(holder, fn(entry), {}); }};
    auto load {[&](ident_t loc_id) {
        auto result {OwnershipResult::Unavailable};
        (void)server->TryLoadLocation(loc_id, result);
        return result;
    }};

    // A critter with something of its own that comes from outside of the world
    auto make_traveller {[&](bool for_player) {
        auto traveller {server->CreateCritter(fn("StoredCritter"), for_player)};
        auto backpack {server->CrMngr.AddItemToCritter(traveller, make_item(), false)};
        (void)backpack->AddItemToContainer(make_item(), {});
        (void)make_record(traveller, "CritterRecords");
        return traveller;
    }};

    // An NPC with a record of its own
    auto make_settler {[&] {
        auto settler {make_traveller(false)};
        server->EntityMngr.MakePersistent(settler, true, true);
        return settler;
    }};

    function<void()> operation {};
    vector<ident_t> loc_ids {world.at("Location"), other_world.at("Location")};
    bool whole_or_gone {false}; // The operation takes the location as a whole, and a crash may not leave a part of it

    SECTION("ItemOnMapIsDestroyed")
    {
        operation = [&] { server->ItemMngr.DestroyItem(get_item("Chest")); };
    }
    SECTION("ItemOfCritterIsDestroyed")
    {
        operation = [&] { server->ItemMngr.DestroyItem(get_item("Bag")); };
    }
    SECTION("ItemInContainerIsDestroyed")
    {
        operation = [&] { server->ItemMngr.DestroyItem(get_item("Coin")); };
    }
    SECTION("ItemMovesFromMapToCritter")
    {
        operation = [&] { (void)server->ItemMngr.MoveItem(get_item("Chest"), get_critter("Guard")); };
    }
    SECTION("ItemMovesFromCritterToMap")
    {
        operation = [&] { (void)server->ItemMngr.MoveItem(get_item("Bag"), get_map("OtherMap"), mpos {1, 1}, mdir {}); };
    }
    SECTION("ItemMovesBetweenContainers")
    {
        operation = [&] { (void)server->ItemMngr.MoveItem(get_item("Coin"), get_item("Chest"), any_t {}); };
    }
    SECTION("ItemMovesToAnotherLocation")
    {
        operation = [&] { (void)server->ItemMngr.MoveItem(get_item("Bag"), get_other_map("Map"), mpos {1, 1}, mdir {}); };
    }
    SECTION("ItemsAppear")
    {
        operation = [&] {
            auto chest {server->ItemMngr.CreateItemOnHex(get_map("Map"), mpos {2, 2}, mdir {}, fn("StoredItem"), nullptr)};
            auto box {make_item()};
            (void)box->AddItemToContainer(make_item(), {});
            (void)make_record(box, "ItemRecords");
            (void)chest->AddItemToContainer(box, {});
            (void)server->CrMngr.AddItemToCritter(get_critter("Guard"), make_item(), false);
        };
    }
    SECTION("CritterMovesToAnotherMap")
    {
        operation = [&] { server->MapMngr.TransferToMap(get_critter("Trader"), get_map("OtherMap"), mpos {1, 1}, mdir {}, std::nullopt); };
    }
    SECTION("CritterMovesToAnotherLocation")
    {
        operation = [&] { server->MapMngr.TransferToMap(get_critter("Trader"), get_other_map("Map"), mpos {1, 1}, mdir {}, std::nullopt); };
    }
    SECTION("CritterLeavesTheMap")
    {
        operation = [&] { server->MapMngr.TransferOffMap(get_critter("Trader"), {}); };
    }
    SECTION("PersistentCritterLeavesTheMap")
    {
        server->EntityMngr.MakePersistent(get_critter("Trader"), true, true);
        operation = [&] {
            server->MapMngr.TransferOffMap(get_critter("Trader"), {});
            CHECK(get_critter("Trader")->IsPersistent());
        };
    }
    SECTION("CritterIsDestroyed")
    {
        operation = [&] { server->CrMngr.DestroyCritter(get_critter("Trader")); };
    }
    SECTION("CritterAppears")
    {
        operation = [&] {
            auto cr {server->CrMngr.CreateCritterOnMap(fn("StoredCritter"), nullptr, get_map("Map"), mpos {2, 2}, mdir {})};
            auto bag {server->CrMngr.AddItemToCritter(cr, make_item(), false)};
            (void)bag->AddItemToContainer(make_item(), {});
        };
    }
    SECTION("TravellerComesToStay")
    {
        auto traveller {make_traveller(false)};
        operation = [&, traveller] { server->MapMngr.TransferToMap(traveller, get_map("Map"), mpos {2, 2}, mdir {}, std::nullopt); };
    }
    SECTION("SettlerMovesAround")
    {
        auto settler {make_settler()};
        operation = [&, settler] {
            server->MapMngr.TransferToMap(settler, get_map("Map"), mpos {2, 2}, mdir {}, std::nullopt);
            server->MapMngr.TransferToMap(settler, get_other_map("Map"), mpos {2, 2}, mdir {}, std::nullopt);
            server->MapMngr.TransferOffMap(settler, {});
        };
    }
    SECTION("SettlerSeesItsCampStored")
    {
        auto camp {server->MapMngr.CreateLocation(fn("StoredLocation"), vector<hstring> {fn("StoredMap"), fn("StoredMap")})};
        server->MapMngr.TransferToMap(make_settler(), camp->GetMaps()[0], mpos {2, 2}, mdir {}, std::nullopt);
        server->MapMngr.TransferToMap(make_settler(), camp->GetMaps()[1], mpos {2, 2}, mdir {}, std::nullopt);
        loc_ids.emplace_back(camp->GetId());
        operation = [&, camp] { server->EntityMngr.MakePersistent(camp, true, true); };
    }
    SECTION("SettlerOutlivesTheLocation")
    {
        auto settler {make_settler()};
        server->MapMngr.TransferToMap(settler, get_map("Map"), mpos {2, 2}, mdir {}, std::nullopt);
        operation = [&, settler] {
            auto on_finish {OnEvent(server->OnMapFinish, [&](nptr<Entity>) {
                if (settler->GetMapId()) {
                    server->MapMngr.TransferOffMap(settler, {});
                }

                return CONTINUE_EVENT;
            })};
            server->MapMngr.DestroyLocation(get_location(world));
            CHECK(settler->IsPersistent());
        };
    }
    SECTION("PlayerTakesAndLeavesACritter")
    {
        server->EntityMngr.MakePersistent(get_critter("Trader"), true, true);
        operation = [&] {
            get_critter("Trader")->MarkIsForPlayer();
            get_critter("Trader")->UnmarkIsForPlayer();
        };
    }
    SECTION("PlayerComesAndGoes")
    {
        auto traveller {make_traveller(true)};
        operation = [&, traveller] {
            server->EntityMngr.MakePersistent(traveller, true, true);
            server->MapMngr.TransferToMap(traveller, get_map("Map"), mpos {2, 2}, mdir {}, std::nullopt);
            server->MapMngr.TransferToMap(traveller, get_other_map("Map"), mpos {2, 2}, mdir {}, std::nullopt);
            server->MapMngr.TransferOffMap(traveller, {});
            ident_t traveller_id {traveller->GetId()};
            server->UnloadCritter(traveller);
            server->DestroyUnloadedCritter(traveller_id);
        };
    }
    SECTION("MapIsDestroyed")
    {
        operation = [&] { server->MapMngr.DestroyMap(get_map("Map")); };
    }
    SECTION("MapAppears")
    {
        operation = [&] {
            auto map {server->MapMngr.CreateMap(fn("StoredMap"), get_location(world))};
            (void)server->ItemMngr.CreateItemOnHex(map, mpos {2, 2}, mdir {}, fn("StoredItem"), nullptr);
        };
    }
    SECTION("LocationIsDestroyed")
    {
        whole_or_gone = true;
        operation = [&] { server->MapMngr.DestroyLocation(get_location(world)); };
    }
    SECTION("LocationBecomesTemporaryAndComesBack")
    {
        whole_or_gone = true;
        operation = [&] {
            server->EntityMngr.MakePersistent(get_location(world), false, true);
            server->EntityMngr.MakePersistent(get_location(world), true, true);
        };
    }
    SECTION("RecordsAreDestroyed")
    {
        operation = [&] {
            server->EntityMngr.DestroyEntity(get_record("TraderRecord"));
            server->EntityMngr.DestroyEntity(get_record("LocationRecord"));
            server->EntityMngr.DestroyEntity(get_record("JewelRecord"));
        };
    }
    SECTION("RecordsAppear")
    {
        operation = [&] {
            (void)make_record(make_record(get_location(world), "OtherLocationRecords"), "NestedRecords");
            (void)make_record(make_record(get_map("OtherMap"), "MapRecords"), "NestedRecords");
            (void)make_record(get_record("JewelRecord"), "NestedRecords");
        };
    }
    SECTION("PreLoadHandlersChangeTheWorld")
    {
        server->UnloadLocation(get_location(world));
        operation = [&] {
            auto on_pre_load {OnEvent(server->OnCritterPreLoad, [&](nptr<Entity> entity) {
                auto cr {require_refcount_ptr(entity.dyn_cast<Critter>().try_hold_ref())};

                if (cr->GetId() == world.at("Guard")) {
                    server->EntityMngr.MakePersistent(cr, true, true);
                    (void)server->CrMngr.AddItemToCritter(cr, make_item(), false);
                }
                else if (cr->GetId() == world.at("Trader")) {
                    server->ItemMngr.DestroyItem(get_item("Bag"));
                    server->CrMngr.DestroyCritter(cr);
                }

                return CONTINUE_EVENT;
            })};
            CHECK(load(world.at("Location")) == OwnershipResult::Granted);
        };
    }
    SECTION("OutdatedRecordsAreCorrected")
    {
        server->UnloadLocation(get_location(world));
        server->DbStorage.Update(fn("Items"), world.at("Chest"), "_Proto", AnyData::Value {string {"RetiredItem"}});
        server->DbStorage.Update(fn("Critters"), world.at("Trader"), "_Proto", AnyData::Value {string {"RetiredCritter"}});
        ForgetPlacements(server, std::nullopt);
        server->DbStorage.Update(fn("Critters"), world.at("Stranger"), "MapId", AnyData::Value {world.at("Map").underlying_value()});
        server->DbStorage.Update(fn("Maps"), world.at("Map"), "LocMapIndex", AnyData::Value {int64_t {3}});
        operation = [&] { CHECK(load(world.at("Location")) == OwnershipResult::Granted); };
    }

    mutex writes_locker {};
    vector<RecordedWrite> writes {};
    auto records {ReadRecords(server)};
    DataBaseMemory::SetWriteHook(storage_name, [&](ptr<const DataBaseSettings>, const_span<DataBaseWrite> new_writes) {
        scoped_lock locker {writes_locker};

        for (const auto& write : new_writes) {
            if (std::holds_alternative<ident_t>(write.RecordId) && write.CollectionName != fn("Game")) {
                writes.emplace_back(RecordedWrite {.Type = write.Type, .Record = {string {write.CollectionName.as_str()}, std::get<ident_t>(write.RecordId).underlying_value()}, .Doc = write.Doc ? write.Doc->Copy() : AnyData::Document {}});
            }
        }

        return DataBaseMemory::WriteFate::Apply;
    });
    operation();
    auto changed_records {ReadRecords(server)};
    DataBaseMemory::SetWriteHook(storage_name, {});
    REQUIRE_FALSE(writes.empty());

    // The process is gone, and the next one finds nothing but records
    auto forget_world {[&] {
        for (auto& loc : server->EntityMngr.GetLocations()) {
            server->UnloadLocation(loc);
        }
        for (auto& cr : server->EntityMngr.GetCritters()) {
            if (cr->IsPersistent()) {
                server->UnloadCritter(cr);
            }
            else {
                server->CrMngr.DestroyCritter(cr);
            }
        }

        REQUIRE(server->EntityMngr.GetEntitiesCount() == empty_count);
    }};
    forget_world();

    auto restore_records {[&] {
        for (const auto& [key, doc] : ReadRecords(server)) {
            server->DbStorage.Delete(fn(key.first), ident_t {key.second});
        }
        for (const auto& [key, doc] : records) {
            server->DbStorage.Insert(fn(key.first), ident_t {key.second}, doc);
        }
    }};
    auto load_locations {[&] {
        for (ident_t loc_id : loc_ids) {
            CHECK(load(loc_id) == (records.contains(pair {string {"Locations"}, loc_id.underlying_value()}) ? OwnershipResult::Granted : OwnershipResult::NotFound));
        }
    }};

    for (size_t count {0}; count <= writes.size(); count++) {
        if (count != 0) {
            ApplyRecordedWrite(records, writes[count - 1]);
        }

        CAPTURE(count, writes.size());

        if (count == writes.size()) {
            CHECK(CompareRecords(world, changed_records, records).empty());
        }

        // Whoever is separate can be back before the locations are, and an old list of a map takes nobody away
        for (bool die : {false, true}) {
            CAPTURE(die);
            restore_records();
            auto refuge {server->MapMngr.CreateLocation(fn("StoredLocation"), vector<hstring> {fn("StoredMap")}).hold_ref()};
            auto refuge_map {refuge->GetMaps().front().hold_ref()};
            server->EntityMngr.MakePersistent(refuge, true, true);
            vector<ident_t> separate_ids {};

            for (const auto& [key, doc] : records) {
                if (key.first != "Critters" || ReadPlacement(records, ident_t {key.second}) != false || doc["_Proto"].AsString() == "RetiredCritter") {
                    continue;
                }

                separate_ids.emplace_back(ident_t {key.second});
                auto cr {server->LoadCritter(separate_ids.back(), false)};

                if (die) {
                    server->CrMngr.DestroyCritter(cr);
                }
                else {
                    server->MapMngr.TransferToMap(cr, refuge_map, mpos {2, 2}, mdir {}, std::nullopt);
                }
            }

            load_locations();

            for (ident_t id : separate_ids) {
                CAPTURE(id);
                auto cr {server->EntityMngr.GetCritter(id)};
                CHECK(!cr == die);
                CHECK((!cr || cr->GetParent<Map>() == refuge_map));
            }

            forget_world();
        }

        restore_records();
        load_locations();

        if (whole_or_gone) {
            CHECK(GetLoadedNames(server, world).size() == (server->EntityMngr.GetLocation(world.at("Location")) ? world.size() : 0));
        }

        // Also a critter that no map lists has to be whole. A record that waits for a location in vain is what a deletion or a
        // creation has left behind, and never somebody who keeps the record all the time
        for (const auto& [key, doc] : records) {
            ident_t id {key.second};

            if (key.first != "Critters" || server->EntityMngr.GetCritter(id) || doc["_Proto"].AsString() == "RetiredCritter") {
                continue;
            }

            CAPTURE(id);

            if (doc["_InLocation"].AsBool()) {
                CHECK_THROWS_WITH(server->LoadCritter(id, false), Catch::Matchers::ContainsSubstring("Critter belongs to a location and is loaded with it"));
                CHECK(std::ranges::any_of(writes, [&key](const RecordedWrite& write) { return write.Record == key && write.Type != DataBaseChangeType::Update; }));
            }
            else {
                CHECK_NOTHROW(server->LoadCritter(id, false));
            }
        }

        forget_world();
    }
}

FO_END_NAMESPACE
