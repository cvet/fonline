// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "DataBase.h"
#include "NodeDirectory.h"
#include "ServerNode.h"

#if FO_WINDOWS
#include "WinApi.h"
#endif

// One node of a network as a process of its own. BuildTools/tests/test_server_node_crash.py gives it a list of commands,
// kills it and starts it again. Who has a part in memory is proved by files that the code under test does not know

FO_BEGIN_NAMESPACE

namespace
{
    template<typename T>
    auto OverrideNodeProbeSetting(const T& setting) noexcept -> ptr<T>
    {
        return const_cast<T*>(&setting);
    }

    auto GetNodeProbeParameter(const string& name) -> string
    {
#if FO_WINDOWS
        return winapi::get_environment_variable(name).value_or("");
#else
        auto value {make_nptr(std::getenv(name.c_str()))};
        return value ? string {value.get()} : string {};
#endif
    }

    auto GetNodeProbeClaimName(NodeClaimStatus status) -> string_view
    {
        switch (status) {
        case NodeClaimStatus::Failed:
            return "Failed";
        case NodeClaimStatus::Owned:
            return "Owned";
        case NodeClaimStatus::AlreadyHeld:
            return "AlreadyHeld";
        case NodeClaimStatus::Busy:
            return "Busy";
        case NodeClaimStatus::OtherOwner:
            return "OtherOwner";
        case NodeClaimStatus::NotFound:
            return "NotFound";
        case NodeClaimStatus::BrokenRecord:
            return "BrokenRecord";
        case NodeClaimStatus::RunLost:
            return "RunLost";
        case NodeClaimStatus::NoRun:
            return "NoRun";
        }

        return "?";
    }

    auto GetNodeProbeStartName(NodeStartStatus status) -> string_view
    {
        switch (status) {
        case NodeStartStatus::Failed:
            return "Failed";
        case NodeStartStatus::Admitted:
            return "Admitted";
        case NodeStartStatus::RunsElsewhere:
            return "RunsElsewhere";
        case NodeStartStatus::OlderBuild:
            return "OlderBuild";
        case NodeStartStatus::OtherBuild:
            return "OtherBuild";
        case NodeStartStatus::ForeignLog:
            return "ForeignLog";
        case NodeStartStatus::BrokenRecord:
            return "BrokenRecord";
        }

        return "?";
    }

    // The two files of a key. Whoever has it in memory keeps the first one locked and writes the second one, and the next
    // holder learns from it what the storage has to answer. Zero stands for a key without a record
    class NodeProbeKey final
    {
    public:
        explicit NodeProbeKey(fs::exclusive_file_lock lock, const string& log_path) :
            _lock {std::move(lock)}
        {
            ReadLog(log_path);

            _log.open(std::filesystem::path {fs::make_path(log_path)}, std::ios::app | std::ios::binary);
            FO_VERIFY_AND_THROW(_log.good(), "Log of a key can't be opened", log_path);

            // The last line of a killed process can be cut
            _log << '\n';
        }

        [[nodiscard]] auto IsNew() const noexcept -> bool { return _holder.empty(); }
        [[nodiscard]] auto GetValue() const noexcept -> int64_t { return _values.back(); }
        // The process and its node
        [[nodiscard]] auto GetHolder() const noexcept -> const string& { return _holder; }
        [[nodiscard]] auto GetHolderNode() const noexcept -> const string& { return _holderNode; }
        // The holder has given the key back with the last of the values
        [[nodiscard]] auto IsGiven() const noexcept -> bool { return _given; }
        [[nodiscard]] auto MayHave(int64_t value) const noexcept -> bool { return std::ranges::find(_values, value) != _values.end(); }

        [[nodiscard]] auto Describe() const -> string
        {
            string text {strex("holder {} of node {}, given {}, values", _holder, _holderNode, _given).str()};

            for (int64_t value : _values) {
                text += strex(" {}", value).str();
            }

            return text;
        }

        void Take(const string& process, const string& node)
        {
            _holder = process;
            _holderNode = node;
            _given = false;
            Write(strex("held {} {}", process, node).str());
        }

        // The storage has the value for sure, and nothing else is on its way
        void SetStored(int64_t value)
        {
            _values = {value};
            Write(strex("has {} {}", value, _lastValue).str());
        }

