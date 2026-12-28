// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Test_ServerNetworkHelpers.h"

FO_BEGIN_NAMESPACE

using namespace ServerNetworkTests;

namespace
{
    // Several nodes play one world by chance, and the test keeps its own account of it. Every answer and every step is told
    // before it happens, and after each one the memory of all nodes and all records have to agree with the account
    class RandomWorld final
    {
    public:
        RandomWorld(uint64_t seed, vector<string> names) :
            _random {seed},
            _names {std::move(names)}
        {
        }

        RandomWorld(const RandomWorld&) = delete;
        RandomWorld(RandomWorld&&) noexcept = delete;
        auto operator=(const RandomWorld&) = delete;
        auto operator=(RandomWorld&&) noexcept = delete;
        ~RandomWorld() = default;

        void Play(int32_t steps)
        {
            StartNode(_names.front());

            for (int32_t step {0}; step < steps; step++) {
                MakeStep();
                INFO(DescribeSteps());
                CheckWorld();
            }

            // Whatever has happened, the next server finds everything that was written last
            for (const string& name : GetRunningNodes()) {
                StopNode(name);
            }

            INFO(DescribeSteps());
            CheckWorld();

            for (const string& name : _names) {
                StartNode(name);
                StopNode(name);
            }

            CHECK(_network.IsNobodyLeft());
            StartNode(_names.front(), true);

            for (ident_t cr_id : GetKeys(_critters)) {
                if (_critters.at(cr_id).Node.empty()) {
                    AskForCritter(_names.front(), cr_id, false);
                }
            }
            for (ident_t player_id : GetKeys(_players)) {
                AskForPlayer(_names.front(), player_id);
            }

            CheckWorld();
        }

    private:
        struct KnownLocation
        {
            vector<ident_t> MapIds {};
            string Node {}; // Has it in its memory, nobody when empty
            bool IsStored {};
        };

        struct KnownCritter
        {
            ident_t CoinId {};
            ident_t MapId {}; // Zero on the global map, and for a record that no location brings
            ident_t PlayerId {};
            string Node {};
            int32_t Value {};
            bool IsStored {};
            bool IsExplicit {};
            bool IsForPlayer {};
        };

        struct KnownPlayer
        {
            string Node {};
            ident_t Value {}; // The critter that he has had last
        };

        // How the storage behaves during a step
        enum class Trouble : uint8_t
        {
            None,
            LostRequest,
            LostAnswer,
        };

        template<typename T>
        [[nodiscard]] static auto GetKeys(const map<ident_t, T>& values) -> vector<ident_t>
        {
            vector<ident_t> ids {};

            for (ident_t id : values | std::views::keys) {
                ids.emplace_back(id);
            }

            return ids;
        }

        [[nodiscard]] auto Pick(int32_t count) -> int32_t { return numeric_cast<int32_t>(_random.next_below(numeric_cast<uint32_t>(count))); }
        [[nodiscard]] auto PickChance(int32_t percent) -> bool { return Pick(100) < percent; }

        template<typename T>
        [[nodiscard]] auto PickOne(const vector<T>& values) -> T
        {
            return values[numeric_cast<size_t>(Pick(numeric_cast<int32_t>(values.size())))];
        }

        [[nodiscard]] auto GetRunningNodes() -> vector<string>
        {
            vector<string> names {};

            for (const string& name : _names) {
                if (_network.IsRunning(name)) {
                    names.emplace_back(name);
                }
            }

            return names;
        }

        [[nodiscard]] auto GetLocationOfMap(ident_t map_id) const -> ident_t
        {
            for (const auto& [loc_id, loc] : _locations) {
                if (vec_exists(loc.MapIds, map_id)) {
                    return loc_id;
                }
            }

            return {};
        }

        [[nodiscard]] auto IsStoredMap(ident_t map_id) const -> bool
        {
            ident_t loc_id {GetLocationOfMap(map_id)};
            return loc_id && _locations.at(loc_id).IsStored;
        }

        // Comes back with its location and not alone
        [[nodiscard]] auto IsContent(const KnownCritter& cr) const -> bool { return cr.IsStored && !cr.IsForPlayer && IsStoredMap(cr.MapId); }

        [[nodiscard]] auto GetCrittersOf(ident_t loc_id) const -> vector<ident_t>
        {
            vector<ident_t> cr_ids {};

            for (const auto& [cr_id, cr] : _critters) {
                if (cr.MapId && GetLocationOfMap(cr.MapId) == loc_id) {
                    cr_ids.emplace_back(cr_id);
                }
            }

            return cr_ids;
        }

        // In the memory of the node, for all of them that the condition allows
        template<typename T, typename Condition>
        [[nodiscard]] static auto GetLoaded(const map<ident_t, T>& values, string_view name, Condition&& condition) -> vector<ident_t>
        {
            vector<ident_t> ids {};

            for (const auto& [id, value] : values) {
                if (value.Node == name && condition(value)) {
                    ids.emplace_back(id);
                }
            }

            return ids;
        }

