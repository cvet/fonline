// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "DataBase-Memory.h"
#include "NodeDirectory.h"
#include "ServerNode.h"
#include "Test_BakerHelpers.h"

// Nodes of one network in one process, without an engine. Each has what a server gives to the class: a database on the
// common storage, a directory, and the calls of the start and of the stop in the order of a server

FO_BEGIN_NAMESPACE

namespace
{
    using WriteFate = DataBaseMemory::WriteFate;
    using WriteHook = function<WriteFate(const_span<DataBaseWrite>)>;
    // Gets a change as text, those of a batch joined by commas, and nothing before a reconnection
    using ChangeHook = function<WriteFate(string_view change)>;
    // Gets a record like "Parts/7" before it is read. The read fails when the hook throws
    using ReadHook = function<void(string_view record)>;

    constexpr timespan PATIENCE {std::chrono::seconds {30}}; // Ends a test that would hang, a passing one never waits so long
    constexpr std::chrono::milliseconds GLANCE {5}; // Time for a broken node to do what it must not do
    constexpr timespan LONG_TIME {std::chrono::hours {1}}; // Between two passes of the releases, so a test sees only one
    constexpr int64_t BUILD {10};
    constexpr string_view FINGERPRINT {"print"};
    constexpr ident_t PART {7};
    constexpr ident_t OTHER_PART {8};
    constexpr string_view ROLE {"Auction"};

    // Reports of a database: a change without an answer, and a request to a storage that is known to be away
    constexpr string_view NO_ANSWER {"Outcome of a conditional database change is unknown"};
    constexpr string_view NO_STORAGE {"Database backend is in failed state"};

    auto WaitUntil(const function<bool()>& condition) -> bool
    {
        nanotime deadline {nanotime::now() + PATIENCE};

        while (!condition()) {
            if (nanotime::now() >= deadline) {
                return false;
            }

            coarse_sleep(std::chrono::microseconds {100});
        }

        return true;
    }

    auto CatchError(const function<void()>& call) -> string
    {
        try {
            call();
        }
        catch (const std::exception& ex) {
            return ex.what();
        }

        return {};
    }

    auto MakeRoot(int64_t value) -> AnyData::Document
    {
        AnyData::Document doc {};
        doc.Emplace("Value", value);
        return doc;
    }

    // Like "insert Parts/7", a mark is a change of its own kind
    auto DescribeChange(const DataBaseWrite& write) -> string
    {
        string_view verb {"mark"};

        if (write.Type == DataBaseChangeType::Insert) {
            verb = "insert";
        }
        else if (write.Type == DataBaseChangeType::Delete) {
            verb = "delete";
        }
        else if (write.Doc) {
            verb = "update";
        }

        return strex("{} {}/{}", verb, write.CollectionName, write.RecordId).str();
    }

    auto DescribeRecord(const DataBaseKey& key) -> string
    {
        return strex("{}/{}", std::holds_alternative<ident_t>(key) ? "Parts" : "Roles", key).str();
    }

    // The change that claims a key, where a claim that does not count any more may have left a record
    auto DescribeClaim(const DataBaseKey& key, bool has_record) -> string
    {
        return strex("{} {}", has_record ? "update" : "insert", DescribeRecord(key)).str();
    }

    // Ends the process of a test that hangs, because nothing else ends a call that waits for ever
    class Watchdog final
    {
    public:
        Watchdog() :
            _thread {run_thread("Watchdog", [this]() FO_DEFERRED { Watch(); })}
        {
        }

        Watchdog(const Watchdog&) = delete;
        Watchdog(Watchdog&&) noexcept = delete;
        auto operator=(const Watchdog&) = delete;
        auto operator=(Watchdog&&) noexcept = delete;

        ~Watchdog()
        {
            {
                scoped_lock locker {_locker};

                _isOver = true;
            }

            _signal.notify_all();
            safe_call([this]() { _thread.join(); });
        }

    private:
        void Watch()
        {
            // The waits of the test give up earlier and say what they have waited for
            nanotime deadline {nanotime::now() + PATIENCE + PATIENCE + PATIENCE};
            unique_lock locker {_locker};

            while (!_isOver) {
                if (nanotime::now() >= deadline) {
                    fatal::report_and_exit("Test of the server node hangs");
                }

                _signal.wait_until(locker, deadline.value());
            }
        }

        mutex _locker {};
        std::condition_variable_any _signal {};
        bool _isOver FO_TSA_GUARDED_BY(_locker) {};
        thread _thread;
    };

    // Holds the changes that come to it until the test opens it. Lives longer than the nodes whose threads it holds
    class Gate final
    {
    public:
        Gate() = default;
        Gate(const Gate&) = delete;
        Gate(Gate&&) noexcept = delete;
        auto operator=(const Gate&) = delete;
        auto operator=(Gate&&) noexcept = delete;
        ~Gate() = default;

        auto Pass() -> WriteFate
        {
            nanotime deadline {nanotime::now() + PATIENCE};
            unique_lock locker {_locker};

            _arrivals++;
            _signal.notify_all();

            while (!_fate && nanotime::now() < deadline) {
                _signal.wait_until(locker, deadline.value());
            }

            return _fate.value_or(WriteFate::Apply);
        }

        // False when they have not come
        auto WaitForArrivals(int32_t count = 1) -> bool
        {
            nanotime deadline {nanotime::now() + PATIENCE};
            unique_lock locker {_locker};

            while (_arrivals < count && nanotime::now() < deadline) {
                _signal.wait_until(locker, deadline.value());
            }

            return _arrivals >= count;
        }

        // Whoever comes from now on goes through at once and meets the same fate
        void Open(WriteFate fate = WriteFate::Apply)
        {
            scoped_lock locker {_locker};

            _fate = fate;
            _signal.notify_all();
        }

    private:
        mutex _locker {};
        std::condition_variable_any _signal {};
        int32_t _arrivals FO_TSA_GUARDED_BY(_locker) {};
        optional<WriteFate> _fate FO_TSA_GUARDED_BY(_locker) {};
    };

    // A call on a thread of its own. Its answer or its exception comes back to the thread of the test
    template<typename T>
    class OtherCall final
    {
    public:
        explicit OtherCall(function<T()> call) :
            _thread {run_thread("OtherCall", [this, target = std::move(call)]() FO_DEFERRED {
                auto finish {scope_exit([this]() noexcept { _finished = true; })};
                _started = true;

                if constexpr (std::is_void_v<T>) {
                    target();
                }
                else {
                    _answer.emplace(target());
                }
            })}
        {
            // What a test does next meets the call and not the start of its thread
            ignore_unused(WaitUntil([this]() -> bool { return _started; }));
        }

        OtherCall(const OtherCall&) = delete;
        OtherCall(OtherCall&&) noexcept = delete;
        auto operator=(const OtherCall&) = delete;
        auto operator=(OtherCall&&) noexcept = delete;

        ~OtherCall()
        {
            // It uses objects that are destroyed next
            if (_thread.joinable()) {
                safe_call([this]() { _thread.join(); });
            }
        }

        [[nodiscard]] auto IsFinished() const noexcept -> bool { return _finished; }

        auto Finish() -> T
        {
            FO_VERIFY_AND_THROW(WaitUntil([this]() -> bool { return _finished; }), "Call of another thread hangs");

            _thread.join();

            if constexpr (!std::is_void_v<T>) {
                return std::move(_answer).value();
            }
        }

    private:
        using Answer = std::conditional_t<std::is_void_v<T>, std::monostate, T>;

        optional<Answer> _answer {};
        std::atomic_bool _started {};
        std::atomic_bool _finished {};
        thread _thread;
    };

    template<typename Call>
    OtherCall(Call) -> OtherCall<std::invoke_result_t<Call&>>;

    // Takes the reports of exceptions while it lives. A test that provokes none finds none
    class Reports final
    {
    public:
        Reports()
        {
            exceptions::set_callback([this](string_view message, const stack_trace::catched_data& trace, bool is_fatal) FO_DEFERRED {
                // The process ends now, so no test will ask for it
                if (is_fatal) {
                    logging::write_base(strex("{}\n", message), &trace);
                }

                Take(message);
            });
        }

        Reports(const Reports&) = delete;
        Reports(Reports&&) noexcept = delete;
        auto operator=(const Reports&) = delete;
        auto operator=(Reports&&) noexcept = delete;
        ~Reports() { exceptions::set_callback(std::move(_previous)); }

        [[nodiscard]] auto GetAll() const -> vector<string>
        {
            scoped_lock locker {_locker};

            return _messages;
        }

        [[nodiscard]] auto Count(string_view text) const -> size_t
        {
            scoped_lock locker {_locker};

            return numeric_cast<size_t>(std::ranges::count_if(_messages, [text](const string& message) { return string_view {message}.find(text) != string_view::npos; }));
        }

        // Called for every report on the thread that has made it
        void SetListener(copyable_function<void(string_view)> listener)
        {
            scoped_lock locker {_locker};

            _listener = std::move(listener);
        }

    private:
        void Take(string_view message)
        {
            copyable_function<void(string_view)> listener {};

            {
                scoped_lock locker {_locker};

                _messages.emplace_back(message);
                listener = _listener;
            }

            if (listener) {
                listener(message);
            }
        }

        exceptions::callback _previous {exceptions::get_callback()};
        mutable mutex _locker {};
        vector<string> _messages FO_TSA_GUARDED_BY(_locker) {};
        copyable_function<void(string_view)> _listener FO_TSA_GUARDED_BY(_locker) {};
    };

    // The lines of the log while it lives
    class LogLines final
    {
    public:
        LogLines()
        {
            logging::set_callback("ServerNodeTests", [this](logging::type type, string_view line, nptr<const stack_trace::catched_data>) FO_DEFERRED {
                scoped_lock locker {_locker};

                _lines.emplace_back(type, line);
            });
        }

        LogLines(const LogLines&) = delete;
        LogLines(LogLines&&) noexcept = delete;
        auto operator=(const LogLines&) = delete;
        auto operator=(LogLines&&) noexcept = delete;
        ~LogLines() { logging::set_callback("ServerNodeTests", {}); }

        [[nodiscard]] auto Count(string_view text, logging::type type = logging::type::info) const -> size_t
        {
            scoped_lock locker {_locker};

            return numeric_cast<size_t>(std::ranges::count_if(_lines, [text, type](const pair<logging::type, string>& line) { return line.first == type && string_view {line.second}.find(text) != string_view::npos; }));
        }

        [[nodiscard]] auto WaitFor(string_view text) const -> bool
        {
            return WaitUntil([this, text]() -> bool { return Count(text) != 0; });
        }

    private:
        mutable mutex _locker {};
        vector<pair<logging::type, string>> _lines FO_TSA_GUARDED_BY(_locker) {};
    };

    // What the nodes share. An observer outside of the network sees every record of the storage
    class TestStorage final
    {
    public:
        TestStorage()
        {
            static std::atomic_int32_t storage_number {};
            _name = strex("fo_server_node_{}_{}", platform::get_current_process_id_str(), ++storage_number).str();
            _dir = strex(fs::path_to_string(std::filesystem::temp_directory_path())).combine_path(_name).str();

            SetupSettings(_settings, _dir, false);
            _observer = Open(&_settings);
            _observer.StartCommitChanges();

            DataBaseMemory::SetWriteHook(_name, [this](ptr<const DataBaseSettings> writer, const_span<DataBaseWrite> writes) FO_DEFERRED -> WriteFate {
                Hooks hooks {FindHooks(writer)};
                return hooks.Write ? (*hooks.Write)(writes) : WriteFate::Apply;
            });
            DataBaseMemory::SetReadHook(_name, [this](ptr<const DataBaseSettings> reader, string_view collection_name, const_span<DataBaseKey> ids) FO_DEFERRED {
                Hooks hooks {FindHooks(reader)};

                if (hooks.Read) {
                    for (const DataBaseKey& id : ids) {
                        (*hooks.Read)(strex("{}/{}", collection_name, id));
                    }
                }
            });
        }

        TestStorage(const TestStorage&) = delete;
        TestStorage(TestStorage&&) noexcept = delete;
        auto operator=(const TestStorage&) = delete;
        auto operator=(TestStorage&&) noexcept = delete;
        ~TestStorage() { (void)fs::remove_dir_tree(_dir); }

        [[nodiscard]] auto GetCollections() const noexcept -> const NodeCollections& { return _collections; }
        [[nodiscard]] auto GetRoots() const noexcept -> hstring { return _roots; }
        [[nodiscard]] auto GetDir() const noexcept -> const string& { return _dir; }
        [[nodiscard]] auto GetObserver() noexcept -> DataBase& { return _observer; }

        [[nodiscard]] auto GetNetwork() const -> optional<NetworkRecord> { return ParseNetworkRecord(_observer.Get(_collections.Network, string(NETWORK_RECORD_KEY))); }

        [[nodiscard]] auto IsRunOpen(string_view node) const -> bool
        {
            optional<NetworkRecord> network {GetNetwork()};

            if (!network) {
                return false;
            }

            auto it {network->Nodes.find(node)};

            return it != network->Nodes.end() && it->second.State == NodeRunState::Open;
        }

        // The node whose claim counts, whatever it is doing
        [[nodiscard]] auto GetOwner(const DataBaseKey& key) const -> string
        {
            optional<NodeClaim> claim {ParseNodeClaim(GetClaim(key))};

            if (!claim) {
                return {};
            }

            optional<NetworkRecord> network {GetNetwork()};

            return network && IsClaimValid(*network, *claim) ? claim->Node : string {};
        }

        [[nodiscard]] auto HasClaim(const DataBaseKey& key) const -> bool { return !GetClaim(key).Empty(); }

        // Every claim that counts, like "A 7"
        [[nodiscard]] auto GetAllOwners() const -> vector<string>
        {
            vector<string> owners {};

            for (hstring collection : {_collections.Parts, _collections.Roles}) {
                for (const DataBaseKey& key : _observer.GetAllIds(collection)) {
                    if (string owner {GetOwner(key)}; !owner.empty()) {
                        owners.emplace_back(strex("{} {}", owner, key).str());
                    }
                }
            }

            std::ranges::sort(owners);
            return owners;
        }

        // Nothing without a root record
        [[nodiscard]] auto GetValue(ident_t part) const -> optional<int64_t>
        {
            AnyData::Document root {_observer.Get(_roots, part)};
            return root.Empty() ? optional<int64_t> {} : optional<int64_t> {root["Value"].AsInt64()};
        }

        // The network loses its record, or nobody can read it any more
        void DeleteNetwork()
        {
            _observer.Delete(_collections.Network, string(NETWORK_RECORD_KEY));
            SaveNetwork();
        }

        void BreakNetwork() { SetNetworkField("Format", NETWORK_FORMAT + 1); }
        void RepairNetwork() { SetNetworkField("Format", NETWORK_FORMAT); }

        void SetNetworkField(string_view field, int64_t value)
        {
            _observer.Update(_collections.Network, string(NETWORK_RECORD_KEY), field, value);
            SaveNetwork();
        }

        // A part that no node has created
        void AddPart(ident_t part, int64_t value) { FO_VERIFY_AND_THROW(_observer.TryInsert(_roots, part, MakeRoot(value)), "Test part exists before", part); }

        void SetupSettings(GlobalSettings& settings, string_view dir, bool has_log) const
        {
            settings.SetupDefaultSettings();
            BakerTests::OverrideSetting(settings.Common.UserWritablePath, string {dir});
            BakerTests::OverrideSetting(settings.DataBase.OpLogEnabled, has_log);
            BakerTests::OverrideSetting(settings.DataBase.ReconnectRetryPeriod, 1);
            BakerTests::OverrideSetting(settings.DataBase.PanicShutdownTimeout, std::numeric_limits<int32_t>::max());
        }

        auto Open(ptr<DataBaseSettings> settings) -> DataBase
        {
            return Open(settings,
                {
                    {_collections.Network, DataBaseKeyType::String},
                    {_collections.Parts, DataBaseKeyType::IntId},
                    {_collections.Roles, DataBaseKeyType::String},
                    {_collections.Counters, DataBaseKeyType::String},
                    {_roots, DataBaseKeyType::IntId},
                });
        }

        auto Open(ptr<DataBaseSettings> settings, const DataBaseCollectionSchemas& schemas) -> DataBase
        {
            return ConnectToDataBase(settings, strex("Memory {}", _name), schemas, [this]() FO_DEFERRED { ++_panics; });
        }

        [[nodiscard]] auto GetPanics() const noexcept -> int32_t { return _panics; }

        // Asked before every change of this writer, and without changes before a reconnection
        void SetHook(ptr<const DataBaseSettings> writer, WriteHook hook)
        {
            scoped_lock locker {_locker};

            _hooks[writer].Write = safe_alloc::make_shared<WriteHook>(std::move(hook));
        }

        void SetReadHook(ptr<const DataBaseSettings> reader, ReadHook hook)
        {
            scoped_lock locker {_locker};

            _hooks[reader].Read = hook ? safe_alloc::make_shared<ReadHook>(std::move(hook)) : nullptr;
        }

    private:
        // Shared with those who are asking them
        struct Hooks
        {
            shared_ptr<WriteHook> Write {};
            shared_ptr<ReadHook> Read {};
        };

        auto FindHooks(ptr<const DataBaseSettings> user) -> Hooks
        {
            scoped_lock locker {_locker};

            auto it {_hooks.find(user)};
            return it != _hooks.end() ? it->second : Hooks {};
        }

        void SaveNetwork() { FO_VERIFY_AND_THROW(_observer.WaitCommitChanges(), "Network record of a test is not changed"); }
        [[nodiscard]] auto GetClaim(const DataBaseKey& key) const -> AnyData::Document { return _observer.Get(std::holds_alternative<ident_t>(key) ? _collections.Parts : _collections.Roles, key); }

        hash_storage _hashes {};
        NodeCollections _collections {.Network = _hashes.to_hashed_string("Network"), .Parts = _hashes.to_hashed_string("Parts"), .Roles = _hashes.to_hashed_string("Roles"), .Counters = _hashes.to_hashed_string("Counters")};
        hstring _roots {_hashes.to_hashed_string("Roots")};
        string _name {};
        string _dir {};
        std::atomic_int32_t _panics {};
        mutex _locker {};
        unordered_map<ptr<const DataBaseSettings>, Hooks> _hooks FO_TSA_GUARDED_BY(_locker) {};
        GlobalSettings _settings {false};
        DataBase _observer {};
        Watchdog _watchdog {}; // Lives as long as the nodes
    };

    struct NodeSetup
    {
        string Directory {}; // Below that of the storage, by default the name of the node
        bool HasLog {}; // Recovery log for the changes that a failed storage has not taken
        timespan RetryPeriod {std::chrono::milliseconds {1}};
    };

    // One node: the directory and the settings, which outlive its processes, and the objects of the process that runs now
    class TestNode final
    {
    public:
        explicit TestNode(ptr<TestStorage> storage, string_view name, const NodeSetup& setup = {}) :
            _storage {storage},
            _name {name},
            _setup {setup},
            _dir {strex(storage->GetDir()).combine_path(setup.Directory.empty() ? _name : setup.Directory).str()},
            _collections {storage->GetCollections()}
        {
            FO_VERIFY_AND_THROW(fs::create_directories(_dir), "Directory of a test node can't be created", _dir);

            _storage->SetupSettings(_settings, _dir, _setup.HasLog);
            _storage->SetHook(&_settings, [this](const_span<DataBaseWrite> writes) FO_DEFERRED { return DecideWrite(writes); });
        }