        // Called before the change is queued. No value comes twice, so a late write never looks like a new one
        auto PlanChange(bool remove) -> int64_t
        {
            _lastValue += remove ? 0 : 1;
            _values.emplace_back(remove ? 0 : _lastValue);
            Write(strex("next {}", _values.back()).str());
            return _values.back();
        }

        void Give()
        {
            _given = true;
            Write(strex("given {}", _values.back()).str());
        }

    private:
        void Write(string_view line)
        {
            _log << line << " .\n" << std::flush;
            FO_VERIFY_AND_THROW(_log.good(), "Log of a key can't be written", line);
        }

        void ReadLog(const string& log_path)
        {
            std::ifstream stream {std::filesystem::path {fs::make_path(log_path)}, std::ios::binary | std::ios::ate};

            if (!stream.good()) {
                return;
            }

            // A line with a stored value has everything that the lines before it say, so the end of a long log is enough
            int64_t size {numeric_cast<int64_t>(static_cast<std::streamoff>(stream.tellg()))};
            int64_t tail {4096};

            while (!ReadTail(stream, size, tail)) {
                tail *= 4;
            }
        }

        auto ReadTail(std::ifstream& stream, int64_t size, int64_t tail) -> bool
        {
            bool is_whole {tail >= size};
            string text {};
            text.resize(numeric_cast<size_t>(is_whole ? size : tail));
            stream.seekg(numeric_cast<std::streamoff>(is_whole ? 0 : size - tail));
            stream.read(text.data(), numeric_cast<std::streamsize>(text.size()));
            FO_VERIFY_AND_THROW(stream.good(), "Log of a key can't be read", size, tail);

            auto lines {strvex(text).split('\n')};
            bool has_stored_value {};
            _values = {0};
            _lastValue = 0;
            _holder.clear();
            _holderNode.clear();
            _given = false;

            for (size_t i {is_whole ? 0U : 1U}; i < lines.size(); i++) {
                auto words {strvex(lines[i]).split(' ')};

                if (words.size() < 3 || words.back() != ".") {
                    continue;
                }

                if (words[0] == "held") {
                    _holder = words[1];
                    _holderNode = words[2];
                    _given = false;
                }
                else if (words[0] == "has") {
                    _values = {strvex(words[1]).to_int64()};
                    _lastValue = strvex(words[2]).to_int64();
                    has_stored_value = true;
                }
                else if (words[0] == "next") {
                    _values.emplace_back(strvex(words[1]).to_int64());
                    _lastValue = std::max(_lastValue, _values.back());
                }
                else if (words[0] == "given") {
                    _given = true;
                }
            }

            return is_whole || (has_stored_value && !_holder.empty());
        }

        fs::exclusive_file_lock _lock;
        std::ofstream _log {};
        vector<int64_t> _values {0}; // The one that the storage surely has, then those that were queued after it
        int64_t _lastValue {};
        string _holder {};
        string _holderNode {};
        bool _given {};
    };

    class NodeProbe final
    {
    public:
        NodeProbe() :
            _process {GetNodeProbeParameter("FO_NODE_PROBE_PROCESS")},
            _name {GetNodeProbeParameter("FO_NODE_PROBE_NAME")},
            _files {GetNodeProbeParameter("FO_NODE_PROBE_FILES")},
            _isSteady {GetNodeProbeParameter("FO_NODE_PROBE_STEADY") == "1"},
            _oldWritesMark {GetNodeProbeParameter("FO_NODE_PROBE_OLD_WRITES")},
            _random {numeric_cast<uint64_t>(strvex(GetNodeProbeParameter("FO_NODE_PROBE_SEED")).to_int64())},
            _node {
                &_db,
                _collections,
                _name,
                std::chrono::milliseconds {RETRY_PERIOD},
                [this](timespan time) { return WaitOldWrites(time); },
                [](string_view message) { fatal::report_and_exit(message); },
            }
        {
            _settings.SetupDefaultSettings();
            *OverrideNodeProbeSetting(_settings.Common.UserWritablePath) = GetNodeProbeParameter("FO_NODE_PROBE_DIRECTORY");
            *OverrideNodeProbeSetting(_settings.DataBase.ReconnectRetryPeriod) = RETRY_PERIOD;
            *OverrideNodeProbeSetting(_settings.DataBase.OpLogEnabled) = _node.IsNetwork();

            _report.open(std::filesystem::path {fs::make_path(strex("{}/reports/{}.log", _files, _process).str())}, std::ios::app | std::ios::binary);
            FO_VERIFY_AND_THROW(_report.good(), "Report of the probe can't be opened", _files, _process);
        }