        // The global map is one of them
        [[nodiscard]] auto PickMap(string_view name) -> ident_t
        {
            vector<ident_t> map_ids {ident_t {}};

            for (const auto& loc : _locations | std::views::values) {
                if (loc.Node == name) {
                    map_ids.insert(map_ids.end(), loc.MapIds.begin(), loc.MapIds.end());
                }
            }

            return PickOne(map_ids);
        }

        // A location that has lost its record keeps its claim until it leaves the memory, so the others hear about the owner first
        [[nodiscard]] auto TellAnswerForLocation(string_view name, ident_t loc_id) const -> OwnershipResult
        {
            auto it {_locations.find(loc_id)};

            if (it != _locations.end() && it->second.Node == name) {
                return OwnershipResult::AlreadyLoaded;
            }
            if (!_network.GetPartOwner(loc_id).empty()) {
                return OwnershipResult::OtherNode;
            }

            return it != _locations.end() && it->second.IsStored ? OwnershipResult::Granted : OwnershipResult::NotFound;
        }

        // The record comes before the owner here, because it may say that a location brings the critter
        [[nodiscard]] auto TellAnswerForCritter(string_view name, ident_t cr_id) const -> OwnershipResult
        {
            auto it {_critters.find(cr_id)};

            if (it != _critters.end() && it->second.Node == name) {
                return OwnershipResult::AlreadyLoaded;
            }
            if (it == _critters.end() || !it->second.IsStored) {
                return OwnershipResult::NotFound;
            }
            if (IsContent(it->second)) {
                return OwnershipResult::Rejected;
            }

            return _network.GetPartOwner(cr_id).empty() ? OwnershipResult::Granted : OwnershipResult::OtherNode;
        }

        [[nodiscard]] auto DescribeSteps() const -> string { return strex("\n").join(_steps); }

        void Note(string step) { _steps.emplace_back(std::move(step)); }

        // Runs what a step does on its node. Returns false when the storage was in the way, and then nothing has happened
        template<typename Step>
        auto Act(string_view name, Step&& step) -> bool
        {
            auto engine {_network.GetEngine(name)};

            try {
                RunCovered(engine, [&]() { step(engine); });
                return true;
            }
            catch (const EntityManagerException& ex) {
                INFO(DescribeSteps());
                INFO(ex.what());
                REQUIRE(_trouble != Trouble::None);
                REQUIRE(ex.message() == "Critter can't leave its location, its claim is refused");
                Note("  the claim is refused");
                return false;
            }
        }

        // Compares an answer with the told one. Returns true when the node has got what it asked for
        auto TakeAnswer(OwnershipResult answer, OwnershipResult told_answer) -> bool
        {
            INFO(DescribeSteps());

            if (_trouble != Trouble::None && answer == OwnershipResult::Unavailable) {
                Note("  the storage gives no answer");
                return false;
            }

            REQUIRE(answer == told_answer);
            return answer == OwnershipResult::Granted;
        }

        void MakeStep()
        {
            vector<string> names {GetRunningNodes()};

            if (names.empty() || PickChance(8)) {
                ChangeNodes(names);
                return;
            }

            string name {PickOne(names)};

            // A dead node goes on for a step, and nobody will ever hear of it
            if (PickChance(4)) {
                KillNodeAfterStep(name);
                return;
            }

            if (PickChance(12)) {
                BeginTrouble(name);
            }

            MakeWorldStep(name);

            if (_trouble != Trouble::None) {
                EndTrouble(name);
            }
        }

        void ChangeNodes(const vector<string>& running_names)
        {
            vector<string> stopped_names {};

            for (const string& name : _names) {
                if (!vec_exists(running_names, name)) {
                    stopped_names.emplace_back(name);
                }
            }

            if (running_names.empty() || (!stopped_names.empty() && PickChance(60))) {
                StartNode(PickOne(stopped_names));
            }
            else if (PickChance(50)) {
                StopNode(PickOne(running_names));
            }
            else {
                KillNode(PickOne(running_names));
            }
        }