        TestNode(const TestNode&) = delete;
        TestNode(TestNode&&) noexcept = delete;
        auto operator=(const TestNode&) = delete;
        auto operator=(TestNode&&) noexcept = delete;
        ~TestNode() { Kill(); }

        [[nodiscard]] auto GetTokensPath() const -> string { return strex(_dir).combine_path(strex("Node-{}.tokens", _name)).str(); }
        [[nodiscard]] auto Node() -> ServerNode& { return *_node; }
        [[nodiscard]] auto Db() noexcept -> DataBase& { return _db; }
        [[nodiscard]] auto GetSettings() noexcept -> GlobalSettings& { return _settings; }
        [[nodiscard]] auto IsRunning() const noexcept -> bool { return _node.has_value(); }
        [[nodiscard]] auto IsCutOff() const noexcept -> bool { return _isCutOff; }

        // What the storage was asked to change, a call without an answer included
        [[nodiscard]] auto GetSent() const -> vector<string>
        {
            scoped_lock locker {_locker};

            return _sent;
        }

        [[nodiscard]] auto GetWaits() const -> vector<timespan>
        {
            scoped_lock locker {_locker};

            return _waits;
        }

        [[nodiscard]] auto GetLostRuns() const -> vector<string>
        {
            scoped_lock locker {_locker};

            return _lostRuns;
        }

        auto TakeSent() -> vector<string>
        {
            scoped_lock locker {_locker};

            return std::exchange(_sent, {});
        }

        void SetHook(ChangeHook hook)
        {
            scoped_lock locker {_locker};

            _hook = hook ? safe_alloc::make_shared<ChangeHook>(std::move(hook)) : nullptr;
        }

        void SetReadHook(ReadHook hook) { _storage->SetReadHook(&_settings, std::move(hook)); }
        // Answers the waits of the start instead of a sleep
        void SetWait(function<bool(timespan)> wait) { _wait = std::move(wait); }
        // Called from inside the callback for a lost run
        void SetLostRunListener(function<void()> listener) { _lostRunListener = std::move(listener); }
        void SetCollections(const NodeCollections& collections) { _collections = collections; }

        // A new process with its objects, in the order of a server. It has not asked the storage for anything yet
        void Launch()
        {
            _isDead = false;
            _isCutOff = false;

            {
                scoped_lock locker {_locker};

                _sent.clear();
                _waits.clear();
                _lostRuns.clear();
            }

            _node.emplace(
                &_db, _collections, _name, _setup.RetryPeriod,
                [this](timespan time) FO_DEFERRED -> bool {
                    {
                        scoped_lock locker {_locker};

                        _waits.emplace_back(time);
                    }

                    return !_wait || _wait(time);
                },
                [this](string_view message) FO_DEFERRED {
                    {
                        scoped_lock locker {_locker};

                        _lostRuns.emplace_back(message);
                    }

                    if (_lostRunListener) {
                        _lostRunListener();
                    }
                });

            if (!_name.empty()) {
                _directory.emplace(_dir, _name);
            }

            _db = _storage->Open(&_settings);
        }

        auto OpenRun(int64_t build = BUILD) -> NodeStartResult
        {
            bool log_has_changes {_db.InitializeOpLogs()};
            return _node->OpenRun(&*_directory, build, FINGERPRINT, log_has_changes);
        }

        // The rest of the start
        void FinishStart()
        {
            _db.RestorePendingChanges();
            _db.StartCommitChanges();
            FO_VERIFY_AND_THROW(_db.WaitCommitChanges(), "Changes of a start have not reached the storage", _name);
            _node->ReleaseUnused();
        }

        void Start()
        {
            Launch();
            NodeStartResult result {OpenRun()};
            FO_VERIFY_AND_THROW(result.Status == NodeStartStatus::Admitted, "Test node is not admitted", _name, static_cast<int32_t>(result.Status));
            FinishStart();
        }

        // The pass of the releases that every start plans ends meanwhile, so it can't do what a later one has to do
        void StartAndSettle()
        {
            Start();
            coarse_sleep(GLANCE);
        }

        void Stop()
        {
            bool all_saved {_db.WaitCommitChanges()};
            _node->Stop(all_saved);
        }

        void Restart()
        {
            Stop();
            Close();
            Start();
        }

        // The storage keeps a claim of a run that is over, which does not count
        void LeaveClaim(const DataBaseKey& key)
        {
            FO_VERIFY_AND_THROW(Claim(key).Status == NodeClaimStatus::Owned, "Test node does not get the key", _name, key);
            Restart();
        }

        // The objects go away and do nothing else
        void Close()
        {
            _node.reset();
            _db = DataBase {};
            _directory.reset();
        }

        // Nothing of the process reaches the storage any more. Its tokens and its log stay
        void Kill()
        {
            _isDead = true;
            Close();
        }

        // The next process goes on with the run and has not finished its start
        void KillAndOpenRun()
        {
            Kill();
            Launch();
            FO_VERIFY_AND_THROW(OpenRun().Continued, "Test node does not go on after a crash", _name);
        }

        // The storage answers no change and no reconnection of this node any more
        void CutOff() noexcept { _isCutOff = true; }

        // The same, and the node has noticed it, so it does not even read
        void LoseStorage()
        {
            CutOff();
            ignore_unused(CatchError([this]() { (void)_db.TryInsert(_storage->GetRoots(), ident_t {1000}, MakeRoot(0), DataBaseChangeOrder::PastQueue); }));
        }

        void FindStorage() noexcept { _isCutOff = false; }

        auto Claim(const DataBaseKey& key) -> NodeClaimResult
        {
            if (std::holds_alternative<ident_t>(key)) {
                return _node->ClaimPart(_storage->GetRoots(), std::get<ident_t>(key));
            }

            return _node->ClaimRole(std::get<string>(key));
        }

        void Release(const DataBaseKey& key)
        {
            if (std::holds_alternative<ident_t>(key)) {
                _node->ReleasePart(std::get<ident_t>(key));
            }
            else {
                _node->ReleaseRole(std::get<string>(key));
            }
        }

        void CreatePart(ident_t part, int64_t value)
        {
            _node->RegisterPart(part);
            _db.Insert(_storage->GetRoots(), part, MakeRoot(value));
        }

        // Returns when the storage has it
        void CreateSavedPart(ident_t part, int64_t value)
        {
            CreatePart(part, value);
            FO_VERIFY_AND_THROW(_db.WaitCommitChanges(), "New part of a test has not reached the storage", part);
        }

        void WriteValue(ident_t part, int64_t value) { _db.Update(_storage->GetRoots(), part, "Value", value); }

        // Zero without a root record
        [[nodiscard]] auto ReadValue(ident_t part) const -> int64_t
        {
            AnyData::Document root {_db.Get(_storage->GetRoots(), part)};
            return root.Empty() ? 0 : root["Value"].AsInt64();
        }

        // Returns after everything that was released before has left the storage
        [[nodiscard]] auto WaitForReleases() -> bool
        {
            return WaitUntil([this]() -> bool { return _node->GetStatus().Keys.WaitingReleases == 0; });
        }

        // Returns after the node has noticed that its storage is back
        [[nodiscard]] auto WaitForStorage() -> bool
        {
            return WaitUntil([this]() -> bool { return _db.InValidState(); });
        }

        // Returns after a change that the storage has not taken is in the recovery log
        [[nodiscard]] auto WaitForLoggedChange() -> bool
        {
            return WaitUntil([this]() -> bool { return _db.GetQueueState().LoggedChanges != 0; });
        }

    private:
        auto DecideWrite(const_span<DataBaseWrite> writes) -> WriteFate
        {
            // A process that is gone does not come back to its storage. Without a log a failed queue would be a panic
            if (_isDead) {
                return writes.empty() || _setup.HasLog ? WriteFate::Fail : WriteFate::Vanish;
            }

            string change {};
            shared_ptr<ChangeHook> hook {};

            {
                scoped_lock locker {_locker};

                for (const DataBaseWrite& write : writes) {
                    _sent.emplace_back(DescribeChange(write));
                    change += change.empty() ? "" : ", ";
                    change += _sent.back();
                }

                hook = _hook;
            }

            if (_isCutOff) {
                return WriteFate::Fail;
            }

            return hook ? (*hook)(change) : WriteFate::Apply;
        }

        ptr<TestStorage> _storage;
        string _name;
        NodeSetup _setup;
        string _dir;
        NodeCollections _collections;
        GlobalSettings _settings {false};
        function<bool(timespan)> _wait {};
        function<void()> _lostRunListener {};
        std::atomic_bool _isDead {};
        std::atomic_bool _isCutOff {};
        mutable mutex _locker {};
        vector<string> _sent FO_TSA_GUARDED_BY(_locker) {};
        vector<timespan> _waits FO_TSA_GUARDED_BY(_locker) {};
        vector<string> _lostRuns FO_TSA_GUARDED_BY(_locker) {};
        shared_ptr<ChangeHook> _hook FO_TSA_GUARDED_BY(_locker) {};
        optional<NodeDirectory> _directory {};
        DataBase _db {};
        optional<ServerNode> _node {};
    };

    // Holds the changes with this text at the gate
    auto HoldChange(Gate& gate, string_view text) -> ChangeHook
    {
        return [&gate, text = string(text)](string_view change) FO_DEFERRED { return change.find(text) != string_view::npos ? gate.Pass() : WriteFate::Apply; };
    }

    // Holds the reads of this record at the gate
    auto HoldRead(Gate& gate, string_view held_record) -> ReadHook
    {
        return [&gate, held_record = string(held_record)](string_view record) FO_DEFERRED {
            if (record == held_record) {
                ignore_unused(gate.Pass());
            }
        };
    }

    // The first changes with this text meet the fate, and the storage applies all others
    auto TreatChange(string_view text, WriteFate fate, int32_t count = std::numeric_limits<int32_t>::max()) -> ChangeHook
    {
        auto left {safe_alloc::make_shared<std::atomic_int32_t>(count)};
        return [text = string(text), fate, left](string_view change) mutable FO_DEFERRED { return change.find(text) != string_view::npos && (*left)-- > 0 ? fate : WriteFate::Apply; };
    }
}

TEST_CASE("ServerNodeStartWithoutAnAnswer")
{
    enum class EarlierRun : uint8_t
    {
        NoNetwork, // This start creates the record of the network
        None,
        Closed,
        LeftOpen,
    };

    EarlierRun earlier_run {GENERATE(EarlierRun::NoNetwork, EarlierRun::None, EarlierRun::Closed, EarlierRun::LeftOpen)};
    string lost_change {GENERATE("Counters/NetworkNumbers", "Network/Network")};
    WriteFate fate {GENERATE(WriteFate::Fail, WriteFate::LoseAnswer)};
    CAPTURE(static_cast<int32_t>(earlier_run), lost_change, fate == WriteFate::LoseAnswer);

    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    TestNode other_place {&storage, "A", {.Directory = "Elsewhere"}};
    TestNode other {&storage, "B"};

    if (earlier_run != EarlierRun::NoNetwork) {
        other.Start();
    }
    if (earlier_run == EarlierRun::Closed || earlier_run == EarlierRun::LeftOpen) {
        node.Start();
        node.CreateSavedPart(PART, 5);
    }
    if (earlier_run == EarlierRun::Closed) {
        node.Stop();
    }

    node.Kill();

    // The storage gets the change or not, and the process ends without an answer
    bool is_open {earlier_run == EarlierRun::LeftOpen || (lost_change == "Network/Network" && fate == WriteFate::LoseAnswer)};
    node.Launch();
    node.SetHook(TreatChange(lost_change, fate));
    NodeStartResult result {node.OpenRun()};
    CHECK(result.Status == NodeStartStatus::Failed);
    CHECK(node.Node().GetStatus().Run == 0);
    CHECK(node.Node().ClaimPart({}, PART).Status == NodeClaimStatus::NoRun);
    CHECK(reports.Count(NO_ANSWER) == 1);
    node.TakeSent();
    node.Node().Stop(true);
    CHECK(node.TakeSent().empty());
    node.Kill();
    node.SetHook({});
    CHECK(storage.IsRunOpen("A") == is_open);
    CHECK(storage.GetOwner(PART) == (earlier_run == EarlierRun::LeftOpen ? "A" : ""));

    // The next one has to prove that this one is over
    other_place.Launch();
    CHECK(other_place.OpenRun().Status == (is_open ? NodeStartStatus::RunsElsewhere : NodeStartStatus::Admitted));
    other_place.Node().Stop(true);
    other_place.Close();

    node.Launch();
    result = node.OpenRun();
    CHECK(result.Status == NodeStartStatus::Admitted);
    CHECK(result.Continued == is_open);
    CHECK(storage.GetOwner(PART) == (earlier_run == EarlierRun::LeftOpen ? "A" : ""));

    node.FinishStart();
    CHECK(WaitUntil([&storage]() -> bool { return storage.GetOwner(PART).empty(); }));

    node.Stop();
    CHECK_FALSE(storage.IsRunOpen("A"));
}

TEST_CASE("ServerNodeSavesItsTokensBeforeItsRun")
{
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    string saved_tokens {};
    node.SetHook([&node, &saved_tokens](string_view change) {
        if (change.ends_with("Network/Network")) {
            saved_tokens = fs::read_file(node.GetTokensPath()).value_or("no file");
        }

        return WriteFate::Apply;
    });

    SECTION("The file has the token of the run")
    {
        node.Launch();
        REQUIRE(node.OpenRun().Status == NodeStartStatus::Admitted);
        optional<NetworkRecord> network {storage.GetNetwork()};
        REQUIRE(network);
        string token {network->Nodes.at("A").Token};
        CHECK(saved_tokens == token + "\n");

        // The next start keeps it until its own run is open, and a clean stop leaves nothing to prove
        node.Kill();
        node.Launch();
        REQUIRE(node.OpenRun().Status == NodeStartStatus::Admitted);
        network = storage.GetNetwork();
        REQUIRE(network);
        string next_token {network->Nodes.at("A").Token};
        CHECK(next_token != token);
        CHECK(saved_tokens == token + "\n" + next_token + "\n");

        node.FinishStart();
        node.Stop();
        CHECK(fs::read_file(node.GetTokensPath()) == optional<string> {""});
        CHECK(reports.GetAll().empty());
    }

    SECTION("Without the file there is no run")
    {
        node.Launch();
        REQUIRE(fs::create_directories(strex(node.GetTokensPath()).combine_path("Obstacle").str()));
        CHECK(node.OpenRun().Status == NodeStartStatus::Failed);
        CHECK(node.GetSent() == vector<string> {"insert Counters/NetworkNumbers"});
        CHECK_FALSE(storage.GetNetwork());
        CHECK(reports.Count("Token file of the node can't be saved") == 1);
    }
}