        NodeProbe(const NodeProbe&) = delete;
        NodeProbe(NodeProbe&&) noexcept = delete;
        auto operator=(const NodeProbe&) = delete;
        auto operator=(NodeProbe&&) noexcept = delete;
        ~NodeProbe() = default;

        void Obey(string_view command)
        {
            auto words {strvex(command).split(' ')};
            string_view name {words.front()};
            string_view argument {words.size() > 1 ? words[1] : string_view {}};

            if (name == "start") {
                Open();

                if (!_isOver) {
                    Begin(argument == "random");
                }
            }
            else if (name == "open") {
                Open();
            }
            else if (name == "begin") {
                Begin(false);
            }
            else if (name == "work") {
                Work();
            }
            else if (name == "stop") {
                Stop();
            }
            else if (name == "save") {
                SaveWhenPossible();
            }
            else if (name == "wait") {
                Report(strex("waiting {}", argument).str());
                WaitMark(argument);
            }
            else if (name == "fill") {
                Fill(strvex(argument).to_int32());
            }
            else if (name == "dump") {
                Dump(argument);
            }
            else if (name == "forge") {
                Forge(ident_t {strvex(argument).to_int64()}, words.size() > 2 ? strvex(words[2]).to_int64() : 0);
            }
            else if (name == "exit") {
                exit_app_with_code(strvex(argument).to_int32());
            }
            else {
                ObeyForKey(name, argument, words.size() > 2 ? strvex(words[2]).to_int32() : 1);
            }
        }

        // A start that was refused or has failed leaves nothing to obey for
        [[nodiscard]] auto IsOver() const noexcept -> bool { return _isOver; }

    private:
        static constexpr int32_t RETRY_PERIOD {100};
        static constexpr int32_t MAX_STORED_PARTS {6};
        static constexpr size_t MAX_HELD_KEYS {3};
        static constexpr array<string_view, 2> ROLES {"Auction", "Weather"};

        void Report(string_view text) { _report << text << " .\n" << std::flush; }

        [[noreturn]] void Break(string_view text)
        {
            Report(strex("broken {}", text).str());
            FAIL("Process " << _process << ": " << text);
        }

        auto IsPart(const DataBaseKey& key) const -> bool { return std::holds_alternative<ident_t>(key); }
        auto GetCollection(const DataBaseKey& key) const -> hstring { return IsPart(key) ? _parts : _roles; }

        // The driver marks a process after it has killed it and before it starts another one
        auto IsKilled(string_view process) const -> bool { return fs::exists(strex("{}/killed/{}", _files, process).str()); }
        auto IsAnybodyDying() const -> bool { return !std::filesystem::is_empty(std::filesystem::path {fs::make_path(strex("{}/dying", _files).str())}); }

        // From now on other nodes may get what the earlier processes of this node have held
        void MarkFreed()
        {
            std::ofstream stream {std::filesystem::path {fs::make_path(strex("{}/freed/{}.log", _files, _name).str())}, std::ios::app | std::ios::binary};
            stream << '\n' << _process << " .\n" << std::flush;
            FO_VERIFY_AND_THROW(stream.good(), "Mark of a finished start can't be written", _process);
        }

        auto IsFreed(const string& node, const string& process) const -> bool
        {
            string text {fs::read_file(strex("{}/freed/{}.log", _files, node).str()).value_or("")};
            int64_t number {strvex(process).to_int64()};

            return std::ranges::any_of(strvex(text).split('\n'), [number](string_view line) -> bool {
                auto words {strvex(line).split(' ')};
                return words.size() == 2 && words[1] == "." && strvex(words[0]).to_int64() > number;
            });
        }

        auto WaitOldWrites(timespan time) -> bool
        {
            Report(strex("waits {}", time.milliseconds()).str());

            // The driver may know better when the last one of them has its answer
            if (_oldWritesMark.empty()) {
                coarse_sleep(time.value());
            }
            else {
                WaitMark(_oldWritesMark);
            }

            return true;
        }

        void WaitMark(string_view name)
        {
            string path {strex("{}/{}", _files, name).str()};
            nanotime deadline {nanotime::now() + timespan {std::chrono::seconds {120}}};

            while (!fs::exists(path)) {
                if (nanotime::now() > deadline) {
                    Break(strex("nobody has made the file {}", name).str());
                }

                coarse_sleep(std::chrono::milliseconds {1});
            }
        }