        void MakeWorldStep(const string& name)
        {
            // Not every step finds something to do
            for (bool is_made {}; !is_made;) {
                switch (Pick(20)) {
                case 0:
                    is_made = CreateLocation(name);
                    break;
                case 1:
                case 2:
                    is_made = CreateCritter(name);
                    break;
                case 3:
                case 4:
                    is_made = !_locationIds.empty() && AskForLocation(name, PickOne(_locationIds));
                    break;
                case 5:
                case 6:
                    is_made = !_critterIds.empty() && AskForCritter(name, PickOne(_critterIds), PickChance(30));
                    break;
                case 7:
                case 8:
                    is_made = AskEverywhere();
                    break;
                case 9:
                case 10:
                    is_made = UnloadLocation(name);
                    break;
                case 11:
                    is_made = UnloadCritter(name);
                    break;
                case 12:
                    is_made = PickChance(40) && DestroyLocation(name);
                    break;
                case 13:
                    is_made = PickChance(40) && DestroyCritter(name);
                    break;
                case 14:
                case 15:
                    is_made = MoveCritter(name);
                    break;
                case 16:
                    is_made = ChangeLocationPersistence(name);
                    break;
                case 17:
                    is_made = ChangeCritterPersistence(name);
                    break;
                case 18:
                    is_made = WriteValue(name);
                    break;
                default:
                    is_made = MakePlayerStep(name);
                    break;
                }
            }
        }

        auto MakePlayerStep(const string& name) -> bool
        {
            switch (Pick(6)) {
            case 0:
                return _players.size() < 4 && CreatePlayer(name);
            case 1:
            case 2:
                return !_players.empty() && AskForPlayer(name, PickOne(GetKeys(_players)));
            case 3:
                return Logout(name);
            case 4:
                return ChangePlayerMark(name);
            default:
                return SwitchCritter(name);
            }
        }

        // One of the next changes of the node, or the answer to it, gets lost
        void BeginTrouble(const string& name)
        {
            _trouble = PickChance(50) ? Trouble::LostRequest : Trouble::LostAnswer;
            int32_t number {Pick(6)};
            Note(strex("{} has trouble with change {}, {} is lost", name, number, _trouble == Trouble::LostRequest ? "it" : "the answer").str());
            auto fate {_trouble == Trouble::LostRequest ? DataBaseMemory::WriteFate::Fail : DataBaseMemory::WriteFate::LoseAnswer};
            _network.SetWriteHook(name, [changes_left = safe_alloc::make_shared<std::atomic_int32_t>(number), fate](const_span<DataBaseWrite> writes) mutable { return !writes.empty() && (*changes_left)-- == 0 ? fate : DataBaseMemory::WriteFate::Apply; });
        }

        void EndTrouble(const string& name)
        {
            auto engine {_network.GetEngine(name)};
            _network.SetWriteHook(name, {});
            REQUIRE(WaitUntil([&engine]() { return engine->DbStorage.InValidState() && WaitForRest(engine); }));
            _trouble = Trouble::None;
        }

        void StartNode(const string& name, bool has_all_locations = false)
        {
            set<ident_t> wanted_ids {};

            for (const auto& [loc_id, loc] : _locations) {
                if (loc.IsStored && (has_all_locations || PickChance(60))) {
                    wanted_ids.emplace(loc_id);
                }
            }

            set<ident_t> free_ids {};

            for (ident_t loc_id : wanted_ids) {
                if (string owner {_network.GetPartOwner(loc_id)}; owner.empty() || owner == name) {
                    free_ids.emplace(loc_id);
                }
            }

            Note(strex("{} starts and wants {} locations", name, wanted_ids.size()).str());
            INFO(DescribeSteps());
            _network.SetPreparer(name, [wanted_ids](ptr<ServerEngine> engine) { ChooseLocations(engine, wanted_ids); });
            _guests.insert_or_assign(name, ConnectPlayer(_network.Start(name)));

            for (ident_t loc_id : free_ids) {
                TakeLocation(name, loc_id);
            }
        }

        void StopNode(const string& name)
        {
            Note(strex("{} stops", name).str());
            _guests.erase(name);
            REQUIRE(_network.Stop(name) == ServerSessionState::Stopped);
            ForgetNode(name);
        }

        void KillNode(const string& name)
        {
            Note(strex("{} is killed", name).str());
            _guests.erase(name);
            map<string, string> owners {_network.GetOwners()};
            _network.Kill(name);
            CHECK(_network.GetOwners() == owners);
            ForgetNode(name);
        }

        // Nothing of the step reaches the storage, so the account forgets it with the process
        void KillNodeAfterStep(const string& name)
        {
            auto locations {_locations};
            auto critters {_critters};
            auto players {_players};
            Note(strex("{} is dead and does not know it yet", name).str());
            _network.MarkDead(name);
            _isDead = true;
            MakeWorldStep(name);
            _isDead = false;
            _locations = std::move(locations);
            _critters = std::move(critters);
            _players = std::move(players);
            KillNode(name);
        }

        // What the memory of a node leaves behind
        void ForgetNode(string_view name)
        {
            for (ident_t cr_id : GetLoaded(_critters, name, [](const KnownCritter&) { return true; })) {
                ForgetCritter(cr_id);
            }

            for (ident_t loc_id : GetLoaded(_locations, name, [](const KnownLocation&) { return true; })) {
                if (_locations.at(loc_id).IsStored) {
                    _locations.at(loc_id).Node = {};
                }
                else {
                    _locations.erase(loc_id);
                }
            }

            for (ident_t player_id : GetLoaded(_players, name, [](const KnownPlayer&) { return true; })) {
                _players.at(player_id).Node = {};
            }
        }