TEST_CASE("ServerNodeOpensItsRunOnce")
{
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    node.Start();
    node.CreateSavedPart(PART, 5);
    node.TakeSent();

    // The run goes on, and its tokens stay in the first directory
    NodeDirectory other_directory {strex(storage.GetDir()).combine_path("Other").str(), "A"};
    CHECK_THROWS_AS(node.Node().OpenRun(&other_directory, BUILD, FINGERPRINT, false), VerificationException);
    CHECK(node.TakeSent().empty());
    CHECK(node.Node().GetStatus().Run == 1);
    CHECK(node.Node().IsHeld(PART));
    node.Stop();
    CHECK_FALSE(storage.IsRunOpen("A"));
    CHECK(fs::read_file(node.GetTokensPath()) == optional<string> {""});
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodesOpenTheirRunsAtTheSameTime")
{
    enum class Rival : uint8_t
    {
        OtherNode,
        OtherBuild,
        SameName, // A second process of this node in another directory
    };

    Rival rival {GENERATE(Rival::OtherNode, Rival::OtherBuild, Rival::SameName)};
    bool has_network {GENERATE(false, true)};
    CAPTURE(static_cast<int32_t>(rival), has_network);

    Gate gate {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    TestNode other {&storage, rival == Rival::SameName ? "A" : "B", {.Directory = "Other"}};
    storage.AddPart(PART, 5);

    if (has_network) {
        node.Start();
        node.Stop();
        node.Close();
    }

    // This node may open its run, and the other one is faster
    node.Launch();
    node.SetHook(HoldChange(gate, "Network/Network"));
    OtherCall start {[&node, rival]() { return node.OpenRun(rival == Rival::OtherBuild ? BUILD + 1 : BUILD); }};
    REQUIRE(gate.WaitForArrivals());
    other.Start();
    gate.Open();
    NodeStartResult result {start.Finish()};
    ServerNodeStatus other_status {other.Node().GetStatus()};

    if (rival == Rival::OtherNode) {
        CHECK(result.Status == NodeStartStatus::Admitted);
        CHECK(result.Run > other_status.Run);
        CHECK(result.NetworkId == other_status.NetworkId);
        CHECK(storage.IsRunOpen("A"));
    }
    else {
        CHECK(result.Status == (rival == Rival::OtherBuild ? NodeStartStatus::OtherBuild : NodeStartStatus::RunsElsewhere));
        CHECK(node.Claim(PART).Status == NodeClaimStatus::NoRun);
    }

    // The run of the other node is still its own
    CHECK(other.Claim(PART).Status == NodeClaimStatus::Owned);
    CHECK(other.GetLostRuns().empty());
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeKeepsTheChangesOfOthers")
{
    // Another node opens its run between the look at the network record and the change of it
    Gate gate {};
    LogLines log {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    TestNode other {&storage, "B"};
    node.Start();
    node.CreateSavedPart(PART, 5);

    SECTION("It closes its run")
    {
        node.SetHook(HoldChange(gate, "update Network/Network"));
        OtherCall stop {[&node]() { node.Stop(); }};
        REQUIRE(gate.WaitForArrivals());
        other.Start();
        gate.Open();
        stop.Finish();
        CHECK(log.Count("Node A closed run 1") == 1);
        CHECK_FALSE(storage.IsRunOpen("A"));
    }

    SECTION("It gives back the claims of the run before a crash")
    {
        node.KillAndOpenRun();
        node.SetHook(HoldChange(gate, "update Network/Network"));
        node.FinishStart();
        REQUIRE(gate.WaitForArrivals());
        other.Start();
        gate.Open();
        CHECK(log.WaitFor("Node A gave back what it has not loaded again"));
        CHECK(storage.IsRunOpen("A"));
    }

    SECTION("It closes its ended run for another build")
    {
        TestNode third {&storage, "C"};
        third.Start();
        node.Kill();
        node.Launch();
        node.SetHook(HoldChange(gate, "update Network/Network"));
        OtherCall start {[&node]() { return node.OpenRun(BUILD + 1); }};
        REQUIRE(gate.WaitForArrivals());
        other.Start();
        gate.Open();
        NodeStartResult result {start.Finish()};
        CHECK(result.Status == NodeStartStatus::OtherBuild);
        CHECK(result.OpenNodes == vector<string> {"B", "C"});
        CHECK_FALSE(storage.IsRunOpen("A"));
    }

    // Both changes are there
    CHECK(storage.GetOwner(PART).empty());
    CHECK(other.Claim(PART).Status == NodeClaimStatus::Owned);
    CHECK(node.GetLostRuns().empty());
    CHECK(other.GetLostRuns().empty());
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeGoesOnWithoutTheLastNumber")
{
    // A counter from an older copy of the database is behind the record of the network
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    node.Start();
    node.Restart();
    node.Kill();
    int64_t last_number {storage.GetNetwork().value().Version};
    REQUIRE(last_number > 2);
    REQUIRE(storage.GetObserver().TryDelete(storage.GetCollections().Counters, string(NETWORK_NUMBERS_KEY), {}));

    node.Launch();
    NodeStartResult result {node.OpenRun()};
    CHECK(result.Status == NodeStartStatus::Admitted);
    CHECK(result.Run == last_number + 1);
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeWaitsForOldWrites")
{
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};

    // Without tokens there is no earlier process
    node.Start();
    CHECK(node.GetWaits().empty());
    node.Kill();
    node.Launch();

    SECTION("The wait comes before the first request")
    {
        // It may take long, so the status is there meanwhile
        optional<size_t> requests {};
        optional<int64_t> run {};
        node.SetWait([&node, &requests, &run](timespan) -> bool {
            requests = node.Db().GetDbRequestsTotal();
            run = node.Node().GetStatus().Run;
            return true;
        });
        CHECK(node.OpenRun().Status == NodeStartStatus::Admitted);
        CHECK(run == optional<int64_t> {0});
        CHECK(node.GetWaits() == vector<timespan> {node.Db().GetOldWritesTime()});
        CHECK(requests == optional<size_t> {0});
        CHECK(reports.GetAll().empty());
    }

    SECTION("The server has to stop meanwhile")
    {
        node.SetWait([](timespan) -> bool { return false; });
        CHECK(node.OpenRun().Status == NodeStartStatus::Failed);
        CHECK(node.GetWaits().size() == 1);
        CHECK(node.Db().GetDbRequestsTotal() == 0);
        CHECK(node.Node().GetStatus().Run == 0);
        CHECK(storage.IsRunOpen("A"));
        CHECK(reports.GetAll().empty());
    }

    SECTION("The wait fails")
    {
        node.SetWait([](timespan) -> bool { throw GenericException("No clock"); });
        CHECK(node.OpenRun().Status == NodeStartStatus::Failed);
        CHECK(node.Db().GetDbRequestsTotal() == 0);
        CHECK(reports.Count("No clock") == 1);
    }

    node.Kill();
    node.SetWait({});
    node.Start();
    CHECK(node.GetWaits().size() == 1);
}

#if FO_DATABASE_MONGO
TEST_CASE("ServerNodeWaitsAsLongAsTheStorageNeeds")
{
    nptr<const char> uri {std::getenv("FO_TEST_MONGO_URI")};

    if (!uri || !string_view {uri.get()}.starts_with("mongodb://127.0.0.1:")) {
        SKIP("Only MongoDB ends old writes later, and the test has no address of a local one");
    }

    LogLines log {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    node.Start();
    node.Kill();
    node.Launch();

    // Without collections nothing is created, and the start does not come to its first request
    node.Db() = ConnectToDataBase(&node.GetSettings(), strex("Mongo {} fo_server_node_{}", uri.get(), platform::get_current_process_id_str()), {}, {});
    node.SetWait([](timespan) -> bool { return false; });
    timespan expected_wait {node.Db().GetOldWritesTime()};
    REQUIRE(expected_wait > timespan::zero);
    CHECK(node.OpenRun().Status == NodeStartStatus::Failed);
    CHECK(node.GetWaits() == vector<timespan> {expected_wait});
    CHECK(log.Count(strex("Node A waits {} for the last writes of its earlier process", expected_wait)) == 1);
}
#endif

TEST_CASE("ServerNodeKeepsAnEndedRunWithALog")
{
    LogLines log {};
    TestStorage storage {};
    TestNode node {&storage, "A", {.HasLog = GENERATE(false, true)}};
    TestNode other {&storage, "B"};
    other.Start();
    node.Start();
    int64_t run {node.Node().GetStatus().Run};
    node.CreateSavedPart(PART, 5);

    // The next change stays in the log, if there is one
    bool has_log {node.GetSettings().DataBase.OpLogEnabled};

    if (has_log) {
        node.LoseStorage();
        node.WriteValue(PART, 6);
        REQUIRE(node.WaitForLoggedChange());
    }

    node.Kill();

    // The other node keeps the network at the old build
    node.Launch();
    NodeStartResult result {node.OpenRun(BUILD + 1)};
    CHECK(result.Status == NodeStartStatus::OtherBuild);
    CHECK(result.EarlierRun == run);
    CHECK(result.OpenNodes == vector<string> {"B"});
    CHECK(storage.IsRunOpen("A") == has_log);
    CHECK(storage.GetOwner(PART) == (has_log ? "A" : ""));
    CHECK(log.Count(strex("Node A closed its ended run {} for another build", run)) == (has_log ? 0 : 1));
    CHECK(log.Count(strex("Node A leaves its ended run {} open for the changes in its recovery log", run), logging::type::error) == (has_log ? 1 : 0));
}

TEST_CASE("ServerNodeLeavesTheRunOpen")
{
    LogLines log {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    TestNode other {&storage, "B"};
    DataBaseKey role {string(ROLE)};
    node.Start();
    other.Start();
    node.CreatePart(PART, 5);
    REQUIRE(node.Claim(role).Status == NodeClaimStatus::Owned);
    REQUIRE(node.Db().WaitCommitChanges());
    int64_t run {node.Node().GetStatus().Run};
    node.TakeSent();
    size_t requests {node.Db().GetDbRequestsTotal()};

    SECTION("When something is not saved")
    {
        node.Node().Stop(false);

        // Whatever a second call says about the changes
        node.Node().Stop(true);
        CHECK(node.Db().GetDbRequestsTotal() == requests);
        CHECK(node.TakeSent().empty());
        CHECK_FALSE(node.Node().IsHeld(PART));
        CHECK_FALSE(node.Node().IsHeld(role));
        CHECK(node.Claim(PART).Status == NodeClaimStatus::NoRun);
        CHECK(node.Claim(OTHER_PART).Status == NodeClaimStatus::NoRun);
        CHECK(storage.IsRunOpen("A"));
        CHECK(log.Count(strex("Node A leaves run {} open, its next start goes on from here", run), logging::type::error) == 1);
        CHECK(log.Count("closed run") == 0);
        node.Close();
        CHECK(other.Claim(PART).Owner == "A");
        CHECK(other.Claim(role).Owner == "A");

        // The next start goes on and gives back what it does not claim
        node.Launch();
        NodeStartResult result {node.OpenRun()};
        CHECK(result.Status == NodeStartStatus::Admitted);
        CHECK(result.Continued);
        CHECK(result.EarlierRun == run);
        CHECK(node.Claim(PART).Status == NodeClaimStatus::Owned);
        CHECK(other.Claim(role).Owner == "A");
        node.FinishStart();
        CHECK(WaitUntil([&]() -> bool { return other.Claim(role).Status == NodeClaimStatus::Owned; }));
        CHECK(other.Claim(PART).Owner == "A");
    }

    SECTION("Not when everything is saved")
    {
        node.Node().Stop(true);
        CHECK(node.TakeSent() == vector<string> {"update Counters/NetworkNumbers", "update Network/Network"});
        CHECK_FALSE(node.Node().IsHeld(PART));
        CHECK(node.Claim(PART).Status == NodeClaimStatus::NoRun);
        CHECK_FALSE(storage.IsRunOpen("A"));
        CHECK(storage.GetAllOwners().empty());

        requests = node.Db().GetDbRequestsTotal();
        node.Node().Stop(true);
        node.Node().Stop(false);
        CHECK(node.Db().GetDbRequestsTotal() == requests);
        CHECK(log.Count(strex("Node A closed run {}", run)) == 1);
        CHECK(log.Count("leaves run", logging::type::error) == 0);

        CHECK(other.Claim(PART).Status == NodeClaimStatus::Owned);
        CHECK(other.ReadValue(PART) == 5);
        CHECK(other.Claim(role).Status == NodeClaimStatus::Owned);

        node.Close();
        node.Launch();
        CHECK_FALSE(node.OpenRun().Continued);
    }

    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeStopWithoutAnAnswer")
{
    string lost_change {GENERATE("Counters/NetworkNumbers", "Network/Network")};
    WriteFate fate {GENERATE(WriteFate::Fail, WriteFate::LoseAnswer)};
    CAPTURE(lost_change, fate == WriteFate::LoseAnswer);

    LogLines log {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    node.Start();
    node.CreatePart(PART, 5);
    node.SetHook(TreatChange(lost_change, fate));
    node.Stop();
    CHECK(node.Claim(PART).Status == NodeClaimStatus::NoRun);
    CHECK(node.GetLostRuns().empty());

    // The node can't know what the storage has, and it says the worse
    bool is_open {lost_change != "Network/Network" || fate == WriteFate::Fail};
    CHECK(storage.IsRunOpen("A") == is_open);
    CHECK(storage.GetOwner(PART) == (is_open ? "A" : ""));
    CHECK(log.Count("Node A leaves run 1 open", logging::type::error) == 1);
    CHECK(log.Count("closed run") == 0);
    CHECK(reports.Count(NO_ANSWER) == 1);
    node.Close();
    node.SetHook({});

    node.Launch();
    NodeStartResult result {node.OpenRun()};
    CHECK(result.Status == NodeStartStatus::Admitted);
    CHECK(result.Continued == is_open);
}

TEST_CASE("ServerNodeStopsAlthoughItsTokensStay")
{
    // The run is closed before the file is emptied, so an old token does no harm
    LogLines log {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    node.Start();
    REQUIRE(fs::remove_file(node.GetTokensPath()));
    REQUIRE(fs::create_directories(strex(node.GetTokensPath()).combine_path("Obstacle").str()));
    node.Stop();
    CHECK_FALSE(storage.IsRunOpen("A"));
    CHECK(log.Count("Node A closed run 1") == 1);
    CHECK(reports.Count("Token file of the node can't be saved") == 1);
}

TEST_CASE("ServerNodeStopsWithABrokenNetwork")
{
    LogLines log {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    node.Start();
    node.CreateSavedPart(PART, 5);
    node.TakeSent();
    storage.BreakNetwork();
    node.Stop();
    CHECK(node.TakeSent().empty());
    CHECK(node.GetLostRuns().empty());
    CHECK(log.Count("Node A leaves run 1 open", logging::type::error) == 1);
    node.Close();

    // Nobody has taken anything from the node meanwhile
    storage.RepairNetwork();
    node.Launch();
    CHECK(node.OpenRun().Continued);
    CHECK(storage.GetOwner(PART) == "A");
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeStopsWithoutARun")
{
    LogLines log {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A", {.HasLog = true}};
    size_t failures {};

    SECTION("Before the start")
    {
        node.Launch();
    }

    SECTION("After a refused start")
    {
        NodeStartStatus refusal {GENERATE(NodeStartStatus::RunsElsewhere, NodeStartStatus::OlderBuild, NodeStartStatus::ForeignLog, NodeStartStatus::BrokenRecord)};
        CAPTURE(static_cast<int32_t>(refusal));
        node.Start();
        node.CreateSavedPart(PART, 5);

        if (refusal == NodeStartStatus::ForeignLog) {
            node.LoseStorage();
            node.WriteValue(PART, 6);
            REQUIRE(node.WaitForLoggedChange());
        }

        node.Kill();

        if (refusal == NodeStartStatus::RunsElsewhere) {
            REQUIRE(fs::remove_file(node.GetTokensPath()));
        }
        else if (refusal == NodeStartStatus::ForeignLog) {
            storage.DeleteNetwork();
        }
        else if (refusal == NodeStartStatus::BrokenRecord) {
            storage.BreakNetwork();
        }

        failures = reports.GetAll().size();
        node.Launch();
        NodeStartResult result {node.OpenRun(refusal == NodeStartStatus::OlderBuild ? BUILD - 1 : BUILD)};
        CHECK(result.Status == refusal);
        CHECK(result.EarlierRun == (refusal == NodeStartStatus::RunsElsewhere || refusal == NodeStartStatus::OlderBuild ? 1 : 0));
        CHECK(node.Db().GetWriterNumber() == 0);
    }

    ServerNodeStatus status {node.Node().GetStatus()};
    CHECK(status.NetworkId.empty());
    CHECK(status.Run == 0);
    CHECK(status.Build == 0);
    CHECK(status.Fingerprint.empty());
    CHECK(node.Claim(PART).Status == NodeClaimStatus::NoRun);

    size_t requests {node.Db().GetDbRequestsTotal()};
    node.Node().Stop(true);
    CHECK(node.GetSent().empty());
    CHECK(node.Db().GetDbRequestsTotal() == requests);
    CHECK(node.GetLostRuns().empty());
    CHECK(log.Count("closed") == 0);
    CHECK(log.Count("leaves", logging::type::error) == 0);
    CHECK(reports.GetAll().size() == failures);
}

namespace
{
    // How a run ends while its process goes on
    enum class RunEnd : uint8_t
    {
        NoNetwork, // The network loses its record
        NextProcess, // Another process shows a copy of the tokens and goes on with the run
        NextBuild, // The build of that process is not the one of the network, so it closes the run
    };

    void TakeRunAway(TestStorage& storage, TestNode& node, TestNode& next, RunEnd end)
    {
        if (end == RunEnd::NoNetwork) {
            storage.DeleteNetwork();
            return;
        }

        optional<string> tokens {fs::read_file(node.GetTokensPath())};
        FO_VERIFY_AND_THROW(tokens && fs::write_file(next.GetTokensPath(), *tokens), "Tokens of a test node can't be copied");

        if (end == RunEnd::NextProcess) {
            next.Launch();
            FO_VERIFY_AND_THROW(next.OpenRun().Continued, "Copy of the tokens does not take the run");
            return;
        }

        // The open run of one more node keeps the network at the old build
        TestNode other {&storage, "Other"};
        other.Start();
        next.Launch();
        FO_VERIFY_AND_THROW(next.OpenRun(BUILD + 1).EarlierRunClosed, "Copy of the tokens does not close the run");
    }
}

TEST_CASE("ServerNodeRunIsLost")
{
    LogLines log {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    TestNode next {&storage, "A", {.Directory = "Copy"}};
    DataBaseKey role {string(ROLE)};
    RunEnd end {GENERATE(RunEnd::NoNetwork, RunEnd::NextProcess, RunEnd::NextBuild)};
    CAPTURE(static_cast<int32_t>(end));

    // The object answers from inside the callback, so nobody holds its lock meanwhile
    int32_t inner_calls {};
    bool inner_held {true};
    vector<NodeClaimStatus> inner_claims {};
    string inner_owner {};
    node.SetLostRunListener([&]() {
        inner_calls++;
        inner_held = node.Node().IsHeld(OTHER_PART) || node.Node().GetStatus().Keys.HeldParts != 0;
        inner_claims = {node.Claim(OTHER_PART).Status, node.Claim(role).Status};
        inner_owner = node.Node().GetOwner(OTHER_PART);
        node.Release(OTHER_PART);
        node.Node().ReleaseUnused();
    });

    node.Start();
    node.CreateSavedPart(OTHER_PART, 1);
    storage.AddPart(PART, 5);
    TakeRunAway(storage, node, next, end);
    CHECK(node.GetLostRuns().empty());

    SECTION("A claim finds it")
    {
        DataBaseKey key {GENERATE_COPY(DataBaseKey {PART}, role)};
        OtherCall claim {[&node, &key]() { return node.Claim(key); }};
        CHECK(claim.Finish().Status == NodeClaimStatus::RunLost);
    }

    SECTION("The stop finds it")
    {
        node.TakeSent();
        OtherCall stop {[&node]() { node.Stop(); }};
        stop.Finish();
        CHECK(node.TakeSent().empty());
    }

    CHECK(inner_calls == 1);
    CHECK_FALSE(inner_held);
    CHECK(inner_claims == vector<NodeClaimStatus> {NodeClaimStatus::NoRun, NodeClaimStatus::NoRun});
    CHECK(inner_owner == (end == RunEnd::NextProcess ? "A" : ""));
    REQUIRE(node.GetLostRuns().size() == 1);
    CHECK(node.GetLostRuns().front() == "Run 1 of node A is over, the network record does not name this process any more");

    // Whoever comes later has no run
    CHECK(node.Claim(PART).Status == NodeClaimStatus::NoRun);
    CHECK(node.Claim(role).Status == NodeClaimStatus::NoRun);
    CHECK_FALSE(node.Node().IsHeld(OTHER_PART));
    CHECK(node.Node().GetStatus().Run == 1);
    node.Release(OTHER_PART);
    node.Node().Stop(true);
    CHECK(node.GetLostRuns().size() == 1);
    CHECK(log.Count("closed run") == 0);
    CHECK(log.Count("leaves run", logging::type::error) == 0);
    CHECK(storage.IsRunOpen("A") == (end == RunEnd::NextProcess));
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeRunIsLostDuringTheReleases")
{
    LogLines log {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    TestNode next {&storage, "A", {.Directory = "Copy"}};
    RunEnd end {GENERATE(RunEnd::NoNetwork, RunEnd::NextProcess, RunEnd::NextBuild)};
    CAPTURE(static_cast<int32_t>(end));

    node.Start();
    node.CreateSavedPart(PART, 1);
    node.KillAndOpenRun();
    TakeRunAway(storage, node, next, end);

    // The service finds it while it gives back the claims of the run before the crash
    std::atomic_int32_t inner_calls {};
    node.SetLostRunListener([&]() {
        inner_calls += node.Claim(PART).Status == NodeClaimStatus::NoRun ? 1 : 0;
        node.Node().ReleaseUnused();
    });
    node.FinishStart();
    CHECK(WaitUntil([&]() -> bool { return inner_calls != 0; }));
    CHECK(node.Claim(PART).Status == NodeClaimStatus::NoRun);
    node.Node().Stop(true);
    CHECK(inner_calls == 1);
    REQUIRE(node.GetLostRuns().size() == 1);
    CHECK(node.GetLostRuns().front() == "Run 2 of node A is over, the network record does not name this process any more");
    CHECK(storage.GetOwner(PART) == (end == RunEnd::NextProcess ? "A" : ""));

    // The record of the network is not the reason
    CHECK(log.Count("give back", logging::type::error) == 0);
    CHECK(log.Count("gave back") == 0);
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeSparesTheNextProcess")
{
    // The last change of a process that is over comes after the next one has gone on with its run
    Gate gate {};
    LogLines log {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    TestNode next {&storage, "A", {.Directory = "Copy"}};
    TestNode other {&storage, "B"};
    storage.AddPart(OTHER_PART, 6);
    other.Start();
    node.Start();
    node.CreateSavedPart(PART, 5);

    SECTION("It gives back a part")
    {
        node.SetHook(HoldChange(gate, "delete Parts/7"));
        node.Release(PART);
        REQUIRE(gate.WaitForArrivals());
        TakeRunAway(storage, node, next, RunEnd::NextProcess);
        REQUIRE(next.Claim(PART).Status == NodeClaimStatus::Owned);
        gate.Open();
        REQUIRE(node.WaitForReleases());
    }

    SECTION("It closes its run")
    {
        node.SetHook(HoldChange(gate, "update Network/Network"));
        OtherCall stop {[&node]() { node.Node().Stop(true); }};
        REQUIRE(gate.WaitForArrivals());
        TakeRunAway(storage, node, next, RunEnd::NextProcess);
        REQUIRE(next.Claim(PART).Status == NodeClaimStatus::Owned);
        gate.Open();
        stop.Finish();
        CHECK(node.GetLostRuns().size() == 1);
    }

    SECTION("It claims a part")
    {
        node.SetHook(HoldChange(gate, "insert Parts/8"));
        OtherCall claim {[&node]() { return node.Claim(OTHER_PART); }};
        REQUIRE(gate.WaitForArrivals());
        TakeRunAway(storage, node, next, RunEnd::NextProcess);
        REQUIRE(next.Claim(PART).Status == NodeClaimStatus::Owned);
        next.FinishStart();
        REQUIRE(log.WaitFor("Node A gave back what it has not loaded again"));
        gate.Open();
        CHECK(claim.Finish().Status == NodeClaimStatus::RunLost);
        CHECK(other.Claim(OTHER_PART).Status == NodeClaimStatus::Owned);
    }

    SECTION("It claims a part of the next one")
    {
        TakeRunAway(storage, node, next, RunEnd::NextProcess);
        REQUIRE(next.Claim(PART).Status == NodeClaimStatus::Owned);
        REQUIRE(next.Claim(OTHER_PART).Status == NodeClaimStatus::Owned);
        next.FinishStart();
        REQUIRE(log.WaitFor("Node A gave back what it has not loaded again"));
        CHECK(node.Claim(OTHER_PART).Status == NodeClaimStatus::RunLost);
        CHECK(other.Claim(OTHER_PART).Owner == "A");
    }

    CHECK(next.Node().IsHeld(PART));
    CHECK(other.Claim(PART).Owner == "A");
    CHECK(next.GetLostRuns().empty());
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeNamesShareADirectory")
{
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A", {.Directory = "Common"}};
    TestNode other {&storage, "B", {.Directory = "Common"}};
    node.Start();
    int64_t run {node.Node().GetStatus().Run};
    node.CreateSavedPart(PART, 5);

    // One process at a time
    CHECK(CatchError([&]() { other.Launch(); }).find("NodeDirectoryException") != string::npos);
    other.Kill();
    node.Kill();

    other.Start();
    CHECK(other.GetWaits().empty());
    CHECK(other.Claim(PART).Owner == "A");
    other.Stop();
    other.Close();

    node.Launch();
    NodeStartResult result {node.OpenRun()};
    CHECK(result.Status == NodeStartStatus::Admitted);
    CHECK(result.Continued);
    CHECK(result.EarlierRun == run);
    CHECK(node.Claim(PART).Status == NodeClaimStatus::Owned);
    CHECK(node.ReadValue(PART) == 5);
    node.FinishStart();
    node.Stop();
    CHECK(storage.GetAllOwners().empty());
    CHECK(reports.GetAll().empty());
}

TEST_CASE("SingleServerNodeMakesNoRequests")
{
    LogLines log {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, ""};
    storage.AddPart(PART, 5);
    node.Launch();
    node.Db().StartCommitChanges();
    size_t requests {node.Db().GetDbRequestsTotal()};
    CHECK_FALSE(node.Node().IsNetwork());
    NodeDirectory directory {strex(storage.GetDir()).combine_path("Other").str(), "A"};
    CHECK_THROWS_AS(node.Node().OpenRun(&directory, BUILD, FINGERPRINT, false), VerificationException);
    node.Node().ReleaseUnused();

    for (const DataBaseKey& key : {DataBaseKey {PART}, DataBaseKey {string(ROLE)}}) {
        CHECK_FALSE(node.Node().IsHeld(key));
        CHECK(node.Node().GetOwner(key).empty());
        CHECK(node.Claim(key).Status == NodeClaimStatus::Owned);
        CHECK(node.Claim(key).Status == NodeClaimStatus::AlreadyHeld);
        CHECK(node.Node().IsHeld(key));
        CHECK(node.Node().GetOwner(key).empty());
        node.Release(key);
        node.Release(key);
        CHECK_FALSE(node.Node().IsHeld(key));
        CHECK(node.Claim(key).Status == NodeClaimStatus::Owned);
    }

    // Even for a part that does not exist
    CHECK(node.Claim(OTHER_PART).Status == NodeClaimStatus::Owned);
    node.Release(OTHER_PART);
    node.Node().RegisterPart(OTHER_PART);
    node.Node().RegisterPart(OTHER_PART);

    ServerNodeStatus status {node.Node().GetStatus()};
    CHECK(status.Name.empty());
    CHECK(status.NetworkId.empty());
    CHECK(status.Run == 0);
    CHECK(status.Keys.HeldParts == 2);
    CHECK(status.Keys.HeldRoles == vector<string> {string(ROLE)});
    CHECK(status.Keys.WaitingReleases == 0);

    node.Node().Stop(GENERATE(false, true));
    node.Node().Stop(true);
    CHECK_FALSE(node.Node().IsHeld(PART));
    CHECK(node.Claim(PART).Status == NodeClaimStatus::NoRun);
    CHECK(node.Db().GetDbRequestsTotal() == requests);
    CHECK(node.GetSent().empty());
    CHECK(node.GetWaits().empty());
    CHECK(node.GetLostRuns().empty());
    CHECK(log.Count("Node ") == 0);
    CHECK(log.Count("Node ", logging::type::error) == 0);
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeClaimsOnlyWhatExists")
{
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    TestNode other {&storage, "B"};
    node.Start();
    node.TakeSent();

    SECTION("An id without a record")
    {
        CHECK(node.Claim(PART).Status == NodeClaimStatus::NotFound);
        CHECK(node.TakeSent().empty());
        CHECK_FALSE(node.Node().IsHeld(PART));
        CHECK(node.Node().GetStatus().Keys.WaitingReleases == 0);
        CHECK_FALSE(storage.HasClaim(PART));

        // A new part gets this id later, and nothing is in its way
        node.CreateSavedPart(PART, 5);
        CHECK(node.TakeSent() == vector<string> {"insert Parts/7", "insert Roots/7"});
        CHECK(storage.GetOwner(PART) == "A");
    }

    SECTION("Without a collection nobody looks for the record")
    {
        CHECK(node.Node().ClaimPart({}, PART).Status == NodeClaimStatus::Owned);
        CHECK(node.TakeSent() == vector<string> {"insert Parts/7"});
        CHECK(node.Node().IsHeld(PART));
        CHECK(storage.GetOwner(PART) == "A");
    }

    SECTION("A part with a record")
    {
        storage.AddPart(PART, 5);
        CHECK(node.Claim(PART).Status == NodeClaimStatus::Owned);
        CHECK(node.TakeSent() == vector<string> {"insert Parts/7"});
        CHECK(node.ReadValue(PART) == 5);
        CHECK(storage.GetOwner(PART) == "A");
    }

    SECTION("A role needs no record")
    {
        DataBaseKey role {string(ROLE)};
        CHECK(node.Claim(role).Status == NodeClaimStatus::Owned);
        CHECK(node.TakeSent() == vector<string> {"insert Roles/Auction"});
        CHECK(storage.GetOwner(role) == "A");
    }

    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeClaimsAPartWhoseRecordIsGone")
{
    // The caller has to expect that, so it reads the record after the claim
    Gate gate {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    TestNode other {&storage, "B"};
    node.Start();
    other.Start();

    SECTION("Under the claim of a run that is over")
    {
        // Its own run before a crash, or that of another node
        TestNode& earlier {GENERATE(false, true) ? node : other};
        REQUIRE(earlier.Node().ClaimPart({}, PART).Status == NodeClaimStatus::Owned);
        earlier.Kill();
        earlier.Start();
        REQUIRE(WaitUntil([&storage]() -> bool { return storage.GetOwner(PART).empty(); }));
        REQUIRE(storage.HasClaim(PART));
        node.TakeSent();
        CHECK(node.Node().ClaimPart(GENERATE_REF(hstring {}, storage.GetRoots()), PART).Status == NodeClaimStatus::Owned);
        CHECK(node.TakeSent() == vector<string> {"update Parts/7"});
    }

    SECTION("Its owner destroys it between the look for the record and the claim")
    {
        storage.AddPart(PART, 5);
        node.SetHook(HoldChange(gate, "insert Parts/7"));
        OtherCall claim {[&node]() { return node.Claim(PART); }};
        REQUIRE(gate.WaitForArrivals());
        REQUIRE(other.Claim(PART).Status == NodeClaimStatus::Owned);
        other.Db().Delete(storage.GetRoots(), PART);
        other.Release(PART);
        REQUIRE(other.WaitForReleases());
        gate.Open();
        CHECK(claim.Finish().Status == NodeClaimStatus::Owned);
    }

    CHECK(node.ReadValue(PART) == 0);
    CHECK(storage.GetOwner(PART) == "A");
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeRefusesImpossibleKeys")
{
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    storage.AddPart(PART, 5);
    node.Start();
    size_t requests {node.Db().GetDbRequestsTotal()};
    CHECK_THROWS_AS(node.Claim(ident_t {}), VerificationException);
    CHECK_THROWS_AS(node.Claim(string {}), VerificationException);
    CHECK_THROWS_AS(node.Claim(string {"\xFF"}), VerificationException);
    CHECK_THROWS_AS(node.Node().RegisterPart(ident_t {}), VerificationException);
    CHECK(node.Db().GetDbRequestsTotal() == requests);
    CHECK(node.Claim(PART).Status == NodeClaimStatus::Owned);
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeClaimWithoutAnAnswer")
{
    DataBaseKey key {GENERATE(DataBaseKey {PART}, DataBaseKey {string(ROLE)})};
    bool has_void_claim {GENERATE(false, true)};
    size_t lost_request {GENERATE(range(size_t {0}, size_t {4}))};
    WriteFate fate {GENERATE(WriteFate::Fail, WriteFate::LoseAnswer)};

    // Everything that a claim asks the storage for. Before it writes, it looks whether the claim that is there counts, or
    // whether the part exists
    string claim_change {DescribeClaim(key, has_void_claim)};
    vector<string> requests {strex("read {}", DescribeRecord(key)).str()};

    if (has_void_claim) {
        requests.emplace_back("read Network/Network");
    }
    else if (std::holds_alternative<ident_t>(key)) {
        requests.emplace_back("read Roots/7");
    }

    size_t claim_request {requests.size()};
    requests.emplace_back(claim_change);
    requests.emplace_back("read Network/Network");

    // A free role needs one request less, and a read has nothing that could arrive without an answer
    if (lost_request >= requests.size() || (lost_request != claim_request && fate == WriteFate::LoseAnswer)) {
        return;
    }

    CAPTURE(requests, lost_request, fate == WriteFate::LoseAnswer);

    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    TestNode other {&storage, "B"};
    storage.AddPart(PART, 5);
    other.Start();

    if (has_void_claim) {
        other.LeaveClaim(key);
    }

    node.StartAndSettle();

    // From the lost request on the storage is away, so the release of the claim waits
    vector<string> sent {};
    node.SetReadHook([&sent, lost_request](string_view record) {
        sent.emplace_back(strex("read {}", record).str());

        if (sent.size() > lost_request) {
            throw GenericException("Read of a test fails");
        }
    });
    node.SetHook([&sent, &claim_change, lost_request, fate](string_view change) {
        if (change != claim_change) {
            return WriteFate::Fail;
        }

        sent.emplace_back(change);
        return sent.size() > lost_request ? fate : WriteFate::Apply;
    });
    CHECK(node.Claim(key).Status == NodeClaimStatus::Failed);
    requests.resize(lost_request + 1);
    CHECK(sent == requests);
    CHECK_FALSE(node.Node().IsHeld(key));
    CHECK(node.Node().GetStatus().Keys.WaitingReleases == 1);
    CHECK(node.GetLostRuns().empty());
    CHECK_FALSE(reports.GetAll().empty());

    // The storage may have a claim that nobody has got, and it goes away
    bool is_claimed {lost_request > claim_request || (lost_request == claim_request && fate == WriteFate::LoseAnswer)};
    CHECK(storage.GetOwner(key) == (is_claimed ? "A" : ""));
    node.SetReadHook({});
    node.SetHook({});
    REQUIRE(node.WaitForReleases());
    CHECK(storage.GetOwner(key).empty());
    CHECK((has_void_claim || !storage.HasClaim(key)));
    CHECK(other.Claim(key).Status == NodeClaimStatus::Owned);
    CHECK(node.Claim(key).Owner == "B");
}

TEST_CASE("ServerNodeLeavesBrokenRecordsAlone")
{
    // Nobody can tell whose key it is, so the node says so and changes nothing
    DataBaseKey key {GENERATE(DataBaseKey {PART}, DataBaseKey {string(ROLE)})};
    bool is_network_broken {GENERATE(false, true)};
    CAPTURE(strex("{}", key).str(), is_network_broken);

    LogLines log {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    TestNode other {&storage, "B"};
    storage.AddPart(PART, 5);
    node.Start();
    other.Start();

    if (is_network_broken) {
        REQUIRE(other.Claim(key).Status == NodeClaimStatus::Owned);
        storage.BreakNetwork();
    }
    else {
        hstring collection {std::holds_alternative<ident_t>(key) ? storage.GetCollections().Parts : storage.GetCollections().Roles};
        REQUIRE(storage.GetObserver().TryInsert(collection, key, MakeRoot(1)));
    }

    node.TakeSent();
    CHECK_THROWS_AS(node.Node().GetOwner(key), ServerNodeException);
    CHECK(node.Claim(key).Status == NodeClaimStatus::BrokenRecord);
    CHECK(node.TakeSent().empty());
    CHECK_FALSE(node.Node().IsHeld(key));
    CHECK(node.Node().GetStatus().Keys.WaitingReleases == 0);
    CHECK(log.Count("Node A can't tell who owns", logging::type::error) == 1);
    CHECK(node.GetLostRuns().empty());
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeGivesBackAClaimOfABrokenNetwork")
{
    LogLines log {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    storage.AddPart(PART, 5);
    node.StartAndSettle();
    node.TakeSent();

    // The record breaks between the claim and the look at the own run
    node.SetHook([&storage](string_view change) {
        if (change == "insert Parts/7") {
            storage.BreakNetwork();
        }

        return WriteFate::Apply;
    });
    CHECK(node.Claim(PART).Status == NodeClaimStatus::BrokenRecord);
    CHECK(log.Count("Node A can't tell who owns Parts 7", logging::type::error) == 1);
    CHECK_FALSE(node.Node().IsHeld(PART));
    REQUIRE(node.WaitForReleases());
    CHECK(node.TakeSent() == vector<string> {"insert Parts/7", "delete Parts/7"});
    CHECK_FALSE(storage.HasClaim(PART));
    CHECK(node.GetLostRuns().empty());
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeDoesNotWaitForTheQueue")
{
    constexpr ident_t NEW_PART {9};
    Gate gate {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    DataBaseKey role {string(ROLE)};
    storage.AddPart(PART, 5);
    node.Start();
    node.SetHook(HoldChange(gate, "insert Parts/8"));
    node.CreatePart(OTHER_PART, 6);
    REQUIRE(gate.WaitForArrivals());

    // Neither a claim nor a new part, but the record of the new part has its place in the queue
    CHECK(node.Claim(PART).Status == NodeClaimStatus::Owned);
    CHECK(node.Claim(role).Status == NodeClaimStatus::Owned);
    node.Node().RegisterPart(NEW_PART);
    CHECK(node.Node().IsHeld(NEW_PART));
    CHECK(storage.GetAllOwners() == vector<string> {"A 7", "A Auction"});
    gate.Open();
    REQUIRE(node.Db().WaitCommitChanges());
    CHECK(storage.GetAllOwners() == vector<string> {"A 7", "A 8", "A 9", "A Auction"});
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeClaimsAgainAfterAFailure")
{
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    DataBaseKey role {string(ROLE)};
    storage.AddPart(PART, 5);

    // Nothing is given back until the start is over, so the second claim meets the first one
    node.Launch();
    REQUIRE(node.OpenRun().Status == NodeStartStatus::Admitted);
    node.Db().StartCommitChanges();
    node.SetHook(TreatChange("insert Parts/7", WriteFate::LoseAnswer));
    CHECK(node.Claim(PART).Status == NodeClaimStatus::Failed);
    REQUIRE(node.WaitForStorage());
    node.TakeSent();

    SECTION("The run goes on")
    {
        CHECK(node.Claim(PART).Status == NodeClaimStatus::Owned);
        CHECK(node.TakeSent().empty());

        // What is released later goes away, this part stays
        node.Node().ReleaseUnused();
        REQUIRE(node.Claim(role).Status == NodeClaimStatus::Owned);
        node.Release(role);
        REQUIRE(node.WaitForReleases());
        CHECK(node.TakeSent() == vector<string> {"insert Roles/Auction", "delete Roles/Auction"});
        CHECK(node.Node().IsHeld(PART));
        CHECK(storage.GetOwner(PART) == "A");
    }

    SECTION("The run is lost meanwhile")
    {
        storage.DeleteNetwork();
        CHECK(node.Claim(PART).Status == NodeClaimStatus::RunLost);
        CHECK_FALSE(node.Node().IsHeld(PART));
    }
}

TEST_CASE("ServerNodeRepeatsARelease")
{
    constexpr size_t FAILURES {3};
    constexpr std::chrono::milliseconds RETRY_PERIOD {20};
    DataBaseKey key {GENERATE(DataBaseKey {PART}, DataBaseKey {string(ROLE)})};
    WriteFate fate {GENERATE(WriteFate::Fail, WriteFate::LoseAnswer)};
    CAPTURE(strex("{}", key).str(), fate == WriteFate::LoseAnswer);

    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A", {.RetryPeriod = RETRY_PERIOD}};
    TestNode other {&storage, "B"};
    storage.AddPart(PART, 5);
    node.Start();
    other.Start();
    REQUIRE(node.Claim(key).Status == NodeClaimStatus::Owned);

    node.SetHook(TreatChange("delete", fate, numeric_cast<int32_t>(FAILURES)));
    node.TakeSent();
    nanotime release_time {nanotime::now()};
    node.Release(key);
    CHECK_FALSE(node.Node().IsHeld(key));
    REQUIRE(node.WaitForReleases());
    CHECK(node.TakeSent().size() == FAILURES + 1);
    CHECK(nanotime::now() - release_time >= timespan {RETRY_PERIOD * FAILURES});
    CHECK(reports.Count(NO_ANSWER) == FAILURES);
    CHECK_FALSE(storage.HasClaim(key));
    CHECK(other.Claim(key).Status == NodeClaimStatus::Owned);
}

TEST_CASE("ServerNodeRepeatedReleaseSparesTheNextOwner")
{
    DataBaseKey key {GENERATE(DataBaseKey {PART}, DataBaseKey {string(ROLE)})};
    CAPTURE(strex("{}", key).str());

    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    TestNode other {&storage, "B"};
    storage.AddPart(PART, 5);
    node.Start();
    other.Start();
    REQUIRE(node.Claim(key).Status == NodeClaimStatus::Owned);

    // The claim is gone, but its owner does not know it until the storage is back
    node.SetHook([&node](string_view change) {
        if (change.starts_with("delete")) {
            node.CutOff();
            return WriteFate::LoseAnswer;
        }

        return WriteFate::Apply;
    });
    node.Release(key);
    REQUIRE(WaitUntil([&]() -> bool { return other.Claim(key).Status != NodeClaimStatus::OtherOwner; }));
    CHECK(other.Node().IsHeld(key));
    CHECK(node.Node().GetStatus().Keys.WaitingReleases == 1);
    node.SetHook({});
    node.FindStorage();
    REQUIRE(node.WaitForReleases());
    CHECK(storage.GetOwner(key) == "B");
}

TEST_CASE("ServerNodeReleasesOnlyWhatItHolds")
{
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    TestNode other {&storage, "B"};
    DataBaseKey key {GENERATE(DataBaseKey {PART}, DataBaseKey {string(ROLE)})};
    CAPTURE(strex("{}", key).str());
    storage.AddPart(PART, 5);
    node.Start();
    other.Start();
    node.TakeSent();
    size_t requests {node.Db().GetDbRequestsTotal()};

    // Never claimed, and then owned by somebody else
    node.Release(key);
    REQUIRE(other.Claim(key).Status == NodeClaimStatus::Owned);
    node.Release(key);
    CHECK(node.Node().GetStatus().Keys.WaitingReleases == 0);
    CHECK(node.Db().GetDbRequestsTotal() == requests);
    CHECK(node.TakeSent().empty());
    CHECK(storage.GetOwner(key) == "B");

    // Released before
    other.Release(key);
    other.Release(key);
    REQUIRE(other.WaitForReleases());
    other.Release(key);
    CHECK(other.Node().GetStatus().Keys.WaitingReleases == 0);
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeTakesAPartBack")
{
    DataBaseKey key {GENERATE(DataBaseKey {PART}, DataBaseKey {string(ROLE)})};
    DataBaseKey other_key {string("Weather")};
    bool by_registration {std::holds_alternative<ident_t>(key) && GENERATE(false, true)};
    CAPTURE(strex("{}", key).str(), by_registration);

    Gate gate {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    storage.AddPart(PART, 5);
    node.Launch();
    REQUIRE(node.OpenRun().Status == NodeStartStatus::Admitted);
    REQUIRE(node.Claim(key).Status == NodeClaimStatus::Owned);

    // The releases wait for the queue first, and it does not move
    node.SetHook(HoldChange(gate, "insert Roots/8"));
    node.Db().StartCommitChanges();
    node.Db().Insert(storage.GetRoots(), OTHER_PART, MakeRoot(1));
    REQUIRE(gate.WaitForArrivals());
    node.Node().ReleaseUnused();
    node.Release(key);
    coarse_sleep(GLANCE);
    CHECK_FALSE(node.Node().IsHeld(key));
    CHECK(node.Node().GetStatus().Keys.WaitingReleases == 1);
    size_t requests {node.Db().GetDbRequestsTotal()};

    if (by_registration) {
        node.Node().RegisterPart(PART);
    }
    else {
        CHECK(node.Claim(key).Status == NodeClaimStatus::Owned);
        CHECK(node.Claim(key).Status == NodeClaimStatus::AlreadyHeld);
    }

    CHECK(node.Node().IsHeld(key));
    CHECK(node.Node().GetStatus().Keys.WaitingReleases == 0);
    CHECK(node.Db().GetDbRequestsTotal() == requests);
    node.TakeSent();
    gate.Open();

    // What is released later goes away, and this key stays
    REQUIRE(node.Claim(other_key).Status == NodeClaimStatus::Owned);
    node.Release(other_key);
    REQUIRE(node.WaitForReleases());
    CHECK(node.TakeSent() == vector<string> {"insert Roles/Weather", "delete Roles/Weather"});
    CHECK(node.Node().IsHeld(key));
    CHECK(storage.GetOwner(key) == "A");
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodePassesOverAKeyInUse")
{
    // The releases know both keys, and they are at the first one when somebody wants the second one again
    DataBaseKey first_key {string("Weather")};
    DataBaseKey key {GENERATE(DataBaseKey {PART}, DataBaseKey {string(ROLE)})};
    CAPTURE(strex("{}", key).str());

    Gate gate {};
    Gate read_gate {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    storage.AddPart(PART, 5);
    node.Launch();
    REQUIRE(node.OpenRun().Status == NodeStartStatus::Admitted);
    node.Db().StartCommitChanges();
    REQUIRE(node.Claim(first_key).Status == NodeClaimStatus::Owned);
    node.Release(first_key);

    SECTION("The node takes it back")
    {
        REQUIRE(node.Claim(key).Status == NodeClaimStatus::Owned);
        node.Release(key);
        node.SetHook(HoldChange(gate, "delete Roles/Weather"));
        node.Node().ReleaseUnused();
        REQUIRE(gate.WaitForArrivals());
        CHECK(node.Claim(key).Status == NodeClaimStatus::Owned);
        gate.Open();
    }

    SECTION("The node claims it once more after a failure")
    {
        node.SetHook(TreatChange(DescribeClaim(key, false), WriteFate::LoseAnswer));
        REQUIRE(node.Claim(key).Status == NodeClaimStatus::Failed);
        REQUIRE(node.WaitForStorage());
        node.SetHook(HoldChange(gate, "delete Roles/Weather"));
        node.Node().ReleaseUnused();
        REQUIRE(gate.WaitForArrivals());
        node.SetReadHook(HoldRead(read_gate, "Network/Network"));
        OtherCall claim {[&node, &key]() { return node.Claim(key); }};
        REQUIRE(read_gate.WaitForArrivals());
        gate.Open();
        REQUIRE(node.WaitForReleases());
        coarse_sleep(GLANCE);
        read_gate.Open();
        CHECK(claim.Finish().Status == NodeClaimStatus::Owned);
    }

    // The next pass proves that this one is over
    REQUIRE(node.Claim(first_key).Status == NodeClaimStatus::Owned);
    node.Release(first_key);
    REQUIRE(node.WaitForReleases());
    CHECK(std::ranges::count(node.TakeSent(), strex("delete {}", DescribeRecord(key)).str()) == 0);
    CHECK(node.Node().IsHeld(key));
    CHECK(storage.GetOwner(key) == "A");
}

TEST_CASE("ServerNodeHasOneHolderInside")
{
    DataBaseKey key {GENERATE(DataBaseKey {PART}, DataBaseKey {string(ROLE)})};
    DataBaseKey other_key {string("Weather")};
    CAPTURE(strex("{}", key).str());

    Gate gate {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    TestNode other {&storage, "B"};
    storage.AddPart(PART, 5);
    node.Start();
    other.Start();

    // The claim makes a record, or it takes one with a claim that does not count any more
    bool has_void_claim {GENERATE(false, true)};
    CAPTURE(has_void_claim);

    if (has_void_claim) {
        other.LeaveClaim(key);
    }

    string claim_change {DescribeClaim(key, has_void_claim)};
    node.TakeSent();
    node.SetHook(HoldChange(gate, claim_change));
    auto claim {[&node, &key]() { return node.Claim(key); }};
    OtherCall first {claim};
    REQUIRE(gate.WaitForArrivals());
    OtherCall second {claim};
    OtherCall third {claim};
    coarse_sleep(GLANCE);

    // The end of any claim wakes them up
    REQUIRE(node.Claim(other_key).Status == NodeClaimStatus::Owned);
    coarse_sleep(GLANCE);
    CHECK_FALSE(second.IsFinished());
    CHECK_FALSE(third.IsFinished());

    // Those who only look do not wait
    CHECK_FALSE(node.Node().IsHeld(key));
    CHECK(node.Node().GetStatus().Keys.WaitingReleases == 0);
    CHECK(node.Node().GetOwner(key).empty());
    node.Release(key);

    SECTION("The claim succeeds")
    {
        gate.Open();
        CHECK(first.Finish().Status == NodeClaimStatus::Owned);
        CHECK(second.Finish().Status == NodeClaimStatus::AlreadyHeld);
        CHECK(third.Finish().Status == NodeClaimStatus::AlreadyHeld);
        CHECK(node.TakeSent() == vector<string> {claim_change, "insert Roles/Weather"});
        CHECK(storage.GetOwner(key) == "A");
        CHECK(reports.GetAll().empty());
    }

    SECTION("Another node is faster")
    {
        REQUIRE(other.Claim(key).Status == NodeClaimStatus::Owned);
        gate.Open();
        CHECK(first.Finish().Owner == "B");
        CHECK(second.Finish().Owner == "B");
        CHECK(third.Finish().Owner == "B");
        CHECK(reports.GetAll().empty());
    }

    SECTION("The storage gives no answer")
    {
        node.CutOff();
        gate.Open(WriteFate::LoseAnswer);
        CHECK(first.Finish().Status == NodeClaimStatus::Failed);
        CHECK(second.Finish().Status == NodeClaimStatus::Failed);
        CHECK(third.Finish().Status == NodeClaimStatus::Failed);
        CHECK(storage.GetOwner(key) == "A");
        node.FindStorage();
        REQUIRE(node.WaitForReleases());
        CHECK(other.Claim(key).Status == NodeClaimStatus::Owned);
    }

    SECTION("The server stops")
    {
        node.Node().Stop(true);
        gate.Open();
        CHECK(first.Finish().Status == NodeClaimStatus::NoRun);
        CHECK(second.Finish().Status == NodeClaimStatus::NoRun);
        CHECK(third.Finish().Status == NodeClaimStatus::NoRun);

        // The claim that has come too late belongs to a run that is over
        CHECK(storage.HasClaim(key));
        CHECK(storage.GetOwner(key).empty());
        CHECK(node.GetLostRuns().empty());
        CHECK(reports.GetAll().empty());
    }

    SECTION("The run is lost")
    {
        storage.DeleteNetwork();
        gate.Open();
        CHECK(first.Finish().Status == NodeClaimStatus::RunLost);
        CHECK(second.Finish().Status == NodeClaimStatus::NoRun);
        CHECK(third.Finish().Status == NodeClaimStatus::NoRun);
        CHECK(node.GetLostRuns().size() == 1);
        CHECK(reports.GetAll().empty());
    }
}

TEST_CASE("ServerNodeReportsALostRunOnce")
{
    Gate gate {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    storage.AddPart(PART, 5);
    storage.AddPart(OTHER_PART, 6);
    node.Start();
    node.SetHook(HoldChange(gate, "insert"));

    // Both claims are written, and both look at the network record afterwards
    OtherCall first {[&node]() { return node.Claim(PART); }};
    OtherCall second {[&node]() { return node.Claim(OTHER_PART); }};
    REQUIRE(gate.WaitForArrivals(2));
    storage.DeleteNetwork();
    gate.Open();
    CHECK(first.Finish().Status == NodeClaimStatus::RunLost);
    CHECK(second.Finish().Status == NodeClaimStatus::RunLost);
    node.Node().Stop(true);
    CHECK(node.GetLostRuns().size() == 1);
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeRegistersANewPart")
{
    Gate gate {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    node.Start();
    node.TakeSent();

    SECTION("Directly before its first record")
    {
        node.CreatePart(PART, 5);
        CHECK(node.Node().IsHeld(PART));
        CHECK(node.Claim(PART).Status == NodeClaimStatus::AlreadyHeld);
        REQUIRE(node.Db().WaitCommitChanges());
        CHECK(node.TakeSent() == vector<string> {"insert Parts/7", "insert Roots/7"});
        CHECK(storage.GetOwner(PART) == "A");
    }

    SECTION("A part that is held stays as it is")
    {
        storage.AddPart(PART, 5);
        REQUIRE(node.Claim(PART).Status == NodeClaimStatus::Owned);
        node.Node().RegisterPart(OTHER_PART);
        REQUIRE(node.Db().WaitCommitChanges());
        node.TakeSent();
        node.Node().RegisterPart(PART);
        node.Node().RegisterPart(OTHER_PART);
        REQUIRE(node.Db().WaitCommitChanges());
        CHECK(node.TakeSent().empty());
        CHECK(node.Node().IsHeld(PART));
        CHECK(node.Node().IsHeld(OTHER_PART));
    }

    SECTION("Another thread claims the part")
    {
        storage.AddPart(PART, 5);
        node.SetHook(HoldChange(gate, "insert Parts/7"));
        OtherCall claim {[&node]() { return node.Claim(PART); }};
        REQUIRE(gate.WaitForArrivals());
        OtherCall registration {[&node]() { node.Node().RegisterPart(PART); }};
        coarse_sleep(GLANCE);
        CHECK_FALSE(registration.IsFinished());
        gate.Open();
        CHECK(claim.Finish().Status == NodeClaimStatus::Owned);
        registration.Finish();
        REQUIRE(node.Db().WaitCommitChanges());
        CHECK(node.TakeSent() == vector<string> {"insert Parts/7"});
        CHECK(node.Node().IsHeld(PART));
    }

    SECTION("The claim that the id had before is on its way back")
    {
        node.CreatePart(PART, 5);
        node.SetHook(HoldChange(gate, "delete Parts/7"));
        node.Db().Delete(storage.GetRoots(), PART);
        node.Release(PART);
        REQUIRE(gate.WaitForArrivals());

        OtherCall registration {[&node]() { node.CreatePart(PART, 6); }};
        coarse_sleep(GLANCE);

        // The end of any claim wakes it up
        REQUIRE(node.Claim(string(ROLE)).Status == NodeClaimStatus::Owned);
        coarse_sleep(GLANCE);
        CHECK_FALSE(registration.IsFinished());
        CHECK_FALSE(node.Node().IsHeld(PART));
        gate.Open();
        registration.Finish();
        CHECK(node.Node().IsHeld(PART));
        REQUIRE(node.Db().WaitCommitChanges());
        CHECK(node.TakeSent() == vector<string> {"insert Parts/7", "insert Roots/7", "delete Roots/7", "delete Parts/7", "insert Roles/Auction", "insert Parts/7", "insert Roots/7"});
        CHECK(storage.GetOwner(PART) == "A");
        CHECK(storage.GetValue(PART) == optional<int64_t> {6});
    }

    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeRegistersNoPartThatIsNotGivenBack")
{
    // Whoever has waited for the release does not wait for a storage that is away
    Gate gate {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    node.Start();
    node.CreateSavedPart(PART, 5);
    node.SetHook(HoldChange(gate, "delete Parts/7"));
    node.Release(PART);
    REQUIRE(gate.WaitForArrivals());
    OtherCall registration {[&node]() { return CatchError([&node]() { node.Node().RegisterPart(PART); }); }};
    coarse_sleep(GLANCE);
    CHECK_FALSE(registration.IsFinished());
    node.CutOff();
    gate.Open(WriteFate::Fail);
    CHECK(registration.Finish().find("New part has the id of a part that is claimed or released") != string::npos);
    CHECK_FALSE(node.Node().IsHeld(PART));
    CHECK(node.Node().GetStatus().Keys.WaitingReleases == 1);

    node.SetHook({});
    node.FindStorage();
    REQUIRE(node.WaitForReleases());
    CHECK_FALSE(storage.HasClaim(PART));
    node.Node().RegisterPart(PART);
    REQUIRE(node.Db().WaitCommitChanges());
    CHECK(storage.GetOwner(PART) == "A");
}

TEST_CASE("ServerNodeClaimsAPartThatIsOnItsWayBack")
{
    DataBaseKey key {GENERATE(DataBaseKey {PART}, DataBaseKey {string(ROLE)})};
    CAPTURE(strex("{}", key).str());

    Gate gate {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    storage.AddPart(PART, 5);
    node.Start();
    REQUIRE(node.Claim(key).Status == NodeClaimStatus::Owned);
    node.SetHook(HoldChange(gate, "delete"));
    node.Release(key);
    REQUIRE(gate.WaitForArrivals());

    // Not held any more, so a second release does nothing
    node.Release(key);

    OtherCall claim {[&node, &key]() { return node.Claim(key); }};
    coarse_sleep(GLANCE);
    CHECK_FALSE(claim.IsFinished());
    CHECK_FALSE(node.Node().IsHeld(key));
    CHECK(node.Node().GetStatus().Keys.WaitingReleases == 1);

    SECTION("The release succeeds")
    {
        node.TakeSent();
        gate.Open();
        CHECK(claim.Finish().Status == NodeClaimStatus::Owned);
        CHECK(node.TakeSent().size() == 1);
        CHECK(node.Node().IsHeld(key));
        CHECK(storage.GetOwner(key) == "A");
        CHECK(reports.GetAll().empty());
    }

    SECTION("The storage gives no answer")
    {
        node.CutOff();
        gate.Open(WriteFate::Fail);
        CHECK(claim.Finish().Status == NodeClaimStatus::Failed);
        CHECK_FALSE(node.Node().IsHeld(key));
        CHECK(storage.GetOwner(key) == "A");
        node.SetHook({});
        node.FindStorage();
        REQUIRE(node.WaitForReleases());
        CHECK_FALSE(storage.HasClaim(key));
        CHECK(node.Claim(key).Status == NodeClaimStatus::Owned);
    }
}

TEST_CASE("ServerNodeWakesWhoeverWaitsForARelease")
{
    // A signal that comes before the end of the release would be the last one, and whoever is awake then waits for ever.
    // It takes a busy lock to be so fast
    constexpr int32_t ROUNDS {100};
    constexpr int32_t VIEWERS {3};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    storage.AddPart(PART, 5);
    node.Start();
    REQUIRE(node.Claim(PART).Status == NodeClaimStatus::Owned);

    std::atomic_int32_t deletions {};
    node.SetHook([&deletions](string_view change) {
        if (change.starts_with("delete")) {
            ++deletions;
            coarse_sleep(std::chrono::milliseconds {1});
        }

        return WriteFate::Apply;
    });

    std::atomic_bool is_over {};
    deque<OtherCall<void>> viewers {};
    auto stop_viewers {scope_exit([&is_over]() noexcept { is_over = true; })};

    for (int32_t i {0}; i < VIEWERS; i++) {
        viewers.emplace_back([&node, &is_over]() {
            while (!is_over) {
                ignore_unused(node.Node().IsHeld(PART));
            }
        });
    }

    for (int32_t round {1}; round <= ROUNDS; round++) {
        node.Release(PART);
        REQUIRE(WaitUntil([&deletions, round]() -> bool { return deletions == round; }));
        REQUIRE(node.Claim(PART).Status == NodeClaimStatus::Owned);
    }

    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeReleasesNothingDuringTheStart")
{
    constexpr ident_t NEW_PART {9};
    LogLines log {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    DataBaseKey role {string(ROLE)};

    node.Start();
    node.CreatePart(PART, 5);
    node.CreatePart(OTHER_PART, 6);
    REQUIRE(node.Claim(role).Status == NodeClaimStatus::Owned);
    REQUIRE(node.Db().WaitCommitChanges());
    node.KillAndOpenRun();
    node.Db().StartCommitChanges();
    REQUIRE(node.Claim(PART).Status == NodeClaimStatus::Owned);
    node.CreatePart(NEW_PART, 7);
    node.Release(NEW_PART);
    node.Release(PART);
    REQUIRE(node.Db().WaitCommitChanges());
    coarse_sleep(GLANCE);
    CHECK(node.Node().GetStatus().Keys.WaitingReleases == 2);
    CHECK(storage.GetAllOwners() == vector<string> {"A 7", "A 8", "A 9", "A Auction"});
    CHECK(log.Count("Node A gave back what it has not loaded again") == 0);
    node.TakeSent();

    // One change gives back what is not claimed again. What is released follows in this order, each part with its own call
    node.Node().ReleaseUnused();
    REQUIRE(node.WaitForReleases());
    CHECK(node.TakeSent() == vector<string> {"update Counters/NetworkNumbers", "update Network/Network", "delete Parts/9", "delete Parts/7"});
    CHECK(storage.GetAllOwners().empty());
    CHECK(log.Count("Node A gave back what it has not loaded again") == 1);

    // Later releases have nothing old to give back
    REQUIRE(node.Claim(PART).Status == NodeClaimStatus::Owned);
    node.Release(PART);
    REQUIRE(node.WaitForReleases());
    CHECK(node.TakeSent() == vector<string> {"insert Parts/7", "delete Parts/7"});
    CHECK(log.Count("Node A gave back what it has not loaded again") == 1);
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeGivesBackOldClaimsLater")
{
    // The change that gives them back gets no answer at first
    string lost_change {GENERATE("Counters/NetworkNumbers", "Network/Network")};
    WriteFate fate {GENERATE(WriteFate::Fail, WriteFate::LoseAnswer)};
    CAPTURE(lost_change, fate == WriteFate::LoseAnswer);

    LogLines log {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    TestNode other {&storage, "B"};
    DataBaseKey role {string(ROLE)};
    other.Start();
    node.Start();
    node.CreateSavedPart(PART, 5);
    node.KillAndOpenRun();
    REQUIRE(node.Claim(role).Status == NodeClaimStatus::Owned);
    node.Release(role);
    node.TakeSent();

    node.SetHook(TreatChange(lost_change, fate, 2));
    node.FinishStart();
    REQUIRE(node.WaitForReleases());

    // The key goes after them
    vector<string> sent {node.TakeSent()};
    REQUIRE_FALSE(sent.empty());
    CHECK(std::ranges::count(sent, strex("update {}", lost_change).str()) == 3);
    CHECK(sent.back() == "delete Roles/Auction");
    CHECK(std::ranges::count(sent, "delete Roles/Auction") == 1);
    CHECK(log.Count("Node A gave back what it has not loaded again") == 1);
    CHECK(log.Count("can't give back", logging::type::error) == 0);
    CHECK(node.GetLostRuns().empty());
    CHECK(other.Claim(PART).Status == NodeClaimStatus::Owned);
}

TEST_CASE("ServerNodeGivesBackOldClaimsOfARepairedNetwork")
{
    LogLines log {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    DataBaseKey role {string(ROLE)};
    node.Start();
    node.CreateSavedPart(PART, 5);
    node.KillAndOpenRun();
    REQUIRE(node.Claim(role).Status == NodeClaimStatus::Owned);
    node.Release(role);
    storage.BreakNetwork();
    node.FinishStart();
    REQUIRE(node.WaitForReleases());
    CHECK_FALSE(storage.HasClaim(role));
    CHECK(storage.HasClaim(PART));

    // Every release looks for the old claims again, and only the first one tells about them
    CHECK(node.Claim(role).Status == NodeClaimStatus::BrokenRecord);
    REQUIRE(node.WaitForReleases());
    CHECK_FALSE(storage.HasClaim(role));
    CHECK(log.Count("Node A can't give back what it has not loaded again", logging::type::error) == 1);
    CHECK(log.Count("Node A gave back what it has not loaded again") == 0);

    storage.RepairNetwork();
    REQUIRE(node.Claim(role).Status == NodeClaimStatus::Owned);
    node.Release(role);
    CHECK(log.WaitFor("Node A gave back what it has not loaded again"));
    CHECK(storage.GetOwner(PART).empty());
    CHECK(node.GetLostRuns().empty());
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeClaimsAPartWhileItsOldClaimIsGivenBack")
{
    Gate gate {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    TestNode other {&storage, "B"};
    other.Start();
    node.Start();
    node.CreatePart(PART, 5);
    node.CreateSavedPart(OTHER_PART, 6);
    node.KillAndOpenRun();
    node.SetHook(HoldChange(gate, "update Network/Network"));
    node.FinishStart();
    REQUIRE(gate.WaitForArrivals());

    // The new claim counts, whichever of the two comes first
    CHECK(node.Claim(PART).Status == NodeClaimStatus::Owned);
    gate.Open();
    CHECK(WaitUntil([&other]() -> bool { return other.Claim(OTHER_PART).Status == NodeClaimStatus::Owned; }));
    CHECK(other.Claim(PART).Owner == "A");
    CHECK(node.Node().IsHeld(PART));
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeGivesUpAPartThatTheQueueRefuses")
{
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    node.Launch();
    REQUIRE(node.OpenRun().Status == NodeStartStatus::Admitted);

    // A database that does not know the collection of the parts throws away the record
    DataBase database {std::exchange(node.Db(), storage.Open(&node.GetSettings(), {}))};
    CHECK(CatchError([&]() { node.CreatePart(PART, 5); }).find("DataBaseException") != string::npos);
    CHECK_FALSE(node.Node().IsHeld(PART));
    CHECK(node.Node().GetStatus().Keys.WaitingReleases == 1);
    node.Db() = std::move(database);

    // The node can't be sure that the storage has nothing
    node.TakeSent();
    node.FinishStart();
    REQUIRE(node.WaitForReleases());
    CHECK(node.TakeSent() == vector<string> {"delete Parts/7"});
    node.CreateSavedPart(PART, 6);
    CHECK(node.TakeSent() == vector<string> {"insert Parts/7", "insert Roots/7"});
    CHECK(node.Node().IsHeld(PART));
    CHECK(storage.GetOwner(PART) == "A");
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeGivesUpAPartAfterTheStart")
{
    // No request about this part ever succeeds, so the attempt to give it back leaves a report
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    hash_storage hashes {};
    NodeCollections collections {storage.GetCollections()};
    collections.Parts = hashes.to_hashed_string("Unknown");
    node.SetCollections(collections);
    node.StartAndSettle();
    CHECK(CatchError([&node]() { node.Node().RegisterPart(PART); }).find("DataBaseException") != string::npos);
    CHECK_FALSE(node.Node().IsHeld(PART));
    CHECK(WaitUntil([&reports]() -> bool { return reports.Count("Unknown") != 0; }));
}

TEST_CASE("ServerNodeKeyHoldsUpNoOther")
{
    // The requests of the parts fail, whatever the storage does, and there is only one pass
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A", {.RetryPeriod = LONG_TIME}};
    DataBaseKey role {string(ROLE)};
    hash_storage hashes {};
    NodeCollections collections {storage.GetCollections()};
    collections.Parts = hashes.to_hashed_string("Unknown");
    node.SetCollections(collections);
    node.Launch();
    REQUIRE(node.OpenRun().Status == NodeStartStatus::Admitted);
    CHECK(node.Claim(PART).Status == NodeClaimStatus::Failed);
    CHECK(node.Claim(OTHER_PART).Status == NodeClaimStatus::Failed);
    REQUIRE(node.Claim(role).Status == NodeClaimStatus::Owned);
    node.Release(role);
    CHECK(node.Node().GetStatus().Keys.WaitingReleases == 3);
    size_t failures {reports.GetAll().size()};

    node.FinishStart();
    CHECK(WaitUntil([&]() -> bool { return !storage.HasClaim(role); }));

    // One more key to give back does not bring the next pass forward
    CHECK(node.Claim(ident_t {9}).Status == NodeClaimStatus::Failed);
    coarse_sleep(GLANCE);
    node.Node().Stop(false);
    CHECK(reports.GetAll().size() == failures + 3);
    CHECK(reports.Count("Unknown") == failures + 3);
}

TEST_CASE("ServerNodeRefusedKeyHoldsUpNoOther")
{
    // The storage goes away for a moment whenever it is asked to delete the first claim, so every pass ends there
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    node.Launch();
    REQUIRE(node.OpenRun().Status == NodeStartStatus::Admitted);
    node.CreatePart(PART, 5);
    node.CreatePart(OTHER_PART, 6);
    node.Release(PART);
    node.Release(OTHER_PART);
    node.SetHook([](string_view change) {
        if (change.empty()) {
            coarse_sleep(GLANCE);
        }

        return change == "delete Parts/7" ? WriteFate::Fail : WriteFate::Apply;
    });
    node.FinishStart();
    REQUIRE(WaitUntil([&node]() -> bool { return node.Node().GetStatus().Keys.WaitingReleases == 1; }));
    CHECK_FALSE(storage.HasClaim(OTHER_PART));
    CHECK(storage.GetOwner(PART) == "A");

    // It has not waited until the first one is tried again
    vector<string> deletions {node.GetSent()};
    std::erase_if(deletions, [](const string& change) { return !change.starts_with("delete"); });
    REQUIRE(deletions.size() >= 2);
    CHECK(deletions[0] == "delete Parts/7");
    CHECK(deletions[1] == "delete Parts/8");

    node.SetHook({});
    REQUIRE(node.WaitForReleases());
    CHECK_FALSE(storage.HasClaim(PART));
}

TEST_CASE("ServerNodeAsksAStorageThatIsAwayOnce")
{
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A", {.RetryPeriod = LONG_TIME}};
    DataBaseKey role {string(ROLE)};
    node.Launch();
    REQUIRE(node.OpenRun().Status == NodeStartStatus::Admitted);
    node.CreatePart(PART, 5);
    node.CreatePart(OTHER_PART, 6);
    REQUIRE(node.Claim(role).Status == NodeClaimStatus::Owned);
    node.Release(PART);
    node.Release(OTHER_PART);
    node.Release(role);
    node.SetHook([&node](string_view change) {
        if (!change.starts_with("delete")) {
            return WriteFate::Apply;
        }

        node.CutOff();
        return WriteFate::Fail;
    });
    node.FinishStart();
    REQUIRE(WaitUntil([&reports]() -> bool { return reports.Count(NO_ANSWER) != 0; }));

    // The stop waits for the end of the pass
    node.Node().Stop(false);
    CHECK(reports.Count(NO_ANSWER) == 1);
    CHECK(reports.Count(NO_STORAGE) == 0);
    CHECK(storage.GetAllOwners() == vector<string> {"A 7", "A 8", "A Auction"});
}

TEST_CASE("ServerNodePausesAfterAFailure")
{
    // The next attempt has its time, although the storage would take everything again
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A", {.RetryPeriod = LONG_TIME}};
    storage.AddPart(PART, 5);
    node.Start();
    REQUIRE(node.Claim(PART).Status == NodeClaimStatus::Owned);

    SECTION("The queue is not saved")
    {
        // Nobody can see from outside whether the attempt is over, so it gets more time with every round
        std::chrono::milliseconds head_start {GLANCE};
        CHECK(WaitUntil([&]() -> bool {
            ignore_unused(node.Claim(PART));
            node.LoseStorage();
            node.Release(PART);
            coarse_sleep(head_start);
            head_start += GLANCE;
            node.FindStorage();
            REQUIRE(node.WaitForStorage());
            coarse_sleep(GLANCE);
            return storage.HasClaim(PART);
        }));
    }

    SECTION("The claims of the run before a crash are not given back")
    {
        node.KillAndOpenRun();

        // This database does not know the network record, and it takes everything else
        DataBase database {std::exchange(node.Db(), storage.Open(&node.GetSettings(), {}))};
        node.Node().ReleaseUnused();
        CHECK(WaitUntil([&reports]() -> bool { return !reports.GetAll().empty(); }));
        coarse_sleep(GLANCE);
        node.Node().Stop(false);
        CHECK(reports.GetAll().size() == 1);
    }
}

TEST_CASE("ServerNodePausesOnlyAfterAFailure")
{
    Gate gate {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A", {.RetryPeriod = LONG_TIME}};
    DataBaseKey role {string(ROLE)};
    node.Launch();
    REQUIRE(node.OpenRun().Status == NodeStartStatus::Admitted);
    node.CreatePart(PART, 5);
    node.CreatePart(OTHER_PART, 6);
    REQUIRE(node.Claim(role).Status == NodeClaimStatus::Owned);
    node.Release(PART);
    node.Release(OTHER_PART);
    node.SetHook(HoldChange(gate, "delete Parts/7"));
    node.FinishStart();
    REQUIRE(gate.WaitForArrivals());

    // This pass has not seen it, and the next one comes at once
    node.Release(role);
    gate.Open();
    REQUIRE(node.WaitForReleases());
    CHECK(storage.GetAllOwners().empty());
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeRepeatsReleasesThatThrow")
{
    constexpr timespan RETRY_PERIOD {std::chrono::milliseconds {20}};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A", {.RetryPeriod = RETRY_PERIOD}};
    DataBaseKey role {string(ROLE)};
    node.Launch();
    REQUIRE(node.OpenRun().Status == NodeStartStatus::Admitted);
    node.Db().StartCommitChanges();
    REQUIRE(node.Claim(role).Status == NodeClaimStatus::Owned);
    node.Release(role);

    // Without a database the first pass throws. It gets its database back on the thread of this pass
    DataBase database {std::move(node.Db())};
    nanotime failure_time {};
    reports.SetListener([&](string_view) {
        failure_time = nanotime::now();
        node.Db() = std::move(database);
    });
    node.Node().ReleaseUnused();
    CHECK(WaitUntil([&]() -> bool { return !storage.HasClaim(role); }));
    CHECK(nanotime::now() - failure_time >= RETRY_PERIOD);
    CHECK(reports.GetAll().size() == 1);
    CHECK(reports.Count("Database implementation is null") == 1);

    // Nothing is left behind that would keep the next release from its pass
    REQUIRE(node.WaitForReleases());
    REQUIRE(node.Claim(role).Status == NodeClaimStatus::Owned);
    node.Release(role);
    CHECK(node.WaitForReleases());
}

TEST_CASE("ServerNodeReleasesAfterTheLastChanges")
{
    DataBaseKey key {GENERATE(DataBaseKey {PART}, DataBaseKey {string(ROLE)})};
    CAPTURE(strex("{}", key).str());

    Gate service_gate {};
    Gate queue_gate {};
    LogLines log {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    TestNode other {&storage, "B"};
    other.Start();
    node.Start();
    storage.AddPart(PART, 5);
    REQUIRE(node.Claim(key).Status == NodeClaimStatus::Owned);
    node.KillAndOpenRun();
    REQUIRE(node.Claim(key).Status == NodeClaimStatus::Owned);
    node.SetHook([&service_gate, &queue_gate](string_view change) {
        if (change == "update Network/Network") {
            return service_gate.Pass();
        }

        return change == "update Roots/7" ? queue_gate.Pass() : WriteFate::Apply;
    });

    // The service has waited for the queue before, and it has not looked for keys yet
    node.FinishStart();
    REQUIRE(service_gate.WaitForArrivals());

    // The last change of the part, or of something that the role takes care of
    node.WriteValue(PART, 6);
    node.Release(key);
    REQUIRE(queue_gate.WaitForArrivals());
    node.TakeSent();
    service_gate.Open();

    // The key is the next thing that it gives back
    REQUIRE(log.WaitFor("Node A gave back what it has not loaded again"));
    coarse_sleep(GLANCE);
    CHECK(node.TakeSent().empty());
    CHECK(other.Claim(key).Owner == "A");
    queue_gate.Open();
    CHECK(WaitUntil([&other, &key]() -> bool { return other.Claim(key).Status == NodeClaimStatus::Owned; }));
    CHECK(other.ReadValue(PART) == 6);
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeEndsBeforeItsOtherReleases")
{
    bool is_stopped {GENERATE(false, true)};
    CAPTURE(is_stopped);

    // The end has to begin while the first release is on its way. Nobody can see that from outside, so it gets more time
    // with every attempt
    std::chrono::milliseconds head_start {GLANCE};
    CHECK(WaitUntil([is_stopped, &head_start]() -> bool {
        Gate gate {};
        TestStorage storage {};
        TestNode node {&storage, "A"};
        node.Launch();
        REQUIRE(node.OpenRun().Status == NodeStartStatus::Admitted);
        node.CreatePart(PART, 5);
        node.CreatePart(OTHER_PART, 6);
        node.Release(PART);
        node.Release(OTHER_PART);
        node.SetHook(HoldChange(gate, "delete Parts/7"));
        node.FinishStart();
        REQUIRE(gate.WaitForArrivals());

        OtherCall end {[&node, is_stopped]() {
            if (is_stopped) {
                node.Node().Stop(false);
            }
            else {
                node.Close();
            }
        }};
        coarse_sleep(head_start);
        head_start += GLANCE;
        gate.Open();
        end.Finish();
        CHECK_FALSE(storage.HasClaim(PART));
        return storage.GetOwner(OTHER_PART) == "A";
    }));
}

TEST_CASE("ServerNodeEndsWithoutAStop")
{
    Gate gate {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A", {.RetryPeriod = LONG_TIME}};
    DataBaseKey role {string(ROLE)};
    node.Start();
    node.CreatePart(PART, 5);
    node.CreatePart(OTHER_PART, 6);
    REQUIRE(node.Claim(role).Status == NodeClaimStatus::Owned);
    REQUIRE(node.Db().WaitCommitChanges());
    node.TakeSent();
    auto close {[&node]() { node.Close(); }};

    SECTION("While nothing happens")
    {
        OtherCall {close}.Finish();
        CHECK(node.TakeSent().empty());
        CHECK(storage.GetAllOwners() == vector<string> {"A 7", "A 8", "A Auction"});
        CHECK(reports.GetAll().empty());
    }

    SECTION("While a release waits for its next attempt")
    {
        node.SetHook(TreatChange("delete", WriteFate::Fail));
        node.Release(PART);
        REQUIRE(WaitUntil([&reports]() -> bool { return reports.Count(NO_ANSWER) != 0; }));
        OtherCall {close}.Finish();
        CHECK(node.TakeSent() == vector<string> {"delete Parts/7"});
        CHECK(storage.GetAllOwners() == vector<string> {"A 7", "A 8", "A Auction"});
    }

    SECTION("While the storage is away")
    {
        node.LoseStorage();
        node.TakeSent();
        size_t failures {reports.GetAll().size()};
        node.Release(PART);
        node.Release(role);
        coarse_sleep(GLANCE);
        OtherCall {close}.Finish();
        CHECK(node.TakeSent().empty());
        CHECK(reports.GetAll().size() == failures);
        CHECK(storage.GetAllOwners() == vector<string> {"A 7", "A 8", "A Auction"});
    }

    SECTION("While a release is on its way")
    {
        node.SetHook(HoldChange(gate, "delete"));
        node.Release(PART);
        REQUIRE(gate.WaitForArrivals());
        OtherCall end {close};
        coarse_sleep(GLANCE);
        CHECK_FALSE(end.IsFinished());
        gate.Open();
        end.Finish();
        CHECK(node.TakeSent() == vector<string> {"delete Parts/7"});
        CHECK(storage.GetAllOwners() == vector<string> {"A 8", "A Auction"});
        CHECK(reports.GetAll().empty());
    }

    CHECK(storage.IsRunOpen("A"));
    CHECK(node.GetLostRuns().empty());
}

TEST_CASE("ServerNodeFindsTheOwner")
{
    Gate gate {};
    Gate read_gate {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    TestNode other {&storage, "B"};
    DataBaseKey key {GENERATE(DataBaseKey {PART}, DataBaseKey {string(ROLE)})};
    CAPTURE(strex("{}", key).str());
    storage.AddPart(PART, 5);
    node.Start();
    other.Start();

    SECTION("A free key has none")
    {
        CHECK(node.Node().GetOwner(key).empty());
    }

    SECTION("Its own key needs no request")
    {
        REQUIRE(node.Claim(key).Status == NodeClaimStatus::Owned);
        size_t requests {node.Db().GetDbRequestsTotal()};
        CHECK(node.Node().GetOwner(key) == "A");
        CHECK(node.Db().GetDbRequestsTotal() == requests);
        CHECK(other.Node().GetOwner(key) == "A");
    }

    SECTION("A key that is not given back yet")
    {
        REQUIRE(node.Claim(key).Status == NodeClaimStatus::Owned);
        node.SetHook(HoldChange(gate, "delete"));
        node.Release(key);
        REQUIRE(gate.WaitForArrivals());
        CHECK(node.Node().GetOwner(key) == "A");
        CHECK(other.Node().GetOwner(key) == "A");
        gate.Open();
        REQUIRE(node.WaitForReleases());
        CHECK(node.Node().GetOwner(key).empty());
        CHECK(other.Node().GetOwner(key).empty());
    }

    SECTION("The claim of a node that has crashed")
    {
        REQUIRE(other.Claim(key).Status == NodeClaimStatus::Owned);
        other.Kill();
        CHECK(node.Node().GetOwner(key) == "B");
        other.Launch();
        REQUIRE(other.OpenRun().Continued);
        CHECK_FALSE(other.Node().IsHeld(key));
        CHECK(other.Node().GetOwner(key) == "B");
        CHECK(node.Node().GetOwner(key) == "B");
    }

    SECTION("The claim of a node that crashes and claims the key again")
    {
        // All of it comes between the two reads, and the key has the same owner until that node stops
        bool is_stopped {GENERATE(false, true)};
        CAPTURE(is_stopped);
        LogLines log {};
        REQUIRE(other.Claim(key).Status == NodeClaimStatus::Owned);
        node.SetReadHook(HoldRead(read_gate, "Network/Network"));
        OtherCall owner {[&node, &key]() { return node.Node().GetOwner(key); }};
        REQUIRE(read_gate.WaitForArrivals());
        other.KillAndOpenRun();
        CHECK(storage.GetOwner(key) == "B");
        REQUIRE(other.Claim(key).Status == NodeClaimStatus::Owned);
        CHECK(storage.GetOwner(key) == "B");
        other.FinishStart();
        REQUIRE(log.WaitFor("Node B gave back what it has not loaded again"));
        CHECK(storage.GetOwner(key) == "B");

        if (is_stopped) {
            other.Stop();
        }

        read_gate.Open();
        CHECK(owner.Finish() == (is_stopped ? "" : "B"));
    }

    SECTION("The claim of a run that is over")
    {
        REQUIRE(other.Claim(key).Status == NodeClaimStatus::Owned);
        other.Stop();
        REQUIRE(storage.HasClaim(key));
        CHECK(node.Node().GetOwner(key).empty());
    }

    SECTION("A claim that comes after the end of its run")
    {
        // It has never counted, and a copy of the network record from before that end does not know it
        other.SetHook(HoldChange(gate, DescribeClaim(key, false)));
        OtherCall claim {[&other, &key]() { return other.Claim(key); }};
        REQUIRE(gate.WaitForArrivals());
        node.SetReadHook(HoldRead(read_gate, DescribeRecord(key)));
        OtherCall owner {[&node, &key]() { return node.Node().GetOwner(key); }};
        REQUIRE(read_gate.WaitForArrivals());
        other.Node().Stop(true);
        gate.Open();
        CHECK(claim.Finish().Status == NodeClaimStatus::NoRun);
        REQUIRE(storage.HasClaim(key));
        read_gate.Open();
        CHECK(owner.Finish().empty());
    }

    SECTION("A claim of a network that has lost its record")
    {
        REQUIRE(other.Claim(key).Status == NodeClaimStatus::Owned);
        storage.DeleteNetwork();
        CHECK(node.Node().GetOwner(key).empty());
    }

    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeFindsNoOwnerWithoutAnAnswer")
{
    // Nobody may take the part for a free one then
    string lost_record {GENERATE("Parts/7", "Network/Network")};
    CAPTURE(lost_record);

    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    TestNode other {&storage, "B"};
    node.Start();
    other.Start();
    other.CreateSavedPart(PART, 5);
    node.SetReadHook([&lost_record](string_view record) {
        if (record == lost_record) {
            throw GenericException("Read of a test fails");
        }
    });
    CHECK_THROWS_AS(node.Node().GetOwner(PART), DataBaseException);
    CHECK(reports.Count("Read of a test fails") == 1);

    node.SetReadHook({});
    REQUIRE(node.WaitForStorage());
    CHECK(node.Node().GetOwner(PART) == "B");
}

TEST_CASE("ServerNodeTellsItsStatus")
{
    LogLines log {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    TestNode other {&storage, "B"};

    // The numbers of the runs are not those of the first start in a network
    other.Start();
    other.Stop();
    other.Close();

    node.Launch();
    CHECK(node.Node().IsNetwork());
    ServerNodeStatus status {node.Node().GetStatus()};
    CHECK(status.Name == "A");
    CHECK(status.NetworkId.empty());
    CHECK(status.Run == 0);
    CHECK(status.Build == 0);
    CHECK(status.Fingerprint.empty());

    NodeStartResult result {node.OpenRun()};
    optional<NetworkRecord> network {storage.GetNetwork()};
    REQUIRE(network);
    CHECK(network->Build == BUILD);
    CHECK(network->Fingerprint == FINGERPRINT);
    status = node.Node().GetStatus();
    CHECK(status.NetworkId == network->Id);
    CHECK(status.Run == network->Nodes.at("A").Run);
    CHECK(status.Run == result.Run);
    CHECK(status.Run > 1);
    CHECK(status.Build == BUILD);
    CHECK(status.Fingerprint == FINGERPRINT);
    CHECK(log.Count(strex("Node A opened run {} in network {}, build {}", result.Run, network->Id, BUILD)) == 1);
    CHECK(log.Count("goes on after run") == 0);

    node.CreatePart(PART, 5);
    node.CreatePart(OTHER_PART, 6);
    REQUIRE(node.Claim(DataBaseKey {string("Weather")}).Status == NodeClaimStatus::Owned);
    REQUIRE(node.Claim(DataBaseKey {string(ROLE)}).Status == NodeClaimStatus::Owned);
    node.Release(OTHER_PART);
    status = node.Node().GetStatus();
    CHECK(status.Keys.HeldParts == 1);
    CHECK(status.Keys.HeldRoles == vector<string> {string(ROLE), "Weather"});
    CHECK(status.Keys.WaitingReleases == 1);

    node.FinishStart();
    REQUIRE(node.WaitForReleases());
    node.Kill();
    node.Launch();
    NodeStartResult next_result {node.OpenRun()};
    CHECK(next_result.Run > result.Run);
    CHECK(node.Node().GetStatus().Run == next_result.Run);
    CHECK(node.Node().GetStatus().Keys.HeldParts == 0);
    CHECK(log.Count(strex("Node A goes on after run {}, which has not ended cleanly", result.Run)) == 1);

    // The end changes only the keys
    node.FinishStart();
    REQUIRE(node.Claim(PART).Status == NodeClaimStatus::Owned);
    node.Stop();
    status = node.Node().GetStatus();
    CHECK(status.Name == "A");
    CHECK(status.NetworkId == network->Id);
    CHECK(status.Run == next_result.Run);
    CHECK(status.Build == BUILD);
    CHECK(status.Fingerprint == FINGERPRINT);
    CHECK(status.Keys.HeldParts == 0);
    CHECK(status.Keys.HeldRoles.empty());
    CHECK(status.Keys.WaitingReleases == 0);
    CHECK(log.Count(strex("Node A closed run {}", next_result.Run)) == 1);
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeStopsDuringOtherWork")
{
    Gate gate {};
    LogLines log {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    DataBaseKey role {string(ROLE)};
    node.Start();
    node.CreatePart(PART, 5);
    node.CreatePart(OTHER_PART, 6);
    REQUIRE(node.Claim(role).Status == NodeClaimStatus::Owned);
    REQUIRE(node.Db().WaitCommitChanges());
    auto stop {[&node]() { node.Node().Stop(true); }};

    SECTION("A release is on its way")
    {
        node.SetHook(HoldChange(gate, "delete Parts/7"));
        node.Release(PART);
        node.Release(OTHER_PART);
        REQUIRE(gate.WaitForArrivals());
        OtherCall first_stop {stop};
        OtherCall second_stop {stop};
        coarse_sleep(GLANCE);
        CHECK_FALSE((first_stop.IsFinished() && second_stop.IsFinished()));
        CHECK(storage.IsRunOpen("A"));
        gate.Open();
        first_stop.Finish();
        second_stop.Finish();
        CHECK_FALSE(storage.HasClaim(PART));
    }

    SECTION("A release waits for the queue")
    {
        node.SetHook(HoldChange(gate, "update Roots/8"));
        node.WriteValue(OTHER_PART, 7);
        node.Release(PART);
        REQUIRE(gate.WaitForArrivals());
        OtherCall only_stop {stop};
        coarse_sleep(GLANCE);
        CHECK(storage.IsRunOpen("A"));
        gate.Open();
        only_stop.Finish();
        CHECK(storage.GetValue(OTHER_PART) == optional<int64_t> {7});
    }

    SECTION("The claims of the run before a crash are on their way back")
    {
        node.KillAndOpenRun();
        node.SetHook(HoldChange(gate, "update Network/Network"));
        node.FinishStart();
        REQUIRE(gate.WaitForArrivals());
        OtherCall only_stop {stop};
        coarse_sleep(GLANCE);
        CHECK_FALSE(only_stop.IsFinished());
        gate.Open();
        only_stop.Finish();
        CHECK(log.Count("Node A gave back what it has not loaded again") == 1);
        CHECK(log.Count("can't give back", logging::type::error) == 0);
    }

    SECTION("A registration waits for a release")
    {
        node.SetHook(HoldChange(gate, "delete Parts/7"));
        node.Release(PART);
        REQUIRE(gate.WaitForArrivals());
        OtherCall registration {[&node]() { return CatchError([&node]() { node.Node().RegisterPart(PART); }); }};
        OtherCall only_stop {stop};
        coarse_sleep(GLANCE);
        CHECK_FALSE(registration.IsFinished());
        gate.Open();
        only_stop.Finish();

        // It has come before the end of the run or after it
        string error {registration.Finish()};
        CHECK((error.empty() || error.find("New part needs an open run") != string::npos));
        REQUIRE(node.Db().WaitCommitChanges());
    }

    CHECK_FALSE(node.Node().IsHeld(PART));
    CHECK_FALSE(node.Node().IsHeld(OTHER_PART));
    CHECK(node.Claim(PART).Status == NodeClaimStatus::NoRun);
    CHECK_FALSE(storage.IsRunOpen("A"));
    CHECK(storage.GetAllOwners().empty());
    CHECK(log.Count("closed run") == 1);
    CHECK(log.Count("leaves run", logging::type::error) == 0);
    CHECK(node.GetLostRuns().empty());
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeStopsWhileItsThreadsGoOn")
{
    constexpr int32_t ROUNDS {30};
    constexpr int32_t NODE_THREADS {3};
    LogLines log {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    DataBaseKey role {string(ROLE)};
    storage.AddPart(PART, 5);

    for (int32_t round {0}; round < ROUNDS; round++) {
        // The first releases give back the claims of the run before a crash as well
        node.Start();
        REQUIRE(node.Claim(role).Status == NodeClaimStatus::Owned);
        node.KillAndOpenRun();
        node.FinishStart();

        std::atomic_int32_t releases {};
        deque<OtherCall<void>> threads {};

        for (int32_t i {0}; i < NODE_THREADS; i++) {
            ident_t new_part {100 + round * NODE_THREADS + i};

            // Until the run ends, and nobody may wait for ever
            threads.emplace_back([&node, &role, &releases, new_part]() {
                string error {};

                while (error.empty()) {
                    for (const DataBaseKey& key : {DataBaseKey {PART}, role}) {
                        if (node.Claim(key).Status == NodeClaimStatus::Owned) {
                            node.Release(key);
                            ++releases;
                        }
                    }

                    error = CatchError([&node, new_part]() { node.Node().RegisterPart(new_part); });
                    node.Release(new_part);
                }

                FO_VERIFY_AND_THROW(error.find("New part needs an open run") != string::npos, "Registration has failed for another reason", error);
            });
        }

        // At another moment in every round
        REQUIRE(WaitUntil([&releases, round]() -> bool { return releases > round; }));
        node.Node().Stop(true);
        CHECK(node.Claim(PART).Status == NodeClaimStatus::NoRun);

        for (OtherCall<void>& thread : threads) {
            thread.Finish();
        }

        REQUIRE(node.Db().WaitCommitChanges());
        CHECK_FALSE(storage.IsRunOpen("A"));
        CHECK(storage.GetAllOwners().empty());
        node.Close();
    }

    CHECK(log.Count("Node A closed run") == numeric_cast<size_t>(ROUNDS));
    CHECK(log.Count("can't give back", logging::type::error) == 0);
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeStopsAfterTheLastChanges")
{
    Gate gate {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    TestNode other {&storage, "B"};
    other.Start();

    // Without a pass of the releases, which would wait for the last change as well, and the stop for its end
    node.Launch();
    REQUIRE(node.OpenRun().Status == NodeStartStatus::Admitted);
    node.Db().StartCommitChanges();
    node.CreateSavedPart(PART, 5);
    node.SetHook(HoldChange(gate, "update Roots/7"));
    node.WriteValue(PART, 6);
    REQUIRE(gate.WaitForArrivals());
    node.TakeSent();

    // Even without the wait that comes before a stop. The close is the next change after its number
    OtherCall stop {[&node]() { node.Node().Stop(true); }};
    REQUIRE(WaitUntil([&node]() -> bool { return !node.GetSent().empty(); }));
    coarse_sleep(GLANCE);
    CHECK(node.GetSent() == vector<string> {"update Counters/NetworkNumbers"});
    CHECK_FALSE(stop.IsFinished());
    CHECK(other.Claim(PART).Owner == "A");
    gate.Open();
    stop.Finish();
    CHECK(other.Claim(PART).Status == NodeClaimStatus::Owned);
    CHECK(other.ReadValue(PART) == 6);
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeAnswersWhileItStops")
{
    Gate gate {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    DataBaseKey role {string(ROLE)};
    storage.AddPart(PART, 5);
    node.Start();
    REQUIRE(node.Claim(PART).Status == NodeClaimStatus::Owned);
    REQUIRE(node.Claim(role).Status == NodeClaimStatus::Owned);
    node.SetHook(HoldChange(gate, "update Network/Network"));
    OtherCall stop {[&node]() { node.Node().Stop(true); }};
    REQUIRE(gate.WaitForArrivals());

    // The run is still open in the storage, but nothing is held any more, and nobody waits
    CHECK_FALSE(stop.IsFinished());
    CHECK(storage.GetOwner(PART) == "A");
    CHECK_FALSE(node.Node().IsHeld(PART));
    CHECK_FALSE(node.Node().IsHeld(role));
    CHECK(node.Claim(PART).Status == NodeClaimStatus::NoRun);
    CHECK(node.Claim(role).Status == NodeClaimStatus::NoRun);
    CHECK(CatchError([&node]() { node.Node().RegisterPart(OTHER_PART); }).find("New part needs an open run") != string::npos);
    CHECK(node.Node().GetOwner(PART) == "A");
    CHECK(node.Node().GetStatus().Keys.HeldParts == 0);
    node.Release(PART);
    node.Release(role);
    node.Node().ReleaseUnused();
    node.Node().Stop(true);
    CHECK_FALSE(stop.IsFinished());
    gate.Open();
    stop.Finish();
    CHECK_FALSE(storage.IsRunOpen("A"));
    CHECK(storage.GetAllOwners().empty());
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeStopsWhileTheStorageGoesAway")
{
    // The release waits for a change that the storage does not take, so the stop must not wait for it any longer
    Gate gate {};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A", {.HasLog = true}};
    node.Start();
    node.CreateSavedPart(PART, 5);
    node.SetHook(HoldChange(gate, "update Roots/7"));
    node.WriteValue(PART, 6);
    REQUIRE(gate.WaitForArrivals());
    node.Release(PART);
    OtherCall stop {[&node]() { node.Stop(); }};
    coarse_sleep(GLANCE);
    CHECK_FALSE(stop.IsFinished());
    node.CutOff();
    gate.Open(WriteFate::Fail);
    stop.Finish();
    CHECK(storage.IsRunOpen("A"));
    CHECK(storage.GetOwner(PART) == "A");
    CHECK(storage.GetPanics() == 0);
    node.Close();

    // Nobody else gets the part before the value is there
    node.SetHook({});
    TestNode other {&storage, "B"};
    other.Start();
    CHECK(other.Claim(PART).Owner == "A");
    node.Start();
    CHECK(WaitUntil([&other]() -> bool { return other.Claim(PART).Status == NodeClaimStatus::Owned; }));
    CHECK(other.ReadValue(PART) == 6);
}

TEST_CASE("ServerNodeRaisesTheWriterNumber")
{
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    TestNode other {&storage, "B"};
    storage.AddPart(PART, 5);
    node.Launch();
    CHECK(node.Db().GetWriterNumber() == 0);
    int64_t run {node.OpenRun().Run};
    CHECK(node.Db().GetWriterNumber() == run);
    node.FinishStart();

    // The network has gone on since this node has started
    other.Start();
    int64_t number {other.Node().GetStatus().Run};
    REQUIRE(number > run);
    NodeClaimResult result {node.Claim(PART)};
    CHECK(result.Status == NodeClaimStatus::Owned);
    CHECK(result.WriterNumber == number);
    CHECK(node.Db().GetWriterNumber() == number);

    // Every other answer leaves it alone
    storage.AddPart(OTHER_PART, 6);
    REQUIRE(other.Claim(OTHER_PART).Status == NodeClaimStatus::Owned);
    other.Kill();
    other.Start();
    CHECK(node.Claim(PART).Status == NodeClaimStatus::AlreadyHeld);
    CHECK(node.Claim(ident_t {9}).Status == NodeClaimStatus::NotFound);
    CHECK(node.Db().GetWriterNumber() == number);
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeRaisesTheWriterNumberBeforeItShowsAKey")
{
    constexpr int32_t ROUNDS {100};
    constexpr int32_t VIEWERS {3};
    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A"};
    storage.AddPart(PART, 5);
    node.Start();

    // Threads that use the part as soon as they can see it. One alone would often wait for the lock at this moment
    std::atomic_int64_t expected_number {};
    std::atomic_int32_t ready_viewers {};
    std::atomic_int32_t views {};
    std::atomic_int32_t early_views {};
    std::atomic_bool is_over {};
    deque<OtherCall<void>> viewers {};
    auto stop_viewers {scope_exit([&is_over]() noexcept { is_over = true; })};

    for (int32_t i {0}; i < VIEWERS; i++) {
        viewers.emplace_back([&]() {
            int64_t number {};

            while (!is_over) {
                if (expected_number == number) {
                    coarse_sleep(std::chrono::microseconds {100});
                    continue;
                }

                number = expected_number;
                ++ready_viewers;

                while (!node.Node().IsHeld(PART) && !is_over) {
                }

                early_views += node.Db().GetWriterNumber() < number ? 1 : 0;
                ++views;
            }
        });
    }

    for (int32_t round {1}; round <= ROUNDS; round++) {
        optional<NetworkRecord> network {storage.GetNetwork()};
        REQUIRE(network);
        int64_t number {network->Version + 1};
        storage.SetNetworkField("Version", number);

        // The key is not visible yet, so whoever sees it later has to see this number as well
        expected_number = number;
        REQUIRE(WaitUntil([&ready_viewers, round]() -> bool { return ready_viewers == round * VIEWERS; }));
        REQUIRE(node.Claim(PART).Status == NodeClaimStatus::Owned);
        CHECK(node.Db().GetWriterNumber() == number);
        REQUIRE(WaitUntil([&views, round]() -> bool { return views == round * VIEWERS; }));
        node.Release(PART);
        REQUIRE(node.WaitForReleases());
    }

    CHECK(early_views == 0);
    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodeKeepsAPartWhileItsChangesCanBeRepeated")
{
    // The process stops with changes that are not confirmed, or it dies with them
    bool is_stopped {GENERATE(false, true)};
    WriteFate fate {GENERATE(WriteFate::Fail, WriteFate::LoseAnswer)};
    CAPTURE(is_stopped, fate == WriteFate::LoseAnswer);

    Reports reports {};
    TestStorage storage {};
    TestNode node {&storage, "A", {.HasLog = true}};
    TestNode other {&storage, "B"};
    node.Start();
    other.Start();
    node.CreateSavedPart(PART, 5);
    CHECK(node.ReadValue(PART) == 5);

    node.SetHook([&node, fate](string_view change) {
        if (change != "update Roots/7") {
            return WriteFate::Apply;
        }

        node.CutOff();
        return fate;
    });
    node.WriteValue(PART, 6);
    REQUIRE(node.WaitForLoggedChange());
    node.Release(PART);

    if (is_stopped) {
        node.Stop();
        node.Close();
    }
    else {
        node.Kill();
    }

    CHECK(other.Claim(PART).Owner == "A");

    // The next process has the log, and the part is still its own until the change is there
    node.SetHook({});
    node.Launch();
    REQUIRE(node.OpenRun().Continued);
    CHECK(other.Claim(PART).Owner == "A");
    node.FinishStart();
    REQUIRE(WaitUntil([&other]() -> bool { return other.Claim(PART).Status == NodeClaimStatus::Owned; }));
    CHECK(other.ReadValue(PART) == 6);

    // Nothing of the log comes back later
    other.WriteValue(PART, 7);
    node.Restart();
    other.Stop();
    CHECK(storage.GetValue(PART) == optional<int64_t> {7});
    CHECK(node.Claim(PART).Status == NodeClaimStatus::Owned);
    CHECK(node.ReadValue(PART) == 7);
    CHECK(node.GetLostRuns().empty());
    CHECK(other.GetLostRuns().empty());
    CHECK(storage.GetPanics() == 0);
}

namespace
{
    // The first place of a node is its start, the second one is its end
    void CheckOrderOfStartsAndStops(const vector<size_t>& order, uint32_t killed_nodes)
    {
        constexpr string_view NAMES {"ABC"};
        CAPTURE(order, killed_nodes);

        TestStorage storage {};
        deque<TestNode> nodes {};
        array<bool, 3> is_started {};
        string part_owner {}; // Of the part that every node wants
        storage.AddPart(PART, 5);

        for (size_t index {0}; index < NAMES.size(); index++) {
            nodes.emplace_back(&storage, NAMES.substr(index, 1));
        }

        for (size_t index : order) {
            TestNode& node {nodes[index]};
            string name {NAMES.substr(index, 1)};
            bool is_killed {(killed_nodes & (1U << index)) != 0};

            if (!std::exchange(is_started[index], true)) {
                node.Start();
                NodeClaimResult result {node.Claim(PART)};
                CHECK((result.Status == NodeClaimStatus::Owned) == part_owner.empty());
                CHECK(result.Owner == part_owner);
                part_owner = part_owner.empty() ? name : part_owner;
                node.CreateSavedPart(ident_t {numeric_cast<int64_t>(100 + index)}, 1);
            }
            else if (is_killed) {
                node.Kill();
            }
            else {
                node.Stop();
                node.Close();
                part_owner = part_owner == name ? "" : part_owner;
            }

            CHECK(storage.GetOwner(PART) == part_owner);
            CHECK(storage.IsRunOpen(name) == (is_killed || node.IsRunning()));
        }

        // After a clean stop of every node nothing is left, whatever has happened before
        for (size_t index {0}; index < nodes.size(); index++) {
            TestNode& node {nodes[index]};
            node.Launch();
            NodeStartResult result {node.OpenRun()};
            CHECK(result.Status == NodeStartStatus::Admitted);
            CHECK(result.Continued == ((killed_nodes & (1U << index)) != 0));
            node.FinishStart();
        }

        for (TestNode& node : nodes) {
            node.Stop();
            CHECK(node.GetLostRuns().empty());
        }

        CHECK(storage.GetAllOwners().empty());
        CHECK_FALSE(storage.IsRunOpen("A"));
        CHECK_FALSE(storage.IsRunOpen("B"));
        CHECK_FALSE(storage.IsRunOpen("C"));
    }

    // Every order in which the end of each of three nodes comes after its start, 90 of them
    auto MakeOrdersOfStartsAndStops() -> vector<vector<size_t>>
    {
        vector<vector<size_t>> orders {};
        vector<size_t> order {0, 0, 1, 1, 2, 2};

        do {
            orders.emplace_back(order);
        } while (std::ranges::next_permutation(order).found);

        return orders;
    }
}

TEST_CASE("ServerNodesStartAndStopInEveryOrder")
{
    Reports reports {};
    vector<vector<size_t>> orders {MakeOrdersOfStartsAndStops()};
    CHECK(orders.size() == 90);

    // Neighbours in the list differ in the nodes that are killed instead of stopped
    for (size_t i {0}; i < orders.size(); i++) {
        CheckOrderOfStartsAndStops(orders[i], numeric_cast<uint32_t>(i % 8));
    }

    CHECK(reports.GetAll().empty());
}

TEST_CASE("ServerNodesStartAndStopInEveryOrderWithEveryKill", "[.]")
{
    Reports reports {};

    for (const vector<size_t>& order : MakeOrdersOfStartsAndStops()) {
        for (uint32_t killed_nodes {0}; killed_nodes < 8; killed_nodes++) {
            CheckOrderOfStartsAndStops(order, killed_nodes);
        }
    }

    CHECK(reports.GetAll().empty());
}

namespace
{
    constexpr size_t NODES {3};
    constexpr size_t THREADS {3}; // Of every node, besides those that the class has itself
    constexpr size_t COMMON_KEYS {4}; // Three parts that exist all the time and a role

    // A part or a role as it is known outside of the network
    struct WatchedKey
    {
        DataBaseKey Key {};
        bool IsCommon {};
        std::atomic_int32_t Holders {};
        std::atomic_int64_t Value {}; // The last one that a holder has written, zero without a root record
    };

    // What the threads of all nodes share besides the storage
    struct WatchedNetwork
    {
        deque<WatchedKey> Keys {}; // The common ones, and then an id of its own for every part that is created
        std::atomic_size_t UsedKeys {COMMON_KEYS};
        array<std::atomic_size_t, NODES * THREADS> LastParts {}; // What each thread has created last, the others want it too
        mutex ErrorLocker {};
        set<string> Errors FO_TSA_GUARDED_BY(ErrorLocker) {};
    };

    void CheckWatched(WatchedNetwork& network, bool condition, string_view error)
    {
        if (!condition) {
            scoped_lock locker {network.ErrorLocker};

            network.Errors.emplace(error);
        }
    }

    // A node among others. Its threads claim, change, create, destroy and release, its storage loses answers, and every
    // life ends with a clean stop or in the middle of a change
    class NodeLives final
    {
    public:
        explicit NodeLives(ptr<TestStorage> storage, ptr<WatchedNetwork> network, size_t index, uint64_t seed) :
            _storage {storage},
            _network {network},
            _index {index},
            _name {strex("Node{}", index).str()},
            _node {storage, _name, {.HasLog = true}},
            _random {seed},
            _fateRandom {seed + 1}
        {
            _node.SetHook([this](string_view) { return DecideFate(); });
        }

        void Live(size_t lives, size_t steps)
        {
            try {
                for (size_t life {0}; life < lives; life++) {
                    BeginLife();
                    RunThreads(steps);
                    EndLife();
                }
            }
            catch (const std::exception& ex) {
                CheckWatched(*_network, false, ex.what());
            }
        }

        // The storage answers again, and the node gives back everything
        void EndCleanly()
        {
            _hasFaults = false;
            BeginLife();
            GiveBackAll();
            _node.Stop();
            _node.Close();
        }

    private:
        auto DecideFate() -> WriteFate
        {
            scoped_lock locker {_fateLocker};

            if (!_hasFaults) {
                return WriteFate::Apply;
            }

            uint32_t dice {_fateRandom.next_below(1000)};

            // The process dies while its change is on the way, which may still arrive
            if (dice < 4) {
                _node.CutOff();
                return dice < 2 ? WriteFate::LoseAnswer : WriteFate::Fail;
            }

            if (dice < 30) {
                return dice < 17 ? WriteFate::LoseAnswer : WriteFate::Fail;
            }

            return WriteFate::Apply;
        }

        void BeginLife()
        {
            constexpr int32_t MAX_STARTS {1000};
            int32_t starts {1};

            while (!TryToBeginLife()) {
                FO_VERIFY_AND_THROW(starts < MAX_STARTS, "Node can't start", _name);

                _node.Kill();
                starts++;
            }
        }

        auto TryToBeginLife() -> bool
        {
            _node.Launch();
            NodeStartResult start {_node.OpenRun()};

            if (start.Status != NodeStartStatus::Admitted) {
                CheckWatched(*_network, start.Status == NodeStartStatus::Failed, "A start is refused");
                return false;
            }

            try {
                _node.Db().RestorePendingChanges();
                TakeOverLastLife();
                _node.FinishStart();
            }
            catch (const std::exception&) {
                return false;
            }

            return true;
        }

        // Until the end of the start nobody else can have what the last life has left
        void TakeOverLastLife()
        {
            for (WatchedKey& key : _network->Keys) {
                if (std::holds_alternative<ident_t>(key.Key) && _storage->GetOwner(key.Key) == _name) {
                    // The process may have died with changes that nobody knows
                    key.Value = _storage->GetValue(std::get<ident_t>(key.Key)).value_or(0);
                }
            }

            GiveBackAll();

            for (size_t i {0}; i < COMMON_KEYS; i++) {
                if (_random.next_below(2) == 0) {
                    TryToClaim(_network->Keys[i], _left);
                }
            }
        }

        void RunThreads(size_t steps)
        {
            vector<thread> threads {};

            for (size_t i {0}; i < THREADS; i++) {
                threads.emplace_back(run_thread("NodeThread", [this, slot = _index * THREADS + i, seed = _random.next(), steps]() { Work(_network->LastParts[slot], random_generator {seed}, steps); }));
            }

            for (thread& worker : threads) {
                worker.join();
            }
        }

        void EndLife()
        {
            if (_node.IsCutOff() || _random.next_below(3) == 0) {
                _node.Kill();
                return;
            }

            GiveBackAll();
            _node.Stop();
            _node.Close();
        }

        // Before the node does it, so whoever is faster than the node is not taken for a second holder
        void GiveBackAll()
        {
            for (ptr<WatchedKey> key : _left) {
                --key->Holders;
            }

            _left.clear();
        }

        void Work(std::atomic_size_t& last_part, random_generator random, size_t steps) noexcept
        {
            safe_call([&]() {
                vector<ptr<WatchedKey>> held {};
                nptr<WatchedKey> own_part {};

                for (size_t step {0}; step < steps && !_node.IsCutOff(); step++) {
                    uint32_t action {random.next_below(8)};

                    if (action < 2) {
                        UseOwnPart(own_part, last_part, random);
                    }
                    else if (action < 4 || held.empty()) {
                        bool wants_new_part {random.next_below(3) == 0};
                        TryToClaim(_network->Keys[wants_new_part ? _network->LastParts[random.next_below(NODES * THREADS)].load() : random.next_below(COMMON_KEYS)], held);
                    }
                    else {
                        size_t index {random.next_below(numeric_cast<uint32_t>(held.size()))};

                        if (action < 5) {
                            Change(*held[index], random);
                        }
                        else {
                            ptr<WatchedKey> key {held[index]};
                            held.erase(held.begin() + numeric_cast<ptrdiff_t>(index));
                            GiveBack(*key, random);
                        }
                    }
                }

                if (own_part) {
                    held.emplace_back(own_part.as_ptr());
                }

                scoped_lock locker {_leftLocker};

                _left.insert(_left.end(), held.begin(), held.end());
            });
        }

        // Creates a part and changes it for a while. Then others can have it, or it is gone, and its id does not come back
        void UseOwnPart(nptr<WatchedKey>& own_part, std::atomic_size_t& last_part, random_generator& random)
        {
            if (own_part && random.next_below(8) != 0) {
                Change(*own_part, random);
            }
            else if (own_part) {
                if (random.next_below(2) == 0) {
                    _node.Db().Delete(_storage->GetRoots(), std::get<ident_t>(own_part->Key));
                    own_part->Value = 0;
                }

                GiveBack(*own_part, random);
                own_part = nullptr;
            }
            else if (size_t index {_network->UsedKeys++}; index < _network->Keys.size()) {
                WatchedKey& key {_network->Keys[index]};
                CheckWatched(*_network, ++key.Holders == 1, "A new part has another holder");
                key.Value = 1;
                _node.CreatePart(std::get<ident_t>(key.Key), 1);
                own_part = &key;
                last_part = index;
            }
        }

        // The last change is still in the queue then
        void GiveBack(WatchedKey& key, random_generator& random)
        {
            Change(key, random);
            --key.Holders;
            _node.Release(key.Key);
        }

        void Change(WatchedKey& key, random_generator& random)
        {
            // A role has no record, and neither has a part that was destroyed before the claim
            if (key.Value != 0) {
                int64_t value {1 + random.next_below(1000000)};
                key.Value = value;
                _node.WriteValue(std::get<ident_t>(key.Key), value);
            }
        }

        void TryToClaim(WatchedKey& key, vector<ptr<WatchedKey>>& held)
        {
            NodeClaimResult result {_node.Claim(key.Key)};

            switch (result.Status) {
            case NodeClaimStatus::Owned:
                CheckWatched(*_network, ++key.Holders == 1, "A key has two holders");
                CheckLastValue(key);
                held.emplace_back(&key);
                break;
            case NodeClaimStatus::OtherOwner:
                CheckWatched(*_network, result.Owner != _name, "A node waits for itself");
                break;
            case NodeClaimStatus::NotFound:
                CheckWatched(*_network, !key.IsCommon, "A part that exists is not found");
                break;
            case NodeClaimStatus::AlreadyHeld:
            case NodeClaimStatus::Failed:
                break;
            default:
                CheckWatched(*_network, false, strex("A claim has the answer {}", static_cast<int32_t>(result.Status)));
                break;
            }
        }

        void CheckLastValue(const WatchedKey& key)
        {
            if (!std::holds_alternative<ident_t>(key.Key)) {
                return;
            }

            // A storage without answers comes back, or the process dies
            optional<int64_t> value {};
            bool has_answer {WaitUntil([&]() -> bool {
                string error {CatchError([&]() { value = _node.ReadValue(std::get<ident_t>(key.Key)); })};
                CheckWatched(*_network, error.empty() || error.find(NO_STORAGE) != string::npos, error);
                return value || _node.IsCutOff();
            })};
            CheckWatched(*_network, has_answer, "A storage does not come back");
            CheckWatched(*_network, !value || *value == key.Value, "A holder does not read the last value");
        }

        ptr<TestStorage> _storage;
        ptr<WatchedNetwork> _network;
        size_t _index;
        string _name;
        std::atomic_bool _hasFaults {true};
        mutex _fateLocker {};
        TestNode _node;
        random_generator _random;
        random_generator _fateRandom FO_TSA_GUARDED_BY(_fateLocker);
        mutex _leftLocker {};
        vector<ptr<WatchedKey>> _left {}; // Held at the end of the last life
    };

    void FightForParts(uint64_t seed, size_t lives, size_t steps)
    {
        CAPTURE(seed);

        Reports reports {};
        TestStorage storage {};
        WatchedNetwork network {};

        // A thread needs more than thirty steps for a part of its own on average
        size_t new_parts {lives * NODES * THREADS * steps / 20};

        for (size_t i {0}; i < COMMON_KEYS + new_parts; i++) {
            WatchedKey& key {network.Keys.emplace_back()};
            key.Key = ident_t {numeric_cast<int64_t>(i + 1)};
            key.IsCommon = i < COMMON_KEYS;

            if (i + 1 == COMMON_KEYS) {
                key.Key = string(ROLE);
            }
            else if (key.IsCommon) {
                key.Value = 1;
                storage.AddPart(std::get<ident_t>(key.Key), 1);
            }
        }

        {
            deque<NodeLives> nodes {};
            vector<thread> threads {};

            for (size_t i {0}; i < NODES; i++) {
                NodeLives& node {nodes.emplace_back(&storage, &network, i, seed * 10 + i * 2)};
                threads.emplace_back(run_thread("Node", [&node, lives, steps]() { node.Live(lives, steps); }));
            }

            for (thread& node : threads) {
                node.join();
            }
            for (NodeLives& node : nodes) {
                node.EndCleanly();
            }
        }

        {
            scoped_lock locker {network.ErrorLocker};

            CHECK(network.Errors == set<string> {});
        }

        CHECK(storage.GetAllOwners().empty());
        CHECK(storage.GetPanics() == 0);

        for (size_t i {0}; i < NODES; i++) {
            CHECK_FALSE(storage.IsRunOpen(strex("Node{}", i)));
        }

        // Only the storage has failed
        vector<string> errors {reports.GetAll()};
        std::erase_if(errors, [](const string& error) { return error.find("Memory storage gives no answer") != string::npos || error.find(NO_ANSWER) != string::npos || error.find(NO_STORAGE) != string::npos; });
        CHECK(errors == vector<string> {});
    }
}

TEST_CASE("ServerNodesNeverShareAPart")
{
    FightForParts(1, 8, 500);
}

TEST_CASE("ServerNodesNeverShareAPartForLong", "[.]")
{
    for (uint64_t i {0}; i < 100; i++) {
        FightForParts(Catch::getSeed() + i, 12, 500);
    }
}

FO_END_NAMESPACE