        // The first half of a start, in the order of the server
        void Open()
        {
            RunStartStep([this]() {
                _directory.emplace(_settings.Common.UserWritablePath, _name);
                Connect();

                bool log_has_changes {_db.InitializeOpLogs()};
                int64_t build {strvex(GetNodeProbeParameter("FO_NODE_PROBE_BUILD")).to_int64()};
                NodeStartResult result {_node.OpenRun(&*_directory, build, "probe", log_has_changes)};

                if (result.Status != NodeStartStatus::Admitted) {
                    Report(strex("refused {} {}", GetNodeProbeStartName(result.Status), result.EarlierRun).str());
                    _isOver = true;
                    Stop();
                    return;
                }

                Report(strex("admitted {} {} {}", result.Run, result.Continued ? "continued" : "fresh", log_has_changes ? "log" : "nolog").str());
                _db.RestorePendingChanges();
                _isRestored = true;
            });
        }

        // The second half, after the world is in memory
        void Begin(bool load_something)
        {
            RunStartStep([this, load_something]() {
                if (load_something) {
                    LoadSomething();
                }

                _db.StartCommitChanges();
                _commitsStarted = true;

                if (!_db.WaitCommitChanges()) {
                    throw DataBaseException("Storage has not taken the changes of the start");
                }

                MarkFreed();
                _node.ReleaseUnused();
                Report("started");
            });
        }

        template<typename T>
        void RunStartStep(const T& step)
        {
            try {
                step();
            }
            catch (const std::exception& ex) {
                Report(strex("failed {}", strex(ex.what()).replace("\n", " ").str()).str());
                _isOver = true;

                // The storage never gets what was queued, so the values are those of a killed process
                if (_isRestored && !_commitsStarted) {
                    FO_VERIFY_AND_THROW(fs::write_file(strex("{}/killed/{}", _files, _process).str(), string_view {"failed start"}), "Process can't be marked", _process);
                    _db.ClearChanges();
                }

                Stop();
            }
        }

        void Connect()
        {
            DataBaseCollectionSchemas collections {
                {_parts, DataBaseKeyType::IntId},
                {_roles, DataBaseKeyType::String},
                {_filler, DataBaseKeyType::IntId},
                {_collections.Network, DataBaseKeyType::String},
                {_collections.Parts, DataBaseKeyType::IntId},
                {_collections.Roles, DataBaseKeyType::String},
                {_collections.Counters, DataBaseKeyType::String},
            };

            _db = ConnectToDataBase(&_settings, GetNodeProbeParameter("FO_NODE_PROBE_CONNECTION"), collections, [this]() {
                Report("broken the storage panics");
                fatal::report_and_exit("The storage panics");
            });

            if (!_db.IsShared()) {
                Break("the storage is not shared");
            }
        }

        void Stop()
        {
            // The world leaves the memory without a release of its own, everything goes back with the end of the run
            for (NodeProbeKey& files : _held | std::views::values) {
                files.Give();
            }

            _held.clear();

            bool all_saved {_isRestored};

            if (_commitsStarted) {
                _commitsStarted = false;
                all_saved = _db.WaitCommitChanges();
            }

            if (all_saved) {
                MarkFreed();
            }

            _node.Stop(all_saved);
            Report(strex("stopped {}", all_saved ? "saved" : "unsaved").str());
        }

        void Work()
        {
            string stop_path {strex("{}/stop/{}", _files, _process).str()};

            while (!fs::exists(stop_path)) {
                try {
                    MakeStep();
                }
                catch (const DataBaseException& ex) {
                    if (_isSteady) {
                        Break(ex.what());
                    }

                    // The storage is away
                    coarse_sleep(std::chrono::milliseconds {5});
                }
            }

            // The last values of everything that is held wait in a long queue when the run ends
            Fill(numeric_cast<int32_t>(_random.next_below(5000)));

            for (const DataBaseKey& key : _held | std::views::keys) {
                Change(key, 1);
            }
        }