        void ForgetCritter(ident_t cr_id)
        {
            KnownCritter& cr {_critters.at(cr_id)};

            if (!cr.IsStored) {
                _critters.erase(cr_id);
                return;
            }

            if (!IsContent(cr)) {
                cr.MapId = {};
            }

            cr.Node = {};
            cr.PlayerId = {};
            cr.IsForPlayer = false;
        }

        void TakeLocation(string_view name, ident_t loc_id)
        {
            _locations.at(loc_id).Node = name;

            for (ident_t cr_id : GetCrittersOf(loc_id)) {
                _critters.at(cr_id).Node = name;
            }
        }

        void TakeCritter(string_view name, ident_t cr_id, bool is_for_player)
        {
            KnownCritter& cr {_critters.at(cr_id)};
            cr.Node = name;
            cr.IsExplicit = true;
            cr.IsForPlayer = is_for_player;
        }

        auto CreateLocation(const string& name) -> bool
        {
            if (_locations.size() >= 6) {
                return false;
            }

            bool is_stored {PickChance(70)};
            size_t maps_count {numeric_cast<size_t>(Pick(2) + 1)};
            ident_t loc_id {};
            KnownLocation known_loc {.Node = name, .IsStored = is_stored};
            Act(name, [&](ptr<ServerEngine> engine) {
                auto loc {CreateTestLocation(engine, maps_count)};
                loc_id = loc->GetId();

                for (ptr<Map> map : loc->GetMaps()) {
                    known_loc.MapIds.emplace_back(map->GetId());
                }

                if (is_stored) {
                    engine->EntityMngr.MakePersistent(loc, true, true);
                }
            });
            Note(strex("{} creates {} location {} with {} maps", name, is_stored ? "stored" : "temporary", loc_id, maps_count).str());
            _locations.emplace(loc_id, std::move(known_loc));
            _locationIds.emplace_back(loc_id);
            return true;
        }

        auto CreateCritter(const string& name) -> bool
        {
            if (_critters.size() >= 12) {
                return false;
            }

            ident_t map_id {PickMap(name)};
            bool is_explicit {PickChance(60)};
            ident_t cr_id {};
            KnownCritter known_cr {.MapId = map_id, .Node = name, .Value = Pick(1000) + 1, .IsStored = is_explicit || IsStoredMap(map_id), .IsExplicit = is_explicit};
            Act(name, [&](ptr<ServerEngine> engine) {
                hstring critter_pid {engine->Hashes.to_hashed_string("UnitTestRat")};
                auto cr {map_id ? engine->CrMngr.CreateCritterOnMap(critter_pid, nullptr, FindMap(engine, map_id), mpos {20, 21}, mdir {}) : engine->CreateCritter(critter_pid, false)};
                auto coin {engine->CrMngr.AddItemToCritter(cr, engine->ItemMngr.CreateItem(engine->Hashes.to_hashed_string("TestItem"), nullptr), false)};
                cr_id = cr->GetId();
                known_cr.CoinId = coin->GetId();
                cr->SetScaleFactor(known_cr.Value);

                if (is_explicit) {
                    engine->EntityMngr.MakePersistent(cr, true, true);
                }
            });
            Note(strex("{} creates critter {} on map {}{}", name, cr_id, map_id, is_explicit ? " with a record of its own" : "").str());
            _critters.emplace(cr_id, std::move(known_cr));
            _critterIds.emplace_back(cr_id);
            return true;
        }

        auto AskForLocation(const string& name, ident_t loc_id) -> bool
        {
            Note(strex("{} asks for location {}", name, loc_id).str());
            auto told_answer {TellAnswerForLocation(name, loc_id)};

            if (TakeAnswer(TryLoadLocation(_network.GetEngine(name), loc_id), told_answer)) {
                TakeLocation(name, loc_id);
            }

            return true;
        }

        auto AskForCritter(const string& name, ident_t cr_id, bool is_for_player) -> bool
        {
            Note(strex("{} asks for critter {}{}", name, cr_id, is_for_player ? " for a player" : "").str());
            auto told_answer {TellAnswerForCritter(name, cr_id)};

            if (TakeAnswer(TryLoadCritterFor(name, cr_id, is_for_player), told_answer)) {
                TakeCritter(name, cr_id, is_for_player);
            }

            return true;
        }

        auto TryLoadCritterFor(string_view name, ident_t cr_id, bool is_for_player) -> OwnershipResult
        {
            auto engine {_network.GetEngine(name)};

            return RunLocked(engine, [&]() {
                auto result {OwnershipResult::None};
                (void)engine->TryLoadCritter(cr_id, is_for_player, result);
                return result;
            });
        }

