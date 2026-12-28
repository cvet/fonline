// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "DataBase-Memory.h"
#include "DataSource.h"
#include "NodeProtocol.h"
#include "PropertiesSerializer.h"
#include "Test_ServerEngineHelpers.h"

FO_BEGIN_NAMESPACE

namespace ServerNetworkTests
{
    // Far more than anything takes here, so a test that would wait for ever fails
    constexpr timespan WAIT_LIMIT {std::chrono::seconds {60}};
    // Time alone says nothing, a machine without free memory stands still for minutes
    constexpr int32_t MIN_LOOKS {1000};

    // Returns false when the condition does not come true in time
    inline auto WaitUntil(const function<bool()>& condition, timespan limit = WAIT_LIMIT) -> bool
    {
        nanotime deadline {nanotime::now() + limit};

        for (int32_t look {1}; !condition(); look++) {
            if (look >= MIN_LOOKS && nanotime::now() >= deadline) {
                return false;
            }

            coarse_sleep(std::chrono::milliseconds {1});
        }

        return true;
    }

    // Runs all jobs at the same moment, each on a thread of its own. Returns the results in the order of the jobs
    template<typename Result>
    auto RunAtOnce(vector<function<Result()>> jobs) -> vector<Result>
    {
        std::atomic_bool is_open {};
        vector<std::future<Result>> futures {};
        vector<Result> results {};

        for (auto& job : jobs) {
            futures.emplace_back(std::async(std::launch::async, [&is_open, &job]() {
                is_open.wait(false);
                return job();
            }));
        }

        is_open = true;
        is_open.notify_all();

        for (auto& future : futures) {
            results.emplace_back(future.get());
        }

        return results;
    }

    // Runs a step as a job of the server would run it, with the lock of the whole server. Any thread may do it
    template<typename Step>
    auto RunLocked(ptr<ServerEngine> engine, Step&& step)
    {
        // Nobody ever gets the lock of a server that has failed to start
        FO_VERIFY_AND_THROW(WaitUntil([&engine]() { return engine->IsStarted() || engine->IsStartingError(); }) && engine->IsStarted(), "Test server has not started");
        // The first attempt can run out while the whole machine stands still
        FO_VERIFY_AND_THROW(engine->Lock(WAIT_LIMIT) || engine->Lock(WAIT_LIMIT), "Test server is not locked");
        auto unlock {scope_exit([engine]() mutable noexcept { safe_call([&engine]() { engine->Unlock(); }); })};

        return step();
    }

    // The same with the cover of every entity, for a step that is not about locks. A player is one of them only after its login
    template<typename Step>
    auto RunCovered(ptr<ServerEngine> engine, Step&& step, nptr<Player> guest = {})
    {
        return RunLocked(engine, [&]() {
            vector<refcount_ptr<ServerEntity>> entities {engine->EntityMngr.GetEntities()};
            vector<ptr<ServerEntity>> cover {entities.begin(), entities.end()};

            if (guest) {
                cover.emplace_back(guest);
            }

            engine->RequireCurrentSyncContext()->SyncEntities(cover);
            return step();
        });
    }

    // Every change is saved, and every claim that nobody needs any more has gone back
    inline auto WaitForRest(ptr<ServerEngine> engine) -> bool
    {
        return engine->DbStorage.WaitCommitChanges() && WaitUntil([&engine]() { return engine->Node.GetStatus().Keys.WaitingReleases == 0; });
    }

    // Runs the callback on every fire of the event until the server stops
    template<typename Event>
    void Subscribe(Event& event, Entity::EventCallback callback)
    {
        event.Subscribe(Entity::EventCallbackData {.Callback = std::move(callback), .HasExplicitResult = true});
    }

    template<typename T>
    auto GetEventValue(FuncCallData& call, size_t index) -> T&
    {
        ptr<void> value {call.ArgsData[index]};
        return *cast_from_void<T*>(value.get());
    }

    template<typename T>
    auto GetEventEntity(FuncCallData& call, size_t index) -> ptr<T>
    {
        auto entity {make_nptr(GetEventValue<Entity*>(call, index)).template dyn_cast<T>()};
        FO_VERIFY_AND_THROW(entity, "Event has another entity");
        return entity;
    }

    // An item and a bag with two more items
    inline auto CreateCritterWithItems(ptr<ServerEngine> engine) -> ptr<Critter>
    {
        hstring item_pid {engine->Hashes.to_hashed_string("TestItem")};
        auto cr {engine->CreateCritter(engine->Hashes.to_hashed_string("UnitTestRat"), false)};
        (void)engine->CrMngr.AddItemToCritter(cr, engine->ItemMngr.CreateItem(item_pid, nullptr), false);
        auto bag {engine->CrMngr.AddItemToCritter(cr, engine->ItemMngr.CreateItem(item_pid, nullptr), false)};
        (void)bag->AddItemToContainer(engine->ItemMngr.CreateItem(item_pid, nullptr), {});
        (void)bag->AddItemToContainer(engine->ItemMngr.CreateItem(item_pid, nullptr), {});
        return cr;
    }

    // Not persistent, with empty maps
    inline auto CreateTestLocation(ptr<ServerEngine> engine, size_t maps_count = 1) -> ptr<Location>
    {
        vector<hstring> map_pids {maps_count, engine->Hashes.to_hashed_string("UnitTestMap")};
        return engine->MapMngr.CreateLocation(engine->Hashes.to_hashed_string("UnitTestLocation"), map_pids);
    }

    // What a test expects to be in memory, for a caller that has the cover
    inline auto FindLocation(ptr<ServerEngine> engine, ident_t loc_id) -> refcount_ptr<Location>
    {
        return require_refcount_ptr(engine->EntityMngr.GetLocation(loc_id));
    }

    inline auto FindMap(ptr<ServerEngine> engine, ident_t map_id) -> refcount_ptr<Map>
    {
        return require_refcount_ptr(engine->EntityMngr.GetMap(map_id));
    }

    inline auto FindCritter(ptr<ServerEngine> engine, ident_t cr_id) -> refcount_ptr<Critter>
    {
        return require_refcount_ptr(engine->EntityMngr.GetCritter(cr_id));
    }

    inline auto FindPlayer(ptr<ServerEngine> engine, ident_t player_id) -> refcount_ptr<Player>
    {
        return require_refcount_ptr(engine->EntityMngr.GetPlayer(player_id));
    }

    // Without a map onto the global one
    inline void SendCritter(ptr<ServerEngine> engine, ident_t cr_id, ident_t map_id)
    {
        if (map_id) {
            engine->MapMngr.TransferToMap(FindCritter(engine, cr_id), FindMap(engine, map_id), mpos {30, 30}, mdir {}, std::nullopt);
        }
        else {
            engine->MapMngr.TransferOffMap(FindCritter(engine, cr_id), {});
        }
    }