        void MakeStep()
        {
            uint32_t roll {_random.next_below(100)};

            if (roll < 30) {
                ClaimSomething();
            }
            else if (roll < 50) {
                if (auto key {ChooseHeldKey()}) {
                    Release(*key);
                }
            }
            else if (roll < 80) {
                // Nothing is added to a queue that is long already or waits for its storage
                if (DataBaseQueueState queue {_db.GetQueueState()}; queue.PendingChanges < 100 && queue.LoggedChanges == 0 && _random.next_below(20) == 0) {
                    Fill(numeric_cast<int32_t>(_random.next_below(500)));
                }
                if (auto key {ChooseHeldKey()}) {
                    Change(*key, _random.next_below(3) + 1);
                }
            }
            else if (roll < 90) {
                if (Save() && nanotime::now() > _nextNews) {
                    Report("saves");
                    _nextNews = nanotime::now() + timespan {std::chrono::milliseconds {50}};
                }
            }
            else if (roll < 96) {
                if (numeric_cast<int32_t>(_db.GetAllIntIds(_parts).size()) < MAX_STORED_PARTS) {
                    Create(MakeOwnId(++_createdParts));
                }
            }
            else {
                if (auto key {ChooseHeldKey()}; key && IsPart(*key)) {
                    Destroy(*key, _random.next_below(2) == 0);
                }
            }
        }

        // What a server does with its world before the commits begin
        void LoadSomething()
        {
            // Without a claim everything that the earlier process has held goes to whoever wants it
            uint32_t claims {_random.next_below(2) * _random.next_below(5)};

            for (uint32_t i {0}; i < claims; i++) {
                ClaimSomething();

                if (auto key {ChooseHeldKey()}; key && _random.next_below(2) == 0) {
                    Change(*key, 1);
                }
            }

            // A world does not load at once, and until then nobody may get what this node has held before
            coarse_sleep(std::chrono::milliseconds {_random.next_below(20)});
        }

        void ClaimSomething()
        {
            // An id is claimed only after it was found in a record
            vector<DataBaseKey> keys {_db.GetAllIds(_parts)};

            for (string_view role : ROLES) {
                keys.emplace_back(string(role));
            }

            std::erase_if(keys, [this](const DataBaseKey& key) { return _held.contains(key); });
            std::ranges::sort(keys, std::less<>());

            if (!keys.empty() && _held.size() < MAX_HELD_KEYS) {
                (void)Claim(keys[_random.next_below(numeric_cast<uint32_t>(keys.size()))]);
            }
        }

        auto ChooseHeldKey() -> optional<DataBaseKey>
        {
            if (_held.empty()) {
                return std::nullopt;
            }

            return std::next(_held.begin(), _random.next_below(numeric_cast<uint32_t>(_held.size())))->first;
        }

        void ObeyForKey(string_view name, string_view argument, int32_t times)
        {
            FO_VERIFY_AND_THROW(!argument.empty(), "Unknown command of the probe", name);

            bool is_part {argument.find_first_not_of("0123456789") == string_view::npos};
            DataBaseKey key {is_part ? DataBaseKey {ident_t {strvex(argument).to_int64()}} : DataBaseKey {string(argument)}};
            string result {"done"};

            if (name == "new") {
                Create(std::get<ident_t>(key));
            }
            else if (name == "claim") {
                result = Claim(key);
            }
            else if (name == "take") {
                result = ClaimWhenFree(key);
            }
            else if (name == "race") {
                Race(key, times);
            }
            else if (name == "change") {
                Change(key, numeric_cast<uint32_t>(times));
            }
            else if (name == "release") {
                Release(key);
            }
            else if (name == "destroy") {
                Destroy(key, false);
            }
            else {
                FO_VERIFY_AND_THROW(false, "Unknown command of the probe", name, argument);
            }

            Report(strex("{} {} {}", name, argument, result).str());
        }

        // An id that no other process has ever had
        auto MakeOwnId(int64_t number) const -> ident_t
        {
            constexpr int64_t IDS_OF_A_PROCESS {1000000};
            return ident_t {strvex(_process).to_int64() * IDS_OF_A_PROCESS + number};
        }