        // All nodes at the same moment, so one of them gets what is free
        auto AskEverywhere() -> bool
        {
            vector<string> names {GetRunningNodes()};
            bool is_location {PickChance(50)};
            const vector<ident_t>& ids {is_location ? _locationIds : _critterIds};

            if (names.size() < 2 || ids.empty() || _isDead || _trouble != Trouble::None) {
                return false;
            }

            ident_t id {PickOne(ids)};
            Note(strex("All ask for {} {}", is_location ? "location" : "critter", id).str());
            vector<OwnershipResult> told_answers {};
            vector<function<OwnershipResult()>> jobs {};

            for (const string& name : names) {
                told_answers.emplace_back(is_location ? TellAnswerForLocation(name, id) : TellAnswerForCritter(name, id));
                jobs.emplace_back([engine = _network.GetEngine(name), is_location, id]() mutable { return is_location ? TryLoadLocation(engine, id) : TryLoadCritter(engine, id); });
            }

            vector<OwnershipResult> answers {RunAtOnce(std::move(jobs))};
            vector<string> winners {};
            INFO(DescribeSteps());

            for (size_t i {0}; i < names.size(); i++) {
                // Whoever looks for a missing location holds it for that moment, so not everybody learns that it is missing
                bool is_missing {is_location && told_answers[i] == OwnershipResult::NotFound};

                if (told_answers[i] == OwnershipResult::Granted && answers[i] == OwnershipResult::Granted) {
                    winners.emplace_back(names[i]);
                }
                else if (told_answers[i] == OwnershipResult::Granted || (is_missing && answers[i] != OwnershipResult::NotFound)) {
                    CHECK(answers[i] == OwnershipResult::OtherNode);
                }
                else {
                    CHECK(answers[i] == told_answers[i]);
                }
            }

            bool is_free {vec_exists(told_answers, OwnershipResult::Granted)};
            REQUIRE(winners.size() == size_t {is_free});
            CHECK(vec_exists(answers, OwnershipResult::NotFound) == vec_exists(told_answers, OwnershipResult::NotFound));

            if (is_free) {
                Note(strex("  {} gets it", winners.front()).str());

                if (is_location) {
                    TakeLocation(winners.front(), id);
                }
                else {
                    TakeCritter(winners.front(), id, false);
                }
            }

            return true;
        }

        auto UnloadLocation(const string& name) -> bool
        {
            vector<ident_t> loc_ids {GetLoaded(_locations, name, [](const KnownLocation& loc) { return loc.IsStored; })};

            if (loc_ids.empty()) {
                return false;
            }

            ident_t loc_id {PickOne(loc_ids)};
            vector<ident_t> cr_ids {GetCrittersOf(loc_id)};
            bool has_player_critter {std::ranges::any_of(cr_ids, [this](ident_t cr_id) { return _critters.at(cr_id).IsForPlayer; })};
            Note(strex("{} unloads location {}", name, loc_id).str());

            if (has_player_critter) {
                Note("  it stays because of the critter of a player");
                CHECK_THROWS_WITH(ServerNetworkTests::UnloadLocation(_network.GetEngine(name), loc_id), Catch::Matchers::ContainsSubstring("Location has a critter of a player"));
                return true;
            }

            ServerNetworkTests::UnloadLocation(_network.GetEngine(name), loc_id);

            for (ident_t cr_id : cr_ids) {
                ForgetCritter(cr_id);
            }

            _locations.at(loc_id).Node = {};
            return true;
        }

        auto UnloadCritter(const string& name) -> bool
        {
            vector<ident_t> cr_ids {GetLoaded(_critters, name, [](const KnownCritter& cr) { return !cr.PlayerId; })};

            if (cr_ids.empty()) {
                return false;
            }

            ident_t cr_id {PickOne(cr_ids)};
            Note(strex("{} unloads critter {}", name, cr_id).str());

            if (Act(name, [&](ptr<ServerEngine> engine) { engine->UnloadCritter(FindCritter(engine, cr_id)); })) {
                _critters.at(cr_id).IsExplicit = true;
                _critters.at(cr_id).MapId = {};
                ForgetCritter(cr_id);
            }

            return true;
        }

        auto DestroyLocation(const string& name) -> bool
        {
            vector<ident_t> loc_ids {GetLoaded(_locations, name, [](const KnownLocation&) { return true; })};

            if (loc_ids.empty()) {
                return false;
            }

            ident_t loc_id {PickOne(loc_ids)};
            vector<ident_t> cr_ids {GetCrittersOf(loc_id)};
            Note(strex("{} destroys location {}", name, loc_id).str());
            Act(name, [&](ptr<ServerEngine> engine) { engine->MapMngr.DestroyLocation(FindLocation(engine, loc_id)); });

            // The critter of a player goes on the global map, and with its own record only when it has asked for one
            for (ident_t cr_id : cr_ids) {
                if (KnownCritter& cr {_critters.at(cr_id)}; cr.IsForPlayer) {
                    cr.MapId = {};
                    cr.IsStored = cr.IsStored && cr.IsExplicit;
                }
                else {
                    _critters.erase(cr_id);
                }
            }

            _locations.erase(loc_id);
            return true;
        }