    // In the hands of a caller that has the lock of the server
    inline auto CreateStoredLocation(ptr<ServerEngine> engine, size_t maps_count = 1) -> ident_t
    {
        auto loc {CreateTestLocation(engine, maps_count)};
        engine->EntityMngr.MakePersistent(loc, true, true);
        return loc->GetId();
    }

    // The requests as a script would make them, each in a job of its own
    inline auto TryLoadLocation(ptr<ServerEngine> engine, ident_t loc_id) -> OwnershipResult
    {
        return RunLocked(engine, [&]() {
            auto result {OwnershipResult::None};
            auto loc {engine->TryLoadLocation(loc_id, result)};
            FO_VERIFY_AND_THROW(!!loc == (result == OwnershipResult::Granted), "Answer does not fit to the location", loc_id, result);
            return result;
        });
    }

    inline auto TryLoadCritter(ptr<ServerEngine> engine, ident_t cr_id) -> OwnershipResult
    {
        return RunLocked(engine, [&]() {
            auto result {OwnershipResult::None};
            auto cr {engine->TryLoadCritter(cr_id, false, result)};
            FO_VERIFY_AND_THROW(!!cr == (result == OwnershipResult::Granted), "Answer does not fit to the critter", cr_id, result);
            return result;
        });
    }

    inline void UnloadLocation(ptr<ServerEngine> engine, ident_t loc_id)
    {
        RunCovered(engine, [&]() { engine->UnloadLocation(FindLocation(engine, loc_id)); });
    }

    inline void UnloadCritter(ptr<ServerEngine> engine, ident_t cr_id)
    {
        RunCovered(engine, [&]() { engine->UnloadCritter(FindCritter(engine, cr_id)); });
    }

    // Somebody who has connected and not logged in yet. The server keeps him until his connection ends
    inline auto ConnectPlayer(ptr<ServerEngine> engine) -> refcount_ptr<Player>
    {
        return RunLocked(engine, [&]() {
            shared_ptr<NetworkServerConnection> connection {NetworkServer::CreateDummyConnection(engine->Settings, NetworkServer::DummyConnectionState::Connected)};
            return engine->CreateNotLoggedInPlayer(std::move(connection)).hold_ref();
        });
    }

    // Returns the reason of a refusal, nothing after a login
    inline auto TryLogin(ptr<ServerEngine> engine, ptr<Player> guest, ident_t player_id) -> string
    {
        try {
            RunCovered(engine, [&]() { (void)engine->LoginPlayerToExistentRecord(guest, player_id); }, guest);
        }
        catch (const GenericException& ex) {
            return string {ex.message()};
        }

        return {};
    }

    // Can the script that has got the refusal still talk to him, and let him try again
    inline auto IsConnected(ptr<ServerEngine> engine, ptr<Player> guest) -> bool
    {
        return RunCovered(engine, [&]() { return !guest->IsDestroyed() && !guest->GetConnection()->IsHardDisconnected() && !guest->GetConnection()->IsGracefulDisconnected(); }, guest);
    }

    inline auto CreateLoggedPlayer(ptr<ServerEngine> engine) -> ident_t
    {
        return RunLocked(engine, [&]() { return ServerEngineTests::CreateLoggedPlayer(engine, "Player")->GetId(); });
    }

    // Returns when the player has left the memory of the server. His critter stays
    inline void LogoutPlayer(ptr<ServerEngine> engine, ident_t player_id)
    {
        RunCovered(engine, [&]() { FindPlayer(engine, player_id)->GetConnection()->HardDisconnect(DisconnectReason::ScriptRequest); });
        FO_VERIFY_AND_THROW(WaitUntil([&]() { return !engine->EntityMngr.GetPlayer(player_id); }), "Test player does not leave the server", player_id);
    }

    // Stands for everything that a script writes into a critter
    inline auto GetScaleFactor(ptr<ServerEngine> engine, ident_t cr_id) -> int32_t
    {
        return RunCovered(engine, [&]() { return FindCritter(engine, cr_id)->GetScaleFactor(); });
    }

    inline void SetScaleFactor(ptr<ServerEngine> engine, ident_t cr_id, int32_t value)
    {
        RunCovered(engine, [&]() { FindCritter(engine, cr_id)->SetScaleFactor(value); });
    }

    // The answer to the question of a start is yes for these locations only
    inline void ChooseLocations(ptr<ServerEngine> engine, set<ident_t> loc_ids)
    {
        Subscribe(engine->OnLocationStartupLoad, [loc_ids = std::move(loc_ids)](FuncCallData& call) {
            GetEventValue<bool>(call, 2) = loc_ids.contains(GetEventValue<ident_t>(call, 0));
            return Entity::EventResult::ContinueChain;
        });
    }

    // All entities in memory with everything that a refused step has to leave as it is
    inline auto DescribeEntities(ptr<ServerEngine> engine) -> map<ident_t, string>
    {
        return RunCovered(engine, [&]() {
            map<ident_t, string> texts {};

            for (auto& entity : engine->EntityMngr.GetEntities()) {
                auto holder {entity->GetParentRaw()};
                AnyData::Value doc {PropertiesSerializer::SaveToDocument(entity->GetProperties(), nullptr, engine->Hashes, *engine)};
                string text {strex("{} of {}, persistent {}, explicitly {}, destroying {}", entity->GetTypeName(), holder ? holder->GetId() : ident_t {}, entity->IsPersistent(), entity->IsExplicitlyPersistent(), entity->IsDestroying()).str()};

                if (auto cr {entity.dyn_cast<Critter>()}) {
                    text += strex(", for a player {}, in a location {}, transfers locked {}", cr->GetControlledByPlayer(), cr->IsStoredInLocation(), cr->IsMapTransfersLocked()).str();
                }

                texts.emplace(entity->GetId(), strex("{}: {}", text, AnyData::ValueToString(doc)).str());
            }

            return texts;
        });
    }

    // Made once for many engines: to make the files anew takes longer than the rest of a start
    using ResourceFiles = vector<pair<string, vector<uint8_t>>>;

    inline auto ReadResourceFiles(const FileSystem& resources) -> ResourceFiles
    {
        ResourceFiles files {};

        for (const FileHeader& header : resources.GetAllFiles()) {
            files.emplace_back(header.GetPath(), File::Load(header).GetData());
        }

        return files;
    }

    inline auto MakeResources(const ResourceFiles& files) -> FileSystem
    {
        auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("ServerNetworkResources")};

        for (const auto& [path, data] : files) {
            source->AddFile(path, data);
        }