        auto OpenKey(const DataBaseKey& key) -> NodeProbeKey
        {
            string path {strex("{}/keys/{}{}", _files, IsPart(key) ? "" : "role-", key).str()};
            nanotime deadline {nanotime::now() + timespan {std::chrono::seconds {30}}};

            while (true) {
                // The system frees the files of a killed process at the very end, so only such a process is no second holder
                bool anybody_is_dying {IsAnybodyDying()};
                fs::exclusive_file_lock lock {fs::try_lock_file(strex("{}.lock", path).str())};

                if (lock.owns_lock()) {
                    return NodeProbeKey {std::move(lock), strex("{}.log", path).str()};
                }

                if (!anybody_is_dying || nanotime::now() > deadline) {
                    Break(strex("{} is in the memory of another process", key).str());
                }

                coarse_sleep(std::chrono::milliseconds {1});
            }
        }

        auto Claim(const DataBaseKey& key) -> string
        {
            NodeClaimResult result {IsPart(key) ? _node.ClaimPart(_parts, std::get<ident_t>(key)) : _node.ClaimRole(std::get<string>(key))};

            if (result.Status == NodeClaimStatus::Owned) {
                return Load(key);
            }

            bool is_expected {result.Status == NodeClaimStatus::OtherOwner || (result.Status == NodeClaimStatus::NotFound && IsPart(key)) || (result.Status == NodeClaimStatus::Failed && !_isSteady)};

            if (!is_expected) {
                Break(strex("claim of {} answers {}", key, GetNodeProbeClaimName(result.Status)).str());
            }

            return strex("{} {}", GetNodeProbeClaimName(result.Status), result.Owner).trim().str();
        }

        // The owner gives the key back on a thread of its own, so the first answers may still name it
        auto ClaimWhenFree(const DataBaseKey& key) -> string
        {
            nanotime deadline {nanotime::now() + timespan {std::chrono::seconds {60}}};
            string result {Claim(key)};

            while (strvex(result).starts_with("OtherOwner") && nanotime::now() < deadline) {
                coarse_sleep(std::chrono::milliseconds {5});
                result = Claim(key);
            }

            return result;
        }

        // Has the key for a moment only, again and again, while others want it too
        void Race(const DataBaseKey& key, int32_t times)
        {
            nanotime deadline {nanotime::now() + timespan {std::chrono::seconds {90}}};

            for (int32_t i {0}; i < times;) {
                if (nanotime::now() > deadline) {
                    Break(strex("{} was held only {} times", key, i).str());
                }

                // Until the release is sent, the next claim of this node would take the key back
                if (_node.GetStatus().Keys.WaitingReleases != 0 || !strvex(Claim(key)).starts_with("Owned")) {
                    continue;
                }

                Change(key, 1);
                Release(key);
                i++;
            }
        }

        auto Load(const DataBaseKey& key) -> string
        {
            optional<NodeProbeKey> files {OpenKey(key)};
            int64_t value {};

            try {
                value = ReadValue(key);
            }
            catch (const DataBaseException&) {
                // The load has failed, so the files stay as the earlier holder has left them
                files.reset();
                GiveBack(key);
                throw;
            }

            CheckLoadedValue(key, *files, value);

            bool was_own {files->GetHolder() == _process};
            files->Take(_process, _name);

            // The claim has saved everything before it. A key taken back within this process may still wait for its changes
            if (!was_own) {
                files->SetStored(value);
            }

            // The claim of an earlier run counts even for a part whose first record was never stored
            if (IsPart(key) && value == 0) {
                files->Give();
                files.reset();
                GiveBack(key);
                return "Owned nothing";
            }

            _held.emplace(key, std::move(*files));
            return strex("Owned {}", value).str();
        }

        void CheckLoadedValue(const DataBaseKey& key, const NodeProbeKey& files, int64_t value)
        {
            if (files.IsNew()) {
                if (IsPart(key) || value != 0) {
                    Break(strex("{} has the value {}, but nobody has made it", key, value).str());
                }

                return;
            }

            bool is_killed {files.GetHolder() != _process && IsKilled(files.GetHolder())};

            if (!files.IsGiven() && !is_killed) {
                Break(strex("{} was not given back by a process that lives: {}", key, files.Describe()).str());
            }

            // Its changes may be in a recovery log or still on their way, so the next start of its node comes first
            if (!files.IsGiven() && files.GetHolderNode() != _name && !IsFreed(files.GetHolderNode(), files.GetHolder())) {
                Break(strex("{} belongs to a node that has not started again: {}", key, files.Describe()).str());
            }

            // A killed process takes its queue with it, everybody else has saved the last value before the claim went back
            if (is_killed ? !files.MayHave(value) : value != files.GetValue()) {
                Break(strex("{} has the value {}, but its last holder was {}: {}", key, value, is_killed ? "killed" : "not killed", files.Describe()).str());
            }
        }