        auto DestroyCritter(const string& name) -> bool
        {
            vector<ident_t> cr_ids {GetLoaded(_critters, name, [](const KnownCritter& cr) { return !cr.IsForPlayer; })};

            if (cr_ids.empty()) {
                return false;
            }

            ident_t cr_id {PickOne(cr_ids)};
            Note(strex("{} destroys critter {}", name, cr_id).str());
            Act(name, [&](ptr<ServerEngine> engine) { engine->CrMngr.DestroyCritter(FindCritter(engine, cr_id)); });
            _critters.erase(cr_id);
            return true;
        }

        auto MoveCritter(const string& name) -> bool
        {
            vector<ident_t> cr_ids {GetLoaded(_critters, name, [](const KnownCritter&) { return true; })};

            if (cr_ids.empty()) {
                return false;
            }

            ident_t cr_id {PickOne(cr_ids)};
            ident_t map_id {PickMap(name)};
            KnownCritter& cr {_critters.at(cr_id)};
            Note(strex("{} sends critter {} from map {} to map {}", name, cr_id, cr.MapId, map_id).str());

            if (Act(name, [&](ptr<ServerEngine> engine) { SendCritter(engine, cr_id, map_id); }) && cr.MapId != map_id) {
                // A record that only its map has given ends with the way out, and the next stored map gives a new one
                cr.IsStored = (cr.IsStored && cr.IsExplicit) || (cr.IsStored && !cr.MapId) || IsStoredMap(map_id);
                cr.MapId = map_id;
            }

            return true;
        }

        auto ChangeLocationPersistence(const string& name) -> bool
        {
            vector<ident_t> loc_ids {GetLoaded(_locations, name, [](const KnownLocation&) { return true; })};

            if (loc_ids.empty()) {
                return false;
            }

            ident_t loc_id {PickOne(loc_ids)};
            KnownLocation& loc {_locations.at(loc_id)};
            bool is_stored {!loc.IsStored};
            Note(strex("{} makes location {} {}", name, loc_id, is_stored ? "stored" : "temporary").str());

            if (!Act(name, [&](ptr<ServerEngine> engine) { engine->EntityMngr.MakePersistent(FindLocation(engine, loc_id), is_stored, true); })) {
                return true;
            }

            loc.IsStored = is_stored;

            for (ident_t cr_id : GetCrittersOf(loc_id)) {
                KnownCritter& cr {_critters.at(cr_id)};
                cr.IsStored = is_stored || (cr.IsStored && cr.IsForPlayer && cr.IsExplicit);
            }

            return true;
        }

        auto ChangeCritterPersistence(const string& name) -> bool
        {
            vector<ident_t> cr_ids {GetLoaded(_critters, name, [](const KnownCritter&) { return true; })};

            if (cr_ids.empty()) {
                return false;
            }

            ident_t cr_id {PickOne(cr_ids)};
            KnownCritter& cr {_critters.at(cr_id)};
            bool is_persistent {!cr.IsStored || !cr.IsExplicit};
            bool is_inherited {!is_persistent && cr.MapId && PickChance(50)};
            Note(strex("{} makes critter {} {}", name, cr_id, is_persistent ? "persistent" : is_inherited ? "as persistent as its map" : "temporary").str());

            bool is_done {Act(name, [&](ptr<ServerEngine> engine) {
                if (is_inherited) {
                    engine->EntityMngr.ReleaseCritterExplicitPersistence(FindCritter(engine, cr_id), FindMap(engine, cr.MapId));
                }
                else {
                    engine->EntityMngr.MakePersistent(FindCritter(engine, cr_id), is_persistent, true);
                }
            })};

            if (is_done) {
                cr.IsExplicit = is_persistent;
                cr.IsStored = is_persistent || (is_inherited && IsStoredMap(cr.MapId));
            }

            return true;
        }

        auto WriteValue(const string& name) -> bool
        {
            vector<ident_t> cr_ids {GetLoaded(_critters, name, [](const KnownCritter&) { return true; })};

            if (cr_ids.empty()) {
                return false;
            }

            ident_t cr_id {PickOne(cr_ids)};
            int32_t value {Pick(1000) + 1};
            Note(strex("{} writes {} into critter {}", name, value, cr_id).str());
            SetScaleFactor(_network.GetEngine(name), cr_id, value);
            _critters.at(cr_id).Value = value;
            return true;
        }