        FileSystem resources {};
        resources.AddCustomSource(std::move(source));
        return resources;
    }

    inline auto GetDefaultResourceFiles() -> const ResourceFiles&
    {
        static const ResourceFiles files {ReadResourceFiles(ServerEngineTests::MakeServerTestResources())};
        return files;
    }

    // Everything that is logged while the object lives
    class LogRecorder final
    {
    public:
        explicit LogRecorder(string_view name = "server-network-test") :
            _name {name}
        {
            logging::set_callback(_name, [this](logging::type, string_view message, nptr<const stack_trace::catched_data>) {
                scoped_lock locker {_locker};

                _log.append(message).append("\n");
            });
        }

        LogRecorder(const LogRecorder&) = delete;
        LogRecorder(LogRecorder&&) noexcept = delete;
        auto operator=(const LogRecorder&) = delete;
        auto operator=(LogRecorder&&) noexcept = delete;
        ~LogRecorder() { logging::set_callback(_name, {}); }

        [[nodiscard]] auto GetText() const -> string
        {
            scoped_lock locker {_locker};

            return _log;
        }

        [[nodiscard]] auto Contains(string_view message) const -> bool { return GetText().find(message) != string::npos; }

    private:
        string _name;
        mutable mutex _locker {};
        string _log FO_TSA_GUARDED_BY(_locker) {};
    };

    // Stops the thread that logs this message for the first time, until the gate goes away. Every other thread that logs something
    // meanwhile waits with it, so the test may only do what logs nothing
    class LogGate final
    {
    public:
        explicit LogGate(string_view message) :
            _message {message}
        {
            logging::set_callback(NAME, [this](logging::type, string_view logged_message, nptr<const stack_trace::catched_data>) {
                if (logged_message.find(_message) != string_view::npos && !_isReached.exchange(true)) {
                    (void)WaitUntil([this]() -> bool { return _isOpen; });
                }
            });
        }

        LogGate(const LogGate&) = delete;
        LogGate(LogGate&&) noexcept = delete;
        auto operator=(const LogGate&) = delete;
        auto operator=(LogGate&&) noexcept = delete;

        ~LogGate()
        {
            _isOpen = true;
            logging::set_callback(NAME, {});
        }

        // Returns false when nobody logs the message in time
        [[nodiscard]] auto WaitForMessage() const -> bool
        {
            return WaitUntil([this]() -> bool { return _isReached; });
        }

    private:
        static constexpr string_view NAME {"server-network-gate"};

        string _message;
        std::atomic_bool _isReached {};
        std::atomic_bool _isOpen {};
    };

    // The first jobs of a start look for files. They wait here until the test has prepared the engine, which its own thread makes
    class StartGate final : public DataSource
    {
    public:
        explicit StartGate(shared_ptr<std::atomic_bool> is_open) :
            _isOpen {std::move(is_open)}
        {
        }

        [[nodiscard]] auto IsDiskDir() const -> bool override { return false; }
        [[nodiscard]] auto GetPackName() const -> string_view override { return "StartGate"; }
        [[nodiscard]] auto IsFileExists(string_view) const -> bool override { return false; }
        [[nodiscard]] auto GetFileInfo(string_view, size_t&, uint64_t&) const -> bool override { return false; }
        [[nodiscard]] auto OpenFile(string_view, size_t&, uint64_t&) const -> unique_del_nptr<const uint8_t> override { return nullptr; }

        [[nodiscard]] auto GetFileNames(string_view, bool, string_view) const -> vector<string> override
        {
            if (std::this_thread::get_id() != _maker) {
                _isOpen->wait(false);
            }

            return {};
        }

    private:
        shared_ptr<std::atomic_bool> _isOpen;
        std::thread::id _maker {std::this_thread::get_id()};
    };

    // Servers of one database that lives in the memory of the test. Every node has settings and a directory of its own, which
    // outlive its engine. The node without a name is a single server
    class TestNetwork final
    {
    public:
        using WriteHook = function<DataBaseMemory::WriteFate(const_span<DataBaseWrite>)>;
        using ReadHook = function<void(string_view collection, const_span<DataBaseKey> keys)>;
        using ResourcesMaker = function<FileSystem()>;
        using EnginePreparer = copyable_function<void(ptr<ServerEngine>)>;

        explicit TestNetwork(const ResourcesMaker& make_resources = {}) :
            _resources {make_resources ? ReadResourceFiles(make_resources()) : GetDefaultResourceFiles()},
            _uniqueName {strex("server_network_{}", std::chrono::steady_clock::now().time_since_epoch().count())},
            _storageName {strex("Memory {}", _uniqueName)},
            _directory {fs::path_to_string(std::filesystem::temp_directory_path() / std::format("fo_engine_{}", string_view {_uniqueName}))},
            _observerSettings {safe_alloc::make_unique<GlobalSettings>(ServerEngineTests::MakeServerTestSettings())},
            _observer {ConnectToDataBase(_observerSettings.as_ptr(), _storageName,
                {
                    {_hashes.to_hashed_string("Game"), DataBaseKeyType::IntId},
                    {_hashes.to_hashed_string("History"), DataBaseKeyType::IntId},
                    {_hashes.to_hashed_string("Players"), DataBaseKeyType::IntId},
                    {_hashes.to_hashed_string("Locations"), DataBaseKeyType::IntId},
                    {_hashes.to_hashed_string("Maps"), DataBaseKeyType::IntId},
                    {_hashes.to_hashed_string("Critters"), DataBaseKeyType::IntId},
                    {_hashes.to_hashed_string("Items"), DataBaseKeyType::IntId},
                    {_hashes.to_hashed_string("NetworkState"), DataBaseKeyType::String},
                    {_hashes.to_hashed_string("NetworkParts"), DataBaseKeyType::IntId},
                    {_hashes.to_hashed_string("NetworkRoles"), DataBaseKeyType::String},
                    {_hashes.to_hashed_string("NetworkCounters"), DataBaseKeyType::String},
                    {_hashes.to_hashed_string("NetworkNodeValues"), DataBaseKeyType::String},
                    {_hashes.to_hashed_string("NetworkRoleValues"), DataBaseKeyType::String},
                },
                {})}
        {
            // The storage asks before every change of every node, and before every reconnection with no writes
            DataBaseMemory::SetWriteHook(_uniqueName, [this](ptr<const DataBaseSettings> writer, const_span<DataBaseWrite> writes) FO_DEFERRED { return DecideWrite(writer, writes); });
            DataBaseMemory::SetReadHook(_uniqueName, [this](ptr<const DataBaseSettings> reader, string_view collection, const_span<DataBaseKey> keys) FO_DEFERRED { CallReadHook(reader, collection, keys); });
        }

        TestNetwork(const TestNetwork&) = delete;
        TestNetwork(TestNetwork&&) noexcept = delete;
        auto operator=(const TestNetwork&) = delete;
        auto operator=(TestNetwork&&) noexcept = delete;

        ~TestNetwork()
        {
            for (auto& [name, node] : _nodes) {
                node->IsStorageHeld = false;

                if (node->Engine) {
                    safe_call([&node]() { node->Engine->Shutdown(); });
                    node->Engine = nullptr;
                }
            }

            safe_call([this]() {
                DataBaseMemory::SetWriteHook(_uniqueName, {});
                DataBaseMemory::SetReadHook(_uniqueName, {});
            });

            std::error_code error {};
            std::filesystem::remove_all(fs::make_path(_directory), error);
        }

        [[nodiscard]] auto GetEngine(string_view name) -> ptr<ServerEngine>
        {
            ptr<TestNode> node {GetNode(name)};
            FO_VERIFY_AND_THROW(node->Engine, "Test node does not run", name);
            return node->Engine.as_ptr();
        }

        [[nodiscard]] auto IsRunning(string_view name) -> bool { return static_cast<bool>(GetNode(name)->Engine); }
        // For the next start of the node
        [[nodiscard]] auto GetSettings(string_view name) -> ptr<GlobalSettings> { return GetNode(name)->Settings; }
        [[nodiscard]] auto GetDirectory(string_view name) -> string { return GetNode(name)->Settings->Common.UserWritablePath; }
        [[nodiscard]] auto GetTokensPath(string_view name) -> string { return GetTokensPath(*GetNode(name)); }
        [[nodiscard]] auto GetLogPath(string_view name) -> string { return fs::make_writable_path(GetDirectory(name), GetSettings(name)->DataBase.OpLogPath); }
        [[nodiscard]] auto GetStorageName() const noexcept -> const string& { return _storageName; }
        [[nodiscard]] auto GetObserver() noexcept -> ptr<DataBase> { return &_observer; }
        [[nodiscard]] auto GetRecord(string_view collection, DataBaseKey key) const -> AnyData::Document { return _observer.Get(GetCollection(collection), key); }
        [[nodiscard]] auto GetIds(string_view collection) const -> vector<ident_t> { return _observer.GetAllIntIds(GetCollection(collection)); }

        // Every record of the world as a text, by its collection and id
        [[nodiscard]] auto GetWorldRecords() const -> map<string, string>
        {
            map<string, string> texts {};

            for (string_view collection : {"Players", "Locations", "Maps", "Critters", "Items"}) {
                for (ident_t id : GetIds(collection)) {
                    texts.emplace(strex("{} {}", collection, id).str(), AnyData::ValueToString(AnyData::Value {GetRecord(collection, id)}));
                }
            }

            return texts;
        }

        // The record of the critter says that a location brings it back, but no stored location does. After a crash at this moment
        // nobody would get it any more
        [[nodiscard]] auto IsCritterLost(ident_t cr_id) const -> bool
        {
            AnyData::Document cr_doc {GetRecord("Critters", cr_id)};
            string placement_key {IN_LOCATION_DOCUMENT_KEY};

            return cr_doc.Contains(placement_key) && cr_doc[placement_key].AsBool() && GetMapsWith(cr_id).empty();
        }

        // The owner of every part and role, only claims that count
        [[nodiscard]] auto GetOwners() const -> map<string, string>
        {
            optional<NetworkRecord> network {GetNetworkRecord()};
            map<string, string> owners {};

            if (!network) {
                return owners;
            }

            auto add_owner {[&owners, &network](string name, const AnyData::Document& doc) {
                // The record may be gone since the list was made
                if (doc.Empty()) {
                    return;
                }

                optional<NodeClaim> claim {ParseNodeClaim(doc)};
                FO_VERIFY_AND_THROW(claim, "Record of an owned part or role is broken", name);

                if (IsClaimValid(*network, *claim)) {
                    owners.emplace(std::move(name), claim->Node);
                }
            }};

            for (ident_t id : _observer.GetAllIntIds(GetCollection("NetworkParts"))) {
                add_owner(strex("{}", id).str(), _observer.Get(GetCollection("NetworkParts"), id));
            }
            for (const string& role : _observer.GetAllStringIds(GetCollection("NetworkRoles"))) {
                add_owner(role, _observer.Get(GetCollection("NetworkRoles"), role));
            }

            return owners;
        }

        // Empty when nobody owns the part
        [[nodiscard]] auto GetPartOwner(ident_t id) const -> string
        {
            AnyData::Document doc {GetRecord(PARTS_COLLECTION, id)};
            optional<NodeClaim> claim {ParseNodeClaim(doc)};
            optional<NetworkRecord> network {GetNetworkRecord()};
            return claim && network && IsClaimValid(*network, *claim) ? claim->Node : string {};
        }

        // The node knows of every claim that counts for it
        [[nodiscard]] auto HoldsWhatItOwns(string_view name) -> bool
        {
            auto engine {GetEngine(name)};

            return std::ranges::all_of(GetOwners(), [&](const auto& claim) {
                const auto& [key, owner] {claim};
                bool is_part {strvex(key).is_number()};
                return owner != name || engine->Node.IsHeld(is_part ? DataBaseKey {ident_t {strvex(key).to_int64()}} : DataBaseKey {key});
            });
        }

        [[nodiscard]] auto IsRunOpen(string_view name) const -> bool
        {
            optional<NetworkRecord> network {GetNetworkRecord()};

            if (!network) {
                return false;
            }

            auto it {network->Nodes.find(string(name))};
            return it != network->Nodes.end() && it->second.State == NodeRunState::Open;
        }

        // Compares the memory of all servers with the storage when everything is saved and given back. Returns a line for every
        // contradiction, and first the changes of parts that the writer did not own. Nobody may change a world meanwhile
        [[nodiscard]] auto FindOwnershipFaults() -> string
        {
            string faults {};
            auto is_faultless {[&]() {
                faults = CompareServers();
                return faults.empty();
            }};

            // No status tells whether a node has given back what an earlier run of it has left. After a real fault no wait helps
            if (!is_faultless() && !_isFaulty) {
                _isFaulty = !WaitUntil(is_faultless, timespan {std::chrono::seconds {5}});
            }

            scoped_lock locker {_locker};

            return strex("{}{}", _writeFaults, faults).str();
        }

        // After clean stops, whatever the servers have done before
        [[nodiscard]] auto IsNobodyLeft() const -> bool
        {
            optional<NetworkRecord> network {GetNetworkRecord()};
            return GetOwners().empty() && (!network || std::ranges::none_of(network->Nodes | std::views::values, [](const NodeRun& run) { return run.State == NodeRunState::Open; }));
        }

        // Called on the engine before the first job of each of its starts goes on, to subscribe to its events
        void SetPreparer(string_view name, EnginePreparer prepare) { GetNode(name)->Prepare = std::move(prepare); }
        // Other resources than the rest of the network has
        void SetResources(string_view name, const FileSystem& resources) { GetNode(name)->Resources = ReadResourceFiles(resources); }

        // Returns when nothing of the start is left to do. Even after it a node gives back the right to generate the world and what
        // its earlier runs have left
        auto Start(string_view name) -> ptr<ServerEngine>
        {
            string startup_error {TryStart(name)};
            INFO(startup_error);
            REQUIRE(startup_error.empty());
            REQUIRE(WaitUntil([&]() { return HoldsWhatItOwns(name); }));
            return GetEngine(name);
        }

        // Returns everything that was logged during a failed start, nothing after a good one
        auto TryStart(string_view name) -> string
        {
            LogRecorder log {strex("{}-{}", _uniqueName, name).str()};
            Launch(name);

            if (WaitForStart(name)) {
                return {};
            }

            Stop(name);

            return strex("Test node '{}' has not started\n{}", name, log.GetText()).str();
        }

        // Returns false after a failed start
        auto WaitForStart(string_view name) -> bool
        {
            ptr<ServerEngine> engine {GetEngine(name)};
            REQUIRE(WaitUntil([&engine]() { return engine->IsStarted() || engine->IsStartingError(); }));
            return engine->IsStarted();
        }

        // Does not wait for the end of the start
        auto Launch(string_view name) -> ptr<ServerEngine>
        {
            ptr<TestNode> node {GetNode(name)};
            FO_VERIFY_AND_THROW(!node->Engine, "Test node runs already", name);

            auto is_open {safe_alloc::make_shared<std::atomic_bool>()};
            FileSystem resources {MakeResources(node->Resources ? *node->Resources : _resources)};
            resources.AddCustomSource(safe_alloc::make_unique<StartGate>(is_open));

            {
                scoped_lock locker {_locker};

                node->IsAdmitted = false;
                node->IsDead = false;
                node->LastTokens.reset();
            }

            node->Engine = safe_alloc::make_refcounted<ServerEngine>(node->Settings, std::move(resources));
            auto open_gate {scope_exit([&is_open]() noexcept {
                *is_open = true;
                is_open->notify_all();
            })};

            if (node->Prepare) {
                node->Prepare(node->Engine.as_ptr());
            }

            return node->Engine.as_ptr();
        }

        auto Stop(string_view name) -> ServerSessionState
        {
            ptr<TestNode> node {GetNode(name)};
            ptr<ServerEngine> engine {GetEngine(name)};

            engine->Shutdown();

            ServerSessionState state {engine->GetSessionState()};
            node->Engine = nullptr;

            scoped_lock locker {_locker};

            // A dead process has not touched its tokens any more
            if (node->IsDead && node->LastTokens) {
                FO_VERIFY_AND_THROW(fs::write_file(GetTokensPath(*node), *node->LastTokens), "Tokens of a killed node are not restored", name);
            }

            node->WritesToLive.reset();
            return state;
        }

        // Leaves what a process leaves that ends without a word: nothing of its stop reaches the storage or its tokens
        void Kill(string_view name)
        {
            MarkDead(name);
            Stop(name);
        }

        // From now on nothing that the node does reaches the storage. The engine goes on and has to be stopped
        void MarkDead(string_view name)
        {
            ptr<TestNode> node {GetNode(name)};
            scoped_lock locker {_locker};

            Die(*node);
        }

        // The next process of this node dies at its change with this number, counted from the one after the opening of its
        // run: neither this one nor any later one reaches the storage. The engine goes on and has to be stopped
        void DieAtWrite(string_view name, int32_t number)
        {
            ptr<TestNode> node {GetNode(name)};
            scoped_lock locker {_locker};

            node->WritesToLive = number - 1;
        }

        // Tells it about the last process of the node, also after its stop
        [[nodiscard]] auto HasDied(string_view name) -> bool
        {
            ptr<TestNode> node {GetNode(name)};
            scoped_lock locker {_locker};

            return node->IsDead;
        }

        // Asked before every change of this node, by several of its threads at once. Whatever it captures has to outlive the network
        void SetWriteHook(string_view name, WriteHook hook)
        {
            ptr<TestNode> node {GetNode(name)};
            ReplaceHook(node->OnWrite, std::move(hook));
        }

        // Called before every read of records by their keys, under the same conditions
        void SetReadHook(string_view name, ReadHook hook)
        {
            ptr<TestNode> node {GetNode(name)};
            ReplaceHook(node->OnRead, std::move(hook));
        }

        // No change of this node reaches the storage until it is back. The node can't read either after the first of them
        void SetStorageAway(string_view name, bool is_away)
        {
            ptr<TestNode> node {GetNode(name)};
            scoped_lock locker {_locker};

            node->IsStorageAway = is_away;
        }

        // Every change of this node waits on its way to the storage until the end of the hold, and nobody gets an answer
        void SetStorageHeld(string_view name, bool is_held) { GetNode(name)->IsStorageHeld = is_held; }

        // The location has no record, but a map of it has one. Nobody else can ever find that map, so its changes need no claim
        void SetUnowned(ident_t loc_id)
        {
            scoped_lock locker {_locker};

            _unownedParts.emplace(loc_id);
        }

        // What the record of a part says while the node with this name has it
        [[nodiscard]] auto MakeClaim(string_view name) const -> AnyData::Document
        {
            optional<NetworkRecord> network {GetNetworkRecord()};
            FO_VERIFY_AND_THROW(network && network->Nodes.contains(string(name)), "Test node is not in the network", name);

            AnyData::Document doc {};
            doc.Assign("Node", string(name));
            doc.Assign("Run", network->Nodes.at(string(name)).Run);
            return doc;
        }

        // Changes that no server of the network has made
        void PutRecord(string_view collection, DataBaseKey key, const AnyData::Document& doc)
        {
            bool is_new {_observer.TryInsert(GetCollection(collection), key, doc)};
            FO_VERIFY_AND_THROW(is_new, "Test record exists already", collection, key);
        }

        void EraseRecord(string_view collection, DataBaseKey key)
        {
            bool is_erased {_observer.TryDelete(GetCollection(collection), key, {})};
            FO_VERIFY_AND_THROW(is_erased, "Test record does not exist", collection, key);
        }

    private:
        struct TestNode
        {
            unique_ptr<GlobalSettings> Settings;
            refcount_nptr<ServerEngine> Engine {};
            optional<ResourceFiles> Resources {};
            EnginePreparer Prepare {};
            shared_ptr<WriteHook> OnWrite {}; // Shared with those who are asking it
            shared_ptr<ReadHook> OnRead {};
            optional<int32_t> WritesToLive {};
            bool IsAdmitted {}; // The run of this process is open in the storage
            bool IsDead {};
            bool IsStorageAway {};
            std::atomic_bool IsStorageHeld {};
            optional<string> LastTokens {}; // Of a dead process
        };

        [[nodiscard]] static auto GetTokensPath(const TestNode& node) -> string
        {
            const GlobalSettings& settings {*node.Settings};
            return strex(settings.Common.UserWritablePath).combine_path(strex("Node-{}.tokens", settings.Server.NodeName).str()).str();
        }

        [[nodiscard]] auto GetCollection(string_view name) const -> hstring { return _hashes.to_hashed_string(name); }
        [[nodiscard]] auto GetNetworkRecord() const -> optional<NetworkRecord> { return ParseNetworkRecord(_observer.Get(GetCollection("NetworkState"), string(NETWORK_RECORD_KEY))); }

        auto GetNode(string_view name) -> ptr<TestNode>
        {
            scoped_lock locker {_locker};

            auto it {_nodes.find(string(name))};

            if (it == _nodes.end()) {
                auto node {safe_alloc::make_unique<TestNode>(safe_alloc::make_unique<GlobalSettings>(ServerEngineTests::MakeServerTestSettings()))};
                string directory {strex(_directory).combine_path(name.empty() ? "Single" : strex("Node{}", name).str()).str()};
                ptr<GlobalSettings> settings {node->Settings};
                settings->ApplyWritableRoot(directory);
                BakerTests::OverrideSetting(settings->Server.DbStorage, _storageName);
                BakerTests::OverrideSetting(settings->Server.NodeName, string(name));
                BakerTests::OverrideSetting(settings->Server.WorkerThreads, int32_t {2});
                BakerTests::OverrideSetting(settings->Server.WriteHealthFile, false);
                BakerTests::OverrideSetting(settings->Server.ConnectionProcessPeriodMs, int32_t {5});
                BakerTests::OverrideSetting(settings->DataBase.OpLogEnabled, true);
                BakerTests::OverrideSetting(settings->DataBase.PanicShutdownTimeout, std::numeric_limits<int32_t>::max());
                BakerTests::OverrideSetting(settings->DataBase.ReconnectRetryPeriod, int32_t {1});
                BakerTests::OverrideSetting(settings->Network.DisableInterthreadCommunication, true);
                // Nobody answers on the connection of a test, and only the test ends it
                BakerTests::OverrideSetting(settings->ServerNetwork.HandshakeTimeout, int32_t {0});
                BakerTests::OverrideSetting(settings->ServerNetwork.InactivityDisconnectTime, int32_t {0});
                BakerTests::OverrideSetting(settings->ServerNetwork.LoginTimeout, int32_t {0});
                it = _nodes.emplace(string(name), std::move(node)).first;
            }

            return it->second;
        }

        // The former hook goes away after the lock, or later with the last one who is asking it
        template<typename Hook>
        void ReplaceHook(shared_ptr<Hook>& hook, Hook new_hook)
        {
            shared_ptr<Hook> replaced_hook {};

            if (new_hook) {
                replaced_hook = safe_alloc::make_shared<Hook>(std::move(new_hook));
            }

            scoped_lock locker {_locker};

            std::swap(hook, replaced_hook);
        }

        // Every contradiction of this moment
        [[nodiscard]] auto CompareServers() -> string
        {
            string faults {};
            map<ident_t, string> places {};
            map<string, ptr<ServerEngine>> engines {};

            for (auto& node : _nodes | std::views::values) {
                if (node->Engine) {
                    engines.emplace(node->Settings->Server.NodeName, node->Engine.as_ptr());
                }
            }

            for (auto& [name, engine] : engines) {
                if (!WaitForRest(engine)) {
                    faults += strex("Node '{}' does not come to rest\n", name).str();
                }
            }

            map<string, string> owners {GetOwners()};

            for (auto& [name, engine] : engines) {
                RunCovered(engine, [&, name_ = string_view {name}, engine_ = engine]() { CompareNode(name_, engine_, owners, places, faults); });
            }

            for (const auto& [key, owner] : owners) {
                if (!engines.contains(owner) && !IsRunOpen(owner)) {
                    faults += strex("{} belongs to node '{}', whose run is closed\n", key, owner).str();
                }
            }

            return faults;
        }

        // What one server has in memory. `places` collects the entities of all of them
        void CompareNode(string_view name, ptr<ServerEngine> engine, const map<string, string>& owners, map<ident_t, string>& places, string& faults) const
        {
            NodeKeyStats keys {engine->Node.GetStatus().Keys};
            int32_t owned_parts {};
            vector<string> owned_roles {};

            for (auto& entity : engine->EntityMngr.GetEntities()) {
                CompareEntity(name, engine, entity, owners, places, faults);
            }

            for (const auto& [key, owner] : owners) {
                if (owner != name) {
                    continue;
                }
                if (!strvex(key).is_number()) {
                    owned_roles.emplace_back(key);
                    continue;
                }

                // An entity keeps its claim until it leaves the memory, also when it needs none any more
                ident_t id {strvex(key).to_int64()};
                auto entity {engine->EntityMngr.GetEntity(id)};
                owned_parts++;

                if (!entity) {
                    faults += strex("Node '{}' owns {} for nothing\n", name, id).str();
                }
                if (!engine->Node.IsHeld(DataBaseKey {id})) {
                    faults += strex("Node '{}' does not know that it owns {}\n", name, id).str();
                }
            }

            if (!name.empty() && keys.HeldParts != owned_parts) {
                faults += strex("Node '{}' holds {} parts and owns {}\n", name, keys.HeldParts, owned_parts).str();
            }
            if (!name.empty() && keys.HeldRoles != owned_roles) {
                faults += strex("Node '{}' holds the roles '{}' and owns '{}'\n", name, strex(", ").join(keys.HeldRoles), strex(", ").join(owned_roles)).str();
            }
        }

        void CompareEntity(string_view name, ptr<ServerEngine> engine, ptr<ServerEntity> entity, const map<string, string>& owners, map<ident_t, string>& places, string& faults) const
        {
            ident_t id {entity->GetId()};
            auto add_fault {[&](string_view fault) { faults += strex("Node '{}': {} {} {}\n", name, entity->GetTypeName(), id, fault).str(); }};

            if (auto [it, inserted] {places.emplace(id, name)}; !inserted) {
                add_fault(strex("is in the memory of node '{}' too", it->second));
            }
            if (!entity->IsPersistent()) {
                return;
            }

            // Written down once more on purpose: what comes back alone, and what comes back with a location
            auto cr {entity.dyn_cast<Critter>()};
            bool is_content {};

            if (cr && !cr->GetControlledByPlayer()) {
                auto cr_map {cr->GetParent<Map>()};
                is_content = cr_map && cr_map->IsPersistent() && cr_map->GetLocation() && cr_map->GetLocation()->IsPersistent();
            }

            bool is_root {entity.dyn_cast<Location>() || entity.dyn_cast<Player>() || (cr && !is_content)};
            auto owner {owners.find(strex("{}", id).str())};
            string owner_name {owner != owners.end() ? owner->second : string {}};

            if (is_root && !engine->Node.IsHeld(DataBaseKey {id})) {
                add_fault("is not held");
            }
            if (is_root ? owner_name != name : !owner_name.empty() && owner_name != name) {
                add_fault(strex("belongs to node '{}'", owner_name));
            }

            if (!cr) {
                return;
            }

            // A single server leaves an older record as it is, and the list of the map decides
            AnyData::Document cr_doc {GetRecord("Critters", id)};
            optional<bool> placement {};

            if (cr_doc.Empty()) {
                add_fault("has no record");
            }
            if (cr_doc.Contains(IN_LOCATION_DOCUMENT_KEY) && cr_doc[string {IN_LOCATION_DOCUMENT_KEY}].Type() == AnyData::ValueType::Bool) {
                placement = cr_doc[string {IN_LOCATION_DOCUMENT_KEY}].AsBool();
            }
            if (cr->IsStoredInLocation() != is_content || (placement ? *placement != is_content : !name.empty())) {
                add_fault(strex("is {} its location, but the server says {} and the record says {}", is_content ? "in" : "out of", cr->IsStoredInLocation(), placement ? strex("{}", *placement).str() : string {"nothing"}));
            }

            bool is_listed {};

            for (const auto& [map_id, loc_id] : GetMapsWith(id)) {
                if (is_content && map_id == cr->GetMapId()) {
                    is_listed = true;
                }
                // A dead node can leave an old list behind, which counts for nothing until somebody loads its location
                else if (!_hasDeaths || engine->EntityMngr.GetLocation(loc_id) || owners.contains(strex("{}", loc_id).str())) {
                    add_fault(strex("is in the list of map {}", map_id));
                }
            }

            if (is_content && !is_listed) {
                add_fault("is not in the list of its map");
            }
        }

        // The maps of stored locations whose lists have the critter, each with its location
        [[nodiscard]] auto GetMapsWith(ident_t cr_id) const -> map<ident_t, ident_t>
        {
            map<ident_t, ident_t> map_ids {};

            for (ident_t loc_id : GetIds("Locations")) {
                for (ident_t map_id : GetList("Locations", loc_id, "MapIds")) {
                    if (vec_exists(GetList("Maps", map_id, "CritterIds"), cr_id)) {
                        map_ids.emplace(map_id, loc_id);
                    }
                }
            }

            return map_ids;
        }

        [[nodiscard]] auto GetList(string_view collection, ident_t holder_id, const string& name) const -> vector<ident_t>
        {
            AnyData::Document doc {GetRecord(collection, holder_id)};
            vector<ident_t> ids {};

            if (doc.Contains(name)) {
                for (const AnyData::Value& id : doc[name].AsArray()) {
                    ids.emplace_back(id.AsInt64());
                }
            }

            return ids;
        }

        void Die(TestNode& node) FO_TSA_REQUIRES(_locker)
        {
            _hasDeaths = true;

            if (!std::exchange(node.IsDead, true)) {
                node.LastTokens = fs::read_file(GetTokensPath(node));
            }
        }

        auto DecideWrite(ptr<const DataBaseSettings> writer, const_span<DataBaseWrite> writes) -> DataBaseMemory::WriteFate
        {
            nptr<TestNode> writing_node {FindNode(writer)};

            if (!writing_node) {
                return DataBaseMemory::WriteFate::Apply;
            }

            // The test ends the hold, unless it waits itself for an answer that needs the storage
            if (!WaitUntil([&writing_node]() -> bool { return !writing_node->IsStorageHeld; })) {
                writing_node->IsStorageHeld = false;
                scoped_lock locker {_locker};

                _writeFaults += strex("Node '{}' does nothing without its storage\n", writing_node->Settings->Server.NodeName).str();
            }

            auto fate {DecideFate(writing_node, writes)};

            if (fate == DataBaseMemory::WriteFate::Apply || fate == DataBaseMemory::WriteFate::LoseAnswer) {
                CheckOwnedWrites(writing_node->Settings->Server.NodeName, writes);
            }

            return fate;
        }

        auto DecideFate(ptr<TestNode> node, const_span<DataBaseWrite> writes) -> DataBaseMemory::WriteFate
        {
            shared_ptr<WriteHook> hook {};

            {
                scoped_lock locker {_locker};

                if (node->WritesToLive && !node->IsAdmitted) {
                    node->IsAdmitted = std::ranges::any_of(writes, [&node](const DataBaseWrite& write) { return OpensRun(write, node->Settings->Server.NodeName); });
                }
                else if (node->WritesToLive && !writes.empty() && (*node->WritesToLive)-- <= 0) {
                    Die(*node);
                }

                if (node->IsDead) {
                    return DataBaseMemory::WriteFate::Vanish;
                }
                if (node->IsStorageAway) {
                    return DataBaseMemory::WriteFate::Fail;
                }

                hook = node->OnWrite;
            }

            return hook ? (*hook)(writes) : DataBaseMemory::WriteFate::Apply;
        }

        void CallReadHook(ptr<const DataBaseSettings> reader, string_view collection, const_span<DataBaseKey> keys)
        {
            nptr<TestNode> reading_node {FindNode(reader)};
            shared_ptr<ReadHook> hook {};

            if (reading_node) {
                scoped_lock locker {_locker};

                hook = reading_node->OnRead;
            }

            if (hook) {
                (*hook)(collection, keys);
            }
        }

        // Nothing for the observer
        [[nodiscard]] auto FindNode(ptr<const DataBaseSettings> db_settings) -> nptr<TestNode>
        {
            scoped_lock locker {_locker};

            for (auto& node : _nodes | std::views::values) {
                if (ptr<const DataBaseSettings> settings {node->Settings.as_ptr()}; settings == db_settings) {
                    return node.as_ptr();
                }
            }

            return nullptr;
        }

        // Directly before a batch reaches the storage. The part that a change belongs to has the writer as its owner at every
        // moment, also when a new process repeats what an old one has logged
        void CheckOwnedWrites(string_view name, const_span<DataBaseWrite> writes)
        {
            map<ident_t, string> new_owners {};
            set<ident_t> unowned_parts {};

            if (name.empty()) {
                return;
            }

            {
                scoped_lock locker {_locker};

                unowned_parts = _unownedParts;
            }

            for (const auto& write : writes) {
                // A mark comes without a document and changes nothing
                if (write.Type != DataBaseChangeType::Delete && !write.Doc) {
                    continue;
                }
                if (write.CollectionName.as_str() == PARTS_COLLECTION) {
                    bool has_owner {write.Type != DataBaseChangeType::Delete && write.Doc->Contains("Node")};
                    new_owners[std::get<ident_t>(write.RecordId)] = has_owner ? string {(*write.Doc)["Node"].AsString()} : string {};
                    continue;
                }

                vector<ident_t> part_ids {GetPartsOfWrite(write)};
                bool is_owned {part_ids.empty() || std::ranges::any_of(part_ids, [&](ident_t part_id) {
                    auto new_owner {new_owners.find(part_id)};
                    return unowned_parts.contains(part_id) || (new_owner != new_owners.end() ? new_owner->second : GetPartOwner(part_id)) == name;
                })};

                if (!is_owned) {
                    vector<string> part_names {vec_transform(part_ids, [](ident_t part_id) -> string { return strex("{}", part_id).str(); })};
                    scoped_lock locker {_locker};

                    _writeFaults += strex("Node '{}' changes {} {} without the claim of {}\n", name, write.CollectionName, write.RecordId, strex(" or ").join(part_names)).str();
                }
            }
        }

        // The claim of any of them allows the change. Nothing when the records do not tell yet where it belongs
        [[nodiscard]] auto GetPartsOfWrite(const DataBaseWrite& write) const -> vector<ident_t>
        {
            string_view collection {write.CollectionName.as_str()};
            bool is_part {collection == "Locations" || collection == "Players"};

            if (!is_part && collection != "Maps" && collection != "Critters") {
                return {};
            }

            ident_t id {std::get<ident_t>(write.RecordId)};

            if (is_part) {
                return {id};
            }

            AnyData::Document stored_doc {GetRecord(collection, id)};
            auto find_doc {[&](const string& field) -> const AnyData::Document& { return write.Type != DataBaseChangeType::Delete && write.Doc->Contains(field) ? *write.Doc : stored_doc; }};
            auto get_id {[](const AnyData::Document& doc, const string& field) { return ident_t {doc.Contains(field) ? doc[field].AsInt64() : 0}; }};

            if (collection == "Maps") {
                ident_t loc_id {get_id(find_doc("LocId"), "LocId")};
                return loc_id ? vector<ident_t> {loc_id} : vector<ident_t> {};
            }

            string placement_key {IN_LOCATION_DOCUMENT_KEY};
            const AnyData::Document& placed_doc {find_doc(placement_key)};

            if (placed_doc.Contains(placement_key) && placed_doc[placement_key].Type() == AnyData::ValueType::Bool && !placed_doc[placement_key].AsBool()) {
                return {id};
            }

            ident_t map_id {get_id(find_doc("MapId"), "MapId")};
            ident_t loc_id {map_id ? get_id(GetRecord("Maps", map_id), "LocId") : ident_t {}};
            return loc_id ? vector<ident_t> {id, loc_id} : vector<ident_t> {};
        }

        [[nodiscard]] static auto OpensRun(const DataBaseWrite& write, string_view node_name) -> bool
        {
            string state_field {strex("{}/State", node_name).str()};
            return write.CollectionName.as_str() == NETWORK_COLLECTION && write.Doc && write.Doc->Contains(state_field) && (*write.Doc)[state_field].AsString() == "Open";
        }

        ResourceFiles _resources;
        string _uniqueName;
        string _storageName;
        string _directory;
        mutable hash_storage _hashes {};
        mutable mutex _locker {};
        map<string, unique_ptr<TestNode>> _nodes {}; // Its settings are used by the hook of the storage
        std::atomic_bool _hasDeaths {};
        set<ident_t> _unownedParts FO_TSA_GUARDED_BY(_locker) {};
        string _writeFaults FO_TSA_GUARDED_BY(_locker) {};
        bool _isFaulty {}; // An earlier comparison has failed
        unique_ptr<GlobalSettings> _observerSettings;
        DataBase _observer; // Keeps the records and the hook between two engines
    };

    // Stops the first thread of a node that comes to this place on its way to the storage, until the gate opens or goes away. The
    // others go on
    class StorageGate final
    {
    public:
        StorageGate() = default;
        StorageGate(const StorageGate&) = delete;
        StorageGate(StorageGate&&) noexcept = delete;
        auto operator=(const StorageGate&) = delete;
        auto operator=(StorageGate&&) noexcept = delete;
        ~StorageGate() { Open(); }

        // Before the next read of this record
        void HoldRead(TestNetwork& network, string_view name, string_view collection, DataBaseKey key)
        {
            network.SetReadHook(name, [state = _state, held_collection = string(collection), key](string_view read_collection, const_span<DataBaseKey> keys) mutable {
                if (read_collection == held_collection && vec_exists(keys, key)) {
                    Pass(*state);
                }
            });
        }

        // Before the next batch with such a change
        void HoldWrite(TestNetwork& network, string_view name, function<bool(const DataBaseWrite&)> is_held)
        {
            network.SetWriteHook(name, [state = _state, is_held_ = std::move(is_held)](const_span<DataBaseWrite> writes) mutable {
                if (std::ranges::any_of(writes, [&is_held_](const DataBaseWrite& write) { return is_held_(write); })) {
                    Pass(*state);
                }

                return DataBaseMemory::WriteFate::Apply;
            });
        }

        // Returns false when nobody comes in time
        [[nodiscard]] auto WaitForArrival() const -> bool
        {
            return WaitUntil([this]() -> bool { return _state->IsReached; });
        }

        void Open() noexcept { _state->IsOpen = true; }

    private:
        struct State
        {
            std::atomic_bool IsReached {};
            std::atomic_bool IsOpen {};
        };

        static void Pass(State& state)
        {
            if (!state.IsReached.exchange(true)) {
                (void)WaitUntil([&state]() -> bool { return state.IsOpen; });
            }
        }

        shared_ptr<State> _state {safe_alloc::make_shared<State>()}; // The hook lives longer
    };

    // Runs the step of one node on a thread of its own and asks a question before every change that the node makes, and once more
    // when everything is stored and given back. Returns the answers in their order, equal neighbours as one
    template<typename Answer>
    auto AskDuringStep(TestNetwork& network, string_view name, const function<void()>& step, const function<Answer()>& ask) -> vector<Answer>
    {
        struct Watch
        {
            std::atomic_int32_t AskedChanges {};
            std::atomic_int32_t AllowedChanges {};
            std::atomic_bool IsOver {};
        };

        auto watch {safe_alloc::make_shared<Watch>()};
        auto engine {network.GetEngine(name)};
        vector<Answer> answers {};
        auto add_answer {[&]() {
            Answer answer {ask()};

            if (answers.empty() || answers.back() != answer) {
                answers.emplace_back(std::move(answer));
            }
        }};

        network.SetWriteHook(name, [watch](const_span<DataBaseWrite>) mutable {
            int32_t change {++watch->AskedChanges};

            while (!watch->IsOver && watch->AllowedChanges < change) {
                coarse_sleep(std::chrono::milliseconds {1});
            }

            return DataBaseMemory::WriteFate::Apply;
        });

        auto worker {std::async(std::launch::async, [&]() {
            auto end_watch {scope_exit([&watch]() noexcept { watch->IsOver = true; })};

            step();
            FO_VERIFY_AND_THROW(WaitForRest(engine), "Test node does not come to rest", name);
        })};

        // A question that throws has to wait for the end of the step, so nothing may hold it any more
        auto let_worker_go {scope_exit([&watch]() noexcept { watch->IsOver = true; })};

        while (!watch->IsOver) {
            if (watch->AllowedChanges < watch->AskedChanges) {
                add_answer();
                ++watch->AllowedChanges;
            }
            else {
                coarse_sleep(std::chrono::milliseconds {1});
            }
        }

        network.SetWriteHook(name, {});
        worker.get();
        add_answer();
        return answers;
    }

    // The same for a step that has the cover of everything, while the other node tries to load a critter. Before each try it
    // looks at the storage
    inline auto AskForCritter(TestNetwork& network, string_view name, string_view other_name, ident_t cr_id, const function<void(ptr<ServerEngine>)>& step, const function<void()>& look = {}) -> vector<OwnershipResult>
    {
        auto engine {network.GetEngine(name)};
        auto other_engine {network.GetEngine(other_name)};
        auto ask {[&]() {
            if (look) {
                look();
            }

            return TryLoadCritter(other_engine, cr_id);
        }};
        return AskDuringStep<OwnershipResult>(network, name, [&]() { RunCovered(engine, [&]() { step(engine); }); }, ask);
    }
}

FO_END_NAMESPACE