        auto ReadValue(const DataBaseKey& key) const -> int64_t
        {
            AnyData::Document doc {_db.Get(GetCollection(key), key)};

            return doc.Empty() ? 0 : doc["Value"].AsInt64();
        }

        void Create(ident_t id)
        {
            DataBaseKey key {id};
            NodeProbeKey files {OpenKey(key)};
            FO_VERIFY_AND_THROW(files.IsNew(), "New part has the id of another one", id);

            files.Take(_process, _name);
            files.SetStored(0);

            AnyData::Document doc {};
            doc.Assign("Value", files.PlanChange(false));
            _node.RegisterPart(id);
            _db.Insert(_parts, key, doc);
            _held.emplace(key, std::move(files));
        }

        void Change(const DataBaseKey& key, uint32_t times)
        {
            NodeProbeKey& files {_held.at(key)};

            for (uint32_t i {0}; i < times; i++) {
                bool has_record {files.GetValue() != 0};
                AnyData::Document doc {};
                doc.Assign("Value", files.PlanChange(false));

                if (has_record) {
                    _db.UpdateFields(GetCollection(key), key, doc);
                }
                else {
                    _db.Insert(GetCollection(key), key, doc);
                }
            }
        }

        // Changes of other records make the queue long, so everything after them reaches the storage late
        void Fill(int32_t changes)
        {
            constexpr int64_t RECORDS {8};

            for (int32_t i {0}; i < changes; i++) {
                AnyData::Document doc {};
                doc.Assign("Value", ++_fillerValue);

                // No id comes twice, and no other process has them, so nobody has to claim these records
                DataBaseKey key {MakeOwnId(_fillerValue <= RECORDS ? _fillerValue : _fillerValue % RECORDS + 1)};

                if (_fillerValue <= RECORDS) {
                    _db.Insert(_filler, key, doc);
                }
                else {
                    _db.UpdateFields(_filler, key, doc);
                }
            }
        }

        void Destroy(const DataBaseKey& key, bool save)
        {
            (void)_held.at(key).PlanChange(true);
            _db.Delete(_parts, key);

            if (save) {
                (void)Save();
            }

            Release(key);
        }

        void Release(const DataBaseKey& key)
        {
            _held.at(key).Give();
            // The files are free before the claim goes back, because from then on somebody else may take them
            _held.erase(key);
            GiveBack(key);
        }

        void GiveBack(const DataBaseKey& key)
        {
            if (IsPart(key)) {
                _node.ReleasePart(std::get<ident_t>(key));
            }
            else {
                _node.ReleaseRole(std::get<string>(key));
            }
        }

        // A storage that has gone comes back some time
        void SaveWhenPossible()
        {
            nanotime deadline {nanotime::now() + timespan {std::chrono::seconds {60}}};
            bool saved {Save()};

            while (!saved && nanotime::now() < deadline) {
                coarse_sleep(std::chrono::milliseconds {5});
                saved = Save();
            }

            Report(strex("save {}", saved).str());
        }

        // The storage confirms everything, and what it has is what this process has in memory
        auto Save() -> bool
        {
            if (!_db.WaitCommitChanges()) {
                if (_isSteady) {
                    Break("the storage has not taken the changes");
                }

                return false;
            }

            for (NodeProbeKey& files : _held | std::views::values) {
                files.SetStored(files.GetValue());
            }

            for (const auto& [key, files] : _held) {
                if (int64_t stored {ReadValue(key)}; stored != files.GetValue()) {
                    Break(strex("{} has the value {}, but its holder has saved {}", key, stored, files.GetValue()).str());
                }

                CheckClaim(key);
            }

            return true;
        }

        // Reads the records as any other process sees them
        void CheckClaim(const DataBaseKey& key)
        {
            int64_t run {_node.GetStatus().Run};
            AnyData::Document claim {_db.Get(IsPart(key) ? _collections.Parts : _collections.Roles, key)};
            bool is_own {!claim.Empty() && claim["Node"].AsString() == _name && claim["Run"].AsInt64() == run};

            if (!is_own) {
                Break(strex("{} is held by run {}, but its claim names {}", key, run, claim.Empty() ? string {"nobody"} : strex("{} {}", claim["Node"].AsString(), claim["Run"].AsInt64()).str()).str());
            }

            AnyData::Document network {_db.Get(_collections.Network, string {"Network"})};
            auto field {[this](string_view field_name) -> string { return strex("{}/{}", _name, field_name).str(); }};

            if (network.Empty() || network[field("State")].AsString() != "Open" || network[field("Run")].AsInt64() != run || network[field("ClaimsFrom")].AsInt64() > run) {
                Break(strex("{} is held by run {}, but the network does not know this run", key, run).str());
            }
        }