        auto CreatePlayer(const string& name) -> bool
        {
            ident_t player_id {CreateLoggedPlayer(_network.GetEngine(name))};
            Note(strex("{} gets the new player {}", name, player_id).str());
            _players.emplace(player_id, KnownPlayer {.Node = name, .Value = ident_t {1}});
            return true;
        }

        auto AskForPlayer(const string& name, ident_t player_id) -> bool
        {
            KnownPlayer& player {_players.at(player_id)};
            auto engine {_network.GetEngine(name)};
            Note(strex("Player {} comes to {}", player_id, name).str());
            INFO(DescribeSteps());

            bool is_taken {!_network.GetPartOwner(player_id).empty() && player.Node != name};
            string reason {TryLogin(engine, _guests.at(name), player_id)};

            if (_trouble != Trouble::None && reason == "Player data base loading error") {
                Note("  the storage gives no answer");
                return true;
            }

            REQUIRE(reason == (is_taken ? "Player is owned by another node" : ""));

            if (!is_taken) {
                player.Node = name;
                _guests.insert_or_assign(name, ConnectPlayer(engine));
            }

            return true;
        }

        auto Logout(const string& name) -> bool
        {
            vector<ident_t> player_ids {GetLoaded(_players, name, [](const KnownPlayer&) { return true; })};

            if (player_ids.empty()) {
                return false;
            }

            ident_t player_id {PickOne(player_ids)};
            Note(strex("Player {} leaves {}", player_id, name).str());
            LogoutPlayer(_network.GetEngine(name), player_id);
            _players.at(player_id).Node = {};
            LeaveCritter(player_id);
            return true;
        }

        void LeaveCritter(ident_t player_id)
        {
            for (auto& cr : _critters | std::views::values) {
                if (cr.PlayerId == player_id) {
                    cr.PlayerId = {};
                }
            }
        }

        auto ChangePlayerMark(const string& name) -> bool
        {
            vector<ident_t> cr_ids {GetLoaded(_critters, name, [](const KnownCritter& cr) { return !cr.PlayerId; })};

            if (cr_ids.empty()) {
                return false;
            }

            ident_t cr_id {PickOne(cr_ids)};
            KnownCritter& cr {_critters.at(cr_id)};
            Note(strex("{} makes critter {} one of {}", name, cr_id, cr.IsForPlayer ? "the server" : "a player").str());

            bool is_done {Act(name, [&](ptr<ServerEngine> engine) {
                if (cr.IsForPlayer) {
                    FindCritter(engine, cr_id)->UnmarkIsForPlayer();
                }
                else {
                    FindCritter(engine, cr_id)->MarkIsForPlayer();
                }
            })};

            if (is_done) {
                cr.IsForPlayer = !cr.IsForPlayer;
            }

            return true;
        }

        auto SwitchCritter(const string& name) -> bool
        {
            vector<ident_t> player_ids {GetLoaded(_players, name, [](const KnownPlayer&) { return true; })};
            vector<ident_t> cr_ids {GetLoaded(_critters, name, [](const KnownCritter& cr) { return cr.IsForPlayer && !cr.PlayerId; })};

            if (player_ids.empty() || cr_ids.empty()) {
                return false;
            }

            ident_t player_id {PickOne(player_ids)};
            ident_t cr_id {PickOne(cr_ids)};
            Note(strex("Player {} on {} gets critter {}", player_id, name, cr_id).str());
            Act(name, [&](ptr<ServerEngine> engine) { engine->SwitchPlayerCritter(FindPlayer(engine, player_id), FindCritter(engine, cr_id)); });
            LeaveCritter(player_id);
            _critters.at(cr_id).PlayerId = player_id;
            _players.at(player_id).Value = cr_id;
            return true;
        }

        void CheckWorld()
        {
            REQUIRE(_network.FindOwnershipFaults() == "");

            for (const string& name : GetRunningNodes()) {
                CAPTURE(name);
                auto engine {_network.GetEngine(name)};
                string differences {RunCovered(engine, [&]() { return CompareNode(name, engine); })};
                REQUIRE(differences == "");
            }

            // A record is there exactly as long as its entity is stored
            set<ident_t> loc_ids {};
            set<ident_t> map_ids {};
            set<ident_t> cr_ids {};
            set<ident_t> item_ids {};

            for (const auto& [loc_id, loc] : _locations) {
                if (loc.IsStored) {
                    loc_ids.emplace(loc_id);
                    map_ids.insert(loc.MapIds.begin(), loc.MapIds.end());
                }
            }
            for (const auto& [cr_id, cr] : _critters) {
                if (cr.IsStored) {
                    cr_ids.emplace(cr_id);
                    item_ids.emplace(cr.CoinId);
                }
            }

            REQUIRE(GetRecordIds("Locations") == loc_ids);
            REQUIRE(GetRecordIds("Maps") == map_ids);
            REQUIRE(GetRecordIds("Critters") == cr_ids);
            REQUIRE(GetRecordIds("Items") == item_ids);
            vector<ident_t> player_ids {GetKeys(_players)};
            REQUIRE(GetRecordIds("Players") == set<ident_t> {player_ids.begin(), player_ids.end()});
        }