        // Somebody who knows nothing about the nodes gives a part another record, or takes it away
        void Forge(ident_t id, int64_t value)
        {
            Connect();
            _db.StartCommitChanges();

            if (value != 0) {
                AnyData::Document doc {};
                doc.Assign("Value", value);
                _db.Insert(_parts, id, doc);
            }
            else {
                _db.Delete(_parts, id);
            }

            FO_VERIFY_AND_THROW(_db.WaitCommitChanges(), "Record can't be forged", id);
        }

        // Every record of the network and of the parts, one line of JSON for each
        void Dump(string_view name)
        {
            Connect();

            string text {};
            auto add_records {[this, &text](hstring collection) {
                for (const DataBaseKey& key : _db.GetAllIds(collection)) {
                    AnyData::Document doc {_db.Get(collection, key)};
                    text += strex(R"({{"collection":"{}","key":"{}","fields":{{)", collection, key).str();
                    string_view separator {""};

                    for (auto&& [field, value] : doc) {
                        bool is_text {value.Type() == AnyData::ValueType::String};
                        text += is_text ? strex(R"({}"{}":"{}")", separator, field, value.AsString()).str() : strex(R"({}"{}":{})", separator, field, value.AsInt64()).str();
                        separator = ",";
                    }

                    text += "}}\n";
                }
            }};

            add_records(_collections.Network);
            add_records(_collections.Parts);
            add_records(_collections.Roles);
            add_records(_collections.Counters);
            add_records(_parts);
            add_records(_roles);
            FO_VERIFY_AND_THROW(fs::write_file(strex("{}/{}", _files, name).str(), string_view {text}), "Records can't be written", name);
        }

        string _process;
        string _name;
        string _files;
        bool _isSteady; // The storage never goes away, so every failure is a fault
        string _oldWritesMark;
        random_generator _random;
        std::ofstream _report {};
        GlobalSettings _settings {false};
        hash_storage _hashes {};
        hstring _parts {_hashes.to_hashed_string("probe_parts")};
        hstring _roles {_hashes.to_hashed_string("probe_roles")};
        hstring _filler {_hashes.to_hashed_string("probe_filler")};
        NodeCollections _collections {
            .Network = _hashes.to_hashed_string("NetworkState"),
            .Parts = _hashes.to_hashed_string("NetworkParts"),
            .Roles = _hashes.to_hashed_string("NetworkRoles"),
            .Counters = _hashes.to_hashed_string("NetworkCounters"),
        };
        optional<NodeDirectory> _directory {}; // Locked as long as this process may touch the database, as in the server
        DataBase _db {};
        ServerNode _node;
        map<DataBaseKey, NodeProbeKey> _held {};
        bool _isRestored {};
        bool _commitsStarted {};
        bool _isOver {};
        int64_t _createdParts {};
        int64_t _fillerValue {};
        nanotime _nextNews {}; // The driver only wants to know that the work goes on
    };
}

TEST_CASE("ServerNodeCrashProcessProbe", "[.process]")
{
    string commands {GetNodeProbeParameter("FO_NODE_PROBE_COMMANDS")};

    if (commands.empty()) {
        SKIP("Only the driver of the crash test starts this process");
    }

    // The system gives the memory back before it frees the files of a killed process, so this one needs longer to die
    int64_t ballast_size {strvex(GetNodeProbeParameter("FO_NODE_PROBE_BALLAST")).to_int64()};
    vector<uint8_t> ballast {vector<uint8_t>(numeric_cast<size_t>(ballast_size * 1024 * 1024), uint8_t {1})};
    NodeProbe probe {};

    for (string_view command : strvex(commands).split(';')) {
        probe.Obey(strvex(command).trim());

        if (probe.IsOver()) {
            break;
        }
    }

    CHECK(ballast.size() == numeric_cast<size_t>(ballast_size * 1024 * 1024));
}

FO_END_NAMESPACE