        [[nodiscard]] auto GetRecordIds(string_view collection) const -> set<ident_t>
        {
            vector<ident_t> ids {_network.GetIds(collection)};
            return {ids.begin(), ids.end()};
        }

        // Every difference between the memory of a node and the account in a line of its own
        [[nodiscard]] auto CompareNode(string_view name, ptr<ServerEngine> engine) const -> string
        {
            string differences {};
            size_t known_entities {};

            auto compare {[&](string_view what, ident_t id, const auto& value, const auto& known_value) {
                if (value != known_value) {
                    differences += strex("{} of {} is {} and not {}\n", what, id, value, known_value).str();
                }
            }};

            for (const auto& [loc_id, known_loc] : _locations) {
                if (known_loc.Node != name) {
                    continue;
                }

                known_entities += known_loc.MapIds.size() + 1;

                if (auto loc {engine->EntityMngr.GetLocation(loc_id)}) {
                    compare("Persistence", loc_id, loc->IsPersistent(), known_loc.IsStored);
                    compare("Count of maps", loc_id, loc->GetMaps().size(), known_loc.MapIds.size());
                }
                else {
                    differences += strex("Location {} is not there\n", loc_id).str();
                }
            }

            for (const auto& [cr_id, known_cr] : _critters) {
                if (known_cr.Node != name) {
                    continue;
                }

                known_entities += 2;

                if (auto cr {engine->EntityMngr.GetCritter(cr_id)}) {
                    auto player {cr->GetPlayer()};
                    compare("Persistence", cr_id, cr->IsPersistent(), known_cr.IsStored);
                    compare("Explicit persistence", cr_id, cr->IsExplicitlyPersistent(), known_cr.IsExplicit);
                    compare("Mark of a player", cr_id, cr->GetControlledByPlayer(), known_cr.IsForPlayer);
                    compare("Player", cr_id, player ? player->GetId() : ident_t {}, known_cr.PlayerId);
                    compare("Map", cr_id, cr->GetMapId(), known_cr.MapId);
                    compare("Value", cr_id, cr->GetScaleFactor(), known_cr.Value);
                    compare("Count of items", cr_id, cr->GetInvItems().size(), size_t {1});
                    compare("Item", cr_id, !!engine->EntityMngr.GetItem(known_cr.CoinId), true);
                }
                else {
                    differences += strex("Critter {} is not there\n", cr_id).str();
                }
            }

            for (const auto& [player_id, known_player] : _players) {
                if (known_player.Node != name) {
                    continue;
                }

                known_entities++;

                if (auto player {engine->EntityMngr.GetPlayer(player_id)}) {
                    compare("Last critter", player_id, player->GetLastControlledCritterId(), known_player.Value);
                }
                else {
                    differences += strex("Player {} is not there\n", player_id).str();
                }
            }

            compare("Count of entities", ident_t {}, engine->EntityMngr.GetEntities().size(), known_entities);
            return differences;
        }

        random_generator _random;
        vector<string> _names;
        vector<string> _steps {};
        map<ident_t, KnownLocation> _locations {};
        map<ident_t, KnownCritter> _critters {};
        map<ident_t, KnownPlayer> _players {};
        vector<ident_t> _locationIds {}; // Also of those that are gone, somebody may still ask for them
        vector<ident_t> _critterIds {};
        Trouble _trouble {};
        bool _isDead {}; // The node that makes the step
        TestNetwork _network {};
        map<string, refcount_ptr<Player>> _guests {}; // One waits on every node for the next login
    };
}

// The whole of the ownership at once. A failure prints the seed and all steps
TEST_CASE("RandomNodesKeepOneWorld")
{
    uint64_t seed {GENERATE(range<uint64_t>(1, 7))};
    CAPTURE(seed);

    RandomWorld world {seed, seed % 2 == 0 ? vector<string> {"Alpha", "Beta"} : vector<string> {"Alpha", "Beta", "Gamma"}};
    world.Play(50);
}

TEST_CASE("RandomNodesKeepOneWorldForLong", "[.]")
{
    uint64_t seed {GENERATE(range<uint64_t>(1000, 1060))};
    CAPTURE(seed);

    RandomWorld world {seed, seed % 2 == 0 ? vector<string> {"Alpha", "Beta"} : vector<string> {"Alpha", "Beta", "Gamma"}};
    world.Play(300);
}

FO_END_NAMESPACE
