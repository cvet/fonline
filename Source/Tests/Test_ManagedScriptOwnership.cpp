// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#if FO_MANAGED_SCRIPTING

#include "Test_ManagedScriptHelpers.h"
#include "Test_ServerNetworkHelpers.h"

FO_BEGIN_NAMESPACE

using ServerNetworkTests::LogRecorder;
using ServerNetworkTests::RunLocked;
using ServerNetworkTests::TestNetwork;
using ServerNetworkTests::WaitUntil;

// The ids of parts by the names that the test gives to them
using PartIds = map<string, ident_t>;

static void CheckContains(string_view text, string_view part)
{
    CAPTURE(text, part);
    CHECK(text.find(part) != string_view::npos);
}

// Lines that a script has written, in one order when several jobs have written them
static auto Sorted(vector<string> lines) -> vector<string>
{
    std::ranges::sort(lines);
    return lines;
}

// Lines of the log that contain the text, each from the text on
static auto GetLogLines(const LogRecorder& log, string_view text) -> vector<string>
{
    vector<string> lines {};

    for (const string& line : strex(log.GetText()).split('\n')) {
        if (size_t pos {line.find(text)}; pos != string::npos) {
            lines.emplace_back(line.substr(pos));
        }
    }

    return lines;
}

// The servers of a test run the scripts of one directory and know the locations that these scripts name
static auto MakeScriptResources(const ManagedScriptTests::TestAssemblies& assemblies, const vector<string>& location_names) -> FileSystem
{
    auto metadata_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("LocationProtoMetadata")};
    metadata_source->AddFile("Metadata.fometa-server", assemblies.GetServerMetadata());
    FileSystem metadata_resources {};
    metadata_resources.AddCustomSource(std::move(metadata_source));
    BakerServerEngine proto_engine {metadata_resources};

    vector<pair<string, function<void(ProtoLocation&)>>> protos {};

    for (const string& name : location_names) {
        protos.emplace_back(name, [](ProtoLocation&) { });
    }

    auto proto_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("LocationProtos")};
    proto_source->AddFile("NetworkLocations.fopro-bin-server", BakerTests::MakeMultiProtoResourceBlob<ProtoLocation>(proto_engine, proto_engine.Hashes.to_hashed_string("Location"), protos));

    auto resources {ServerEngineTests::MakeServerTestResources(ServerEngineTests::ServerTestScriptMode::Default, assemblies.GetServerMetadata())};
    resources.AddCustomSource(std::move(proto_source));
    assemblies.AddTo(resources);
    return resources;
}

template<typename... Args>
static void CallScript(ptr<ServerEngine> server, string_view name, const Args&... args)
{
    RunLocked(server, [&]() {
        auto func {server->FindFunc<void, Args...>(server->Hashes.to_hashed_string(name))};
        CAPTURE(name);
        REQUIRE(func);
        REQUIRE(func.Call(args...));
    });
}

template<typename... Args>
static auto AskScript(ptr<ServerEngine> server, string_view name, const Args&... args) -> string
{
    return RunLocked(server, [&]() {
        auto func {server->FindFunc<string, Args...>(server->Hashes.to_hashed_string(name))};
        CAPTURE(name);
        REQUIRE(func);
        REQUIRE(func.Call(args...));
        return func.GetResult();
    });
}

static auto NameIds(string text, const PartIds& ids) -> string
{
    for (const auto& [name, id] : ids) {
        text = strex(text).replace(strex("<{}>", id).str(), name).str();
    }

    return text;
}

// What the probe has noted since the last call, one line per note
static auto TakeNotes(ptr<ServerEngine> server, const PartIds& ids) -> vector<string>
{
    return strex(NameIds(AskScript(server, "OwnershipProbe::TakeNotes"), ids)).split('\n');
}

// The probe tells itself when it is through
static auto WaitForNotes(ptr<ServerEngine> server, const PartIds& ids) -> vector<string>
{
    vector<string> notes {};
    bool ended {WaitUntil([&]() {
        std::ranges::move(TakeNotes(server, ids), std::back_inserter(notes));
        return !notes.empty() && notes.back() == "End";
    })};

    CAPTURE(notes);
    REQUIRE(ended);
    notes.pop_back();
    return notes;
}

static auto GetIdList(const PartIds& ids, const vector<string>& names) -> vector<ident_t>
{
    vector<ident_t> result {};

    for (const string& name : names) {
        result.emplace_back(ids.at(name));
    }

    return result;
}

// Who owns what, with the names of the test. Changes come to the storage a little later
static void CheckOwners(const TestNetwork& network, const PartIds& ids, const map<string, string>& expected)
{
    auto get_owners {[&]() {
        map<string, string> owners {network.GetOwners()};

        for (const auto& [name, id] : ids) {
            if (auto owner {owners.extract(strex("{}", id).str())}) {
                owner.key() = name;
                owners.insert(std::move(owner));
            }
        }

        return owners;
    }};

    auto get_lines {[](const map<string, string>& owners) {
        vector<string> lines {};

        for (const auto& [part, owner] : owners) {
            lines.emplace_back(strex("{}: {}", part, owner));
        }

        return lines;
    }};

    (void)WaitUntil([&]() { return get_owners() == expected; });
    CHECK(get_lines(get_owners()) == get_lines(expected));
}

static auto GetLocationsInMemory(ptr<ServerEngine> server, const PartIds& ids) -> vector<string>
{
    return RunLocked(server, [&]() {
        vector<string> names {};

        for (const auto& [name, id] : ids) {
            if (server->EntityMngr.GetLocation(id)) {
                names.emplace_back(name);
            }
        }

        return names;
    });
}

TEST_CASE("ManagedOwnershipRequests", "[managed][scripting][server][network]")
{
    ManagedScriptTests::TestAssemblies assemblies {ManagedScriptTests::BakeServerMetadata("Fixtures/Ownership", "OwnershipProbe.StartupPlan = None\n"), "Fixtures/Ownership"};
    LogRecorder log {};
    auto get_log {[&log]() { return GetLogLines(log, "Probe "); }};
    std::atomic_int32_t claims {};
    TestNetwork network {[&assemblies]() { return MakeScriptResources(assemblies, {"Harbor", "Mine", "Faulty"}); }};
    auto set_startup_plan {[&network](string_view node, string_view plan) { network.GetSettings(node)->SetCustomSetting("OwnershipProbe.StartupPlan", any_t {string(plan)}); }};
    set_startup_plan("Alpha", "Leave all");
    set_startup_plan("Beta", "Leave all");

    // The role of the start is claimed in `OnInit` and announced after `OnStart`
    PartIds ids {{"Nobody", ident_t {987654321}}};
    auto alpha {network.Start("Alpha")};
    CHECK(TakeNotes(alpha, ids) == vector<string> {"OnInit: ClaimRole Watch Granted, held", "OnStart, held", "OnRoleClaim Watch, held", "OnRoleClaim Watch, second handler"});

    RunLocked(alpha, [&]() {
        auto name_of {[&](string_view name) { return alpha->Hashes.to_hashed_string(name); }};

        for (string_view name : {"Guest", "Hermit", "Twin", "Elder", "Child", "Runner", "Sleeper", "Pilgrim", "Early", "Walker", "Rider", "Sailor"}) {
            auto cr {alpha->CreateCritter(name_of("UnitTestRat"), false)};
            alpha->EntityMngr.MakePersistent(cr, true, true);
            ids.emplace(name, cr->GetId());

            if (name != "Guest" && name != "Hermit") {
                alpha->UnloadCritter(cr);
            }
        }

        for (const auto& [name, pid, resident] : vector<std::tuple<string_view, string_view, string_view>> {{"Harbor", "Harbor", "Docker"}, {"Mine", "Mine", "Miner"}, {"Quarry", "Mine", "Mason"}, {"Tower", "Faulty", "Guard"}}) {
            auto loc {alpha->MapMngr.CreateLocation(name_of(pid), vector<hstring> {name_of("UnitTestMap")})};
            auto cr {alpha->CrMngr.CreateCritterOnMap(name_of("UnitTestRat"), nullptr, loc->GetMaps().front(), mpos {20, 21}, mdir {0})};
            alpha->EntityMngr.MakePersistent(loc, true, true);
            ids.emplace(name, loc->GetId());
            ids.emplace(resident, cr->GetId());

            if (name == "Quarry") {
                alpha->UnloadLocation(loc);
            }
        }
    });

    // What the handler of an unload changes is saved, and its fault does not keep the location
    (void)TakeNotes(alpha, ids);
    CallScript(alpha, "OwnershipProbe::Unload", GetIdList(ids, {"Guest"}), GetIdList(ids, {"Mine", "Tower"}));
    CHECK(WaitForNotes(alpha, ids) ==
        vector<string> {
            "OnCritterUnload Guest: covered",
            "UnloadCritter Guest: nothing here",
            "OnLocationUnload Mine: covered, visits 1",
            "OnCritterUnload Miner: covered",
            "UnloadLocation Mine: nothing here",
            "OnLocationUnload Tower: covered, visits 1",
            "OnCritterUnload Guard: covered",
            "UnloadLocation Tower: nothing here",
        });
    CheckOwners(network, ids, {{"Harbor", "Alpha"}, {"Hermit", "Alpha"}, {"Watch", "Alpha"}});

    auto beta {network.Start("Beta")};
    CHECK(TakeNotes(beta, ids) ==
        vector<string> {
            "OnInit: ClaimRole Watch OtherNode, not held",
            "OnLocationStartupLoad Harbor of Harbor: True",
            "OnLocationStartupLoad Mine of Mine: True",
            "OnLocationStartupLoad Quarry of Mine: True",
            "OnLocationStartupLoad Tower of Faulty: True",
            "OnStart, not held",
        });
    CHECK(GetLocationsInMemory(beta, ids).empty());

    // Every answer to an awaited request. What it has loaded is not covered yet, and the script locks it as usual
    CallScript(beta, "OwnershipProbe::AskInTurn", GetIdList(ids, {"Guest", "Guest", "Hermit", "Docker", "Nobody"}), GetIdList(ids, {"Mine", "Mine", "Harbor", "Tower", "Nobody"}), vector<string> {"Market", "Market", "Watch", "Faulty"});
    CHECK(WaitForNotes(beta, ids) ==
        vector<string> {
            "OnCritterLoad Guest: covered, for a player True",
            "await LoadCritter Guest: Granted, uncovered, locked True, covered",
            "await LoadCritter Guest: AlreadyLoaded, uncovered, locked True, covered",
            "await LoadCritter Hermit: OtherNode, nothing here",
            "await LoadCritter Docker: Rejected, nothing here",
            "await LoadCritter Nobody: NotFound, nothing here",
            "OnLocationLoad Mine: covered, visits 1",
            "await LoadLocation Mine: Granted, uncovered, locked True, covered",
            "await LoadLocation Mine: AlreadyLoaded, uncovered, locked True, covered",
            "await LoadLocation Harbor: OtherNode, nothing here",
            "OnLocationLoad Tower: covered, visits 1",
            "await LoadLocation Tower: Granted, uncovered, locked True, covered",
            "await LoadLocation Nobody: NotFound, nothing here",
            "OnRoleClaim Market, held",
            "OnRoleClaim Market, second handler",
            "await ClaimRole Market: Granted, held",
            "await ClaimRole Market: Granted, held",
            "await ClaimRole Watch: OtherNode, not held",
            "OnRoleClaim Faulty, held",
            "OnRoleClaim Faulty, second handler",
            "await ClaimRole Faulty: Granted, held",
        });

    CallScript(beta, "OwnershipProbe::AskWrongly");
    CHECK(TakeNotes(beta, ids) ==
        vector<string> {
            "LoadCritter: ScriptException: Critter id arg is zero",
            "LoadLocation: ScriptException: Location id arg is zero",
            "ClaimRole: ScriptException: Role name arg is invalid - _World",
        });

    // A handler that has to answer at once can't wait, so nobody asks for it. It takes the form with a callback
    CallScript(beta, "OwnershipProbe::SetErrand", ids.at("Sleeper"), ids.at("Quarry"));
    CallScript(beta, "OwnershipProbe::ClaimAndRelease", string {"Errand"});
    CHECK(WaitForNotes(beta, ids) ==
        vector<string> {
            "OnRoleClaim Errand, held",
            "OnRoleClaim Errand, second handler",
            "LoadCritter: A synchronous script callback cannot wait for the engine",
            "LoadLocation: A synchronous script callback cannot wait for the engine",
            "ClaimRole: A synchronous script callback cannot wait for the engine",
            "ClaimRole Errand: Granted, held, owner 'Beta'",
            "ClaimRole Errand: Granted, held",
            "OnRoleRelease Errand, held",
            "OnRoleRelease Errand, second handler",
            "ReleaseRole Errand, not held",
            "OnCritterLoad Sleeper: covered, for a player False",
            "Errand Sleeper: Granted, 0 covered, uncovered",
        });
    CHECK(GetLocationsInMemory(beta, ids) == vector<string> {"Mine", "Tower"});
    CHECK(AskScript(beta, "OwnershipProbe::GetOwners", ids.at("Quarry"), string {"Second errand"}) == "|");

    CallScript(beta, "OwnershipProbe::AskAtOnce", GetIdList(ids, {"Twin", "Twin", "Elder", "Child"}), GetIdList(ids, {"Quarry", "Harbor"}), vector<string> {"Fair", "Watch"});
    CHECK(Sorted(WaitForNotes(beta, ids)) ==
        vector<string> {
            "Answer for Child: Granted",
            "Answer for Elder: Granted",
            "Answer for Fair: Granted",
            "Answer for Harbor: OtherNode",
            "Answer for Quarry: Granted",
            "Answer for Twin: AlreadyLoaded",
            "Answer for Twin: Granted",
            "Answer for Watch: OtherNode",
            "Asked 8, answered 0",
            "OnCritterLoad Child: covered, for a player False",
            "OnCritterLoad Elder: covered, for a player False",
            "OnCritterLoad Twin: covered, for a player False",
            "OnLocationLoad Quarry: covered, visits 1",
            "OnRoleClaim Fair, held",
            "OnRoleClaim Fair, second handler",
        });

    // The forms that answer at once return the entity with its cover
    CallScript(beta, "OwnershipProbe::Unload", vector<ident_t> {}, GetIdList(ids, {"Mine"}));
    CHECK(WaitForNotes(beta, ids) == vector<string> {"OnLocationUnload Mine: covered, visits 2", "OnCritterUnload Miner: covered", "UnloadLocation Mine: nothing here"});
    CallScript(beta, "OwnershipProbe::LoadAtOnce", GetIdList(ids, {"Runner", "Runner", "Hermit", "Nobody"}), GetIdList(ids, {"Mine", "Mine", "Harbor", "Nobody"}));
    CHECK(WaitForNotes(beta, ids) ==
        vector<string> {
            "OnCritterLoad Runner: covered, for a player False",
            "LoadCritter Runner: Granted, covered",
            "LoadCritter Runner: AlreadyLoaded, nothing here",
            "LoadCritter Hermit: OtherNode, nothing here",
            "LoadCritter Nobody: NotFound, nothing here",
            "OnLocationLoad Mine: covered, visits 2",
            "LoadLocation Mine: Granted, covered",
            "LoadLocation Mine: AlreadyLoaded, nothing here",
            "LoadLocation Harbor: OtherNode, nothing here",
            "LoadLocation Nobody: NotFound, nothing here",
        });

    // The fault of a handler with a result ends the chain, and the role goes back all the same
    CallScript(beta, "OwnershipProbe::ClaimAndRelease", string {"Faulty"});
    CHECK(TakeNotes(beta, ids) == vector<string> {"ClaimRole Faulty: Granted, held, owner 'Beta'", "ClaimRole Faulty: Granted, held", "OnRoleRelease Faulty, held", "ReleaseRole Faulty, not held"});

    CHECK(AskScript(beta, "OwnershipProbe::GetOwners", ids.at("Hermit"), string {"Watch"}) == "Alpha|Alpha");
    CHECK(AskScript(beta, "OwnershipProbe::GetOwners", ids.at("Guest"), string {"Market"}) == "Beta|Beta");
    CHECK(AskScript(beta, "OwnershipProbe::GetOwners", ids.at("Nobody"), string {"Errand"}) == "|");
    CheckOwners(network, ids,
        {
            {"Harbor", "Alpha"},
            {"Hermit", "Alpha"},
            {"Watch", "Alpha"},
            {"Child", "Beta"},
            {"Elder", "Beta"},
            {"Fair", "Beta"},
            {"Guest", "Beta"},
            {"Market", "Beta"},
            {"Mine", "Beta"},
            {"Quarry", "Beta"},
            {"Runner", "Beta"},
            {"Sleeper", "Beta"},
            {"Tower", "Beta"},
            {"Twin", "Beta"},
        });
    CHECK(network.FindOwnershipFaults() == "");

    // Whoever waits for an answer leaves its place on the pump with everything it covers, unless the answer is there already
    network.SetWriteHook("Beta", [&get_log](const_span<DataBaseWrite> writes) {
        ignore_unused(writes);
        (void)WaitUntil([&get_log]() { return get_log().size() >= 2; });
        return DataBaseMemory::WriteFate::Apply;
    });
    CallScript(beta, "OwnershipProbe::AskUnderCover", ids.at("Guest"), ids.at("Pilgrim"));
    CHECK(WaitUntil([&get_log]() { return get_log().size() >= 3; }));
    CHECK(get_log() == vector<string> {"Probe asks with 1 covered", "Probe has left its place", "Probe comes back on the pump with 0 covered: Granted"});
    CallScript(beta, "OwnershipProbe::AwaitEarlyAnswer", ids.at("Guest"), ids.at("Early"));
    CHECK(WaitForNotes(beta, ids).back() == "await LoadCritter Early: Granted, Guest is covered");

    // Two workers hang in the database with a claim and the third request waits for them when the server stops
    network.SetWriteHook("Beta", [beta, &claims](const_span<DataBaseWrite> writes) mutable {
        if (std::ranges::any_of(writes, [](const DataBaseWrite& write) { return write.CollectionName.as_str() == "NetworkParts" && write.Type == DataBaseChangeType::Insert; })) {
            claims++;
            (void)WaitUntil([&beta]() { return beta->IsShutdownInProgress(); });
        }

        return DataBaseMemory::WriteFate::Apply;
    });
    CallScript(beta, "OwnershipProbe::AskBeforeTheEnd", GetIdList(ids, {"Walker", "Rider", "Sailor"}));
    CHECK(WaitUntil([&claims]() { return claims == 2; }));
    network.Stop("Beta");
    network.SetWriteHook("Beta", {});

    vector<string> last_lines {get_log()};
    REQUIRE(last_lines.size() > 3);
    last_lines.erase(last_lines.begin(), last_lines.begin() + 3);
    CHECK(NameIds(strex("\n").join(last_lines).str(), ids) == "Probe asks for Walker\nProbe asks for Rider\nProbe asks for Sailor\nProbe is refused at the end: ScriptException: Server is stopping, the request is not accepted");
    CheckOwners(network, ids, {{"Harbor", "Alpha"}, {"Hermit", "Alpha"}, {"Watch", "Alpha"}});
    CHECK_FALSE(network.IsRunOpen("Beta"));
    network.Stop("Alpha");

    // What a node loads after the answers of its handlers. A fault loses the answer of a handler without a result
    for (const auto& [plan, loaded] : vector<pair<string, vector<string>>> {{"Two handlers", {"Harbor"}}, {"Without result", {"Harbor", "Tower"}}, {"Fault without result", {"Harbor", "Mine", "Quarry", "Tower"}}}) {
        CAPTURE(plan);
        set_startup_plan("Beta", plan);
        beta = network.Start("Beta");
        CHECK(GetLocationsInMemory(beta, ids) == loaded);

        if (plan == "Two handlers") {
            CHECK(TakeNotes(beta, ids) ==
                vector<string> {
                    "OnInit: ClaimRole Watch Granted, held",
                    "OnLocationStartupLoad Harbor of Harbor: True",
                    "OnLocationStartupLoad Harbor, second handler: False",
                    "OnLocationStartupLoad Mine of Mine: True",
                    "OnLocationStartupLoad Mine, second handler: False",
                    "OnLocationStartupLoad Quarry of Mine: True",
                    "OnLocationStartupLoad Quarry, second handler: False",
                    "OnLocationStartupLoad Tower of Faulty: True",
                    "OnLocationStartupLoad Tower, second handler: False",
                    "OnStart, held",
                    "OnRoleClaim Watch, held",
                    "OnRoleClaim Watch, second handler",
                });
        }

        network.Stop("Beta");
    }

    for (const auto& [plan, location] : vector<pair<string, string>> {{"Fault with result", "Mine"}, {"Stop", "Harbor"}}) {
        CAPTURE(plan);
        set_startup_plan("Beta", plan);
        CheckContains(network.TryStart("Beta"), strex("ServerInitException: Location startup load script failed\n- {}\n- {}", ids.at(location), location));
        CheckOwners(network, ids, {});
    }
}

// The example of the documentation does what its four statements say, the numbers are theirs
TEST_CASE("ManagedNetworkExample", "[managed][scripting][server][network]")
{
    ManagedScriptTests::TestAssemblies assemblies {ManagedScriptTests::BakeServerMetadata("Fixtures/NetworkExample", "Sample.KeepsWorld = True\nSample.KeepsHarbor = True\n"), "Fixtures/NetworkExample"};
    auto make_resources {[&assemblies]() { return MakeScriptResources(assemblies, {"Town", "Harbor"}); }};
    auto describe {[](ptr<ServerEngine> server) { return AskScript(server, "DutiesProbe::Describe"); }};

    // One package for all nodes, in which a server has both duties. The command line of a node takes one away
    auto configure {[](TestNetwork& network, string_view node, vector<string> command_line) {
        auto settings {network.GetSettings(node)};
        settings->SetCustomSetting("Sample.KeepsWorld", any_t {string {"True"}});
        settings->SetCustomSetting("Sample.KeepsHarbor", any_t {string {"True"}});

        vector<CommandLineArg> args {};

        for (string& arg : command_line) {
            args.emplace_back(arg.data());
        }

        settings->ApplyCommandLine(CommandLineArgs {args});
    }};

    std::atomic_bool is_alpha_generating {};
    std::atomic_bool is_beta_refused {};
    TestNetwork network {make_resources};
    configure(network, "Alpha", {"--Sample.KeepsHarbor", "False"});
    configure(network, "Beta", {"--Sample.KeepsWorld", "False"});

    // 1. Beta does not create the world and does no harm when it comes first or while Alpha creates it
    CheckContains(network.TryStart("Beta"), "ServerInitException: Generate world script failed");
    CHECK(network.GetOwners().empty());
    CHECK(network.GetIds("Locations").empty());
    CHECK(network.GetRecord("Game", ident_t {1}).Empty());

    network.SetWriteHook("Alpha", [&](const_span<DataBaseWrite> writes) {
        if (std::ranges::any_of(writes, [](const DataBaseWrite& write) { return write.CollectionName.as_str() == "NetworkRoles" && std::get<string>(write.RecordId) == "World"; })) {
            is_alpha_generating = true;
            (void)WaitUntil([&]() { return is_beta_refused.load(); });
        }

        return DataBaseMemory::WriteFate::Apply;
    });
    auto alpha {network.Launch("Alpha")};
    CHECK(WaitUntil([&]() { return is_alpha_generating.load(); }));
    CheckContains(network.TryStart("Beta"), "ServerInitException: World is being generated by another node, start again when it is ready\n- Alpha");
    is_beta_refused = true;
    REQUIRE(network.WaitForStart("Alpha"));
    network.SetWriteHook("Alpha", {});
    CHECK(describe(alpha) == "Roles: World. Locations: Town. Day timers: 1. Day: 0");
    REQUIRE(network.GetIds("Locations").size() == 1);
    PartIds ids {{"Town", network.GetIds("Locations").front()}};
    CheckOwners(network, ids, {{"Town", "Alpha"}, {"World", "Alpha"}});

    // 2. and 4. Beta leaves the world to Alpha, creates the harbor and can't read the value of the world
    string beta_duties {"Roles: Location/Harbor. Locations: Harbor. Day timers: 0. Day: PropertiesException: Shared value is available only on the node that holds its role - DayNumber - World"};
    auto beta {network.Start("Beta")};
    CHECK(describe(beta) == beta_duties);
    REQUIRE(network.GetIds("Locations").size() == 2);

    for (ident_t id : network.GetIds("Locations")) {
        if (id != ids.at("Town")) {
            ids.emplace("Harbor", id);
        }
    }

    map<string, string> owners {{"Town", "Alpha"}, {"World", "Alpha"}, {"Harbor", "Beta"}, {"Location/Harbor", "Beta"}};
    CheckOwners(network, ids, owners);

    // The guest is in the memory of one node only
    LogRecorder log {};
    auto get_log {[&log]() { return GetLogLines(log, "Guest "); }};
    string guest_name {};
    RunLocked(alpha, [&]() {
        auto guest {alpha->CreateCritter(alpha->Hashes.to_hashed_string("UnitTestRat"), false)};
        alpha->EntityMngr.MakePersistent(guest, true, true);
        ids.emplace("Traveller", guest->GetId());
        guest_name = guest->GetName();
    });
    CallScript(beta, "DutiesProbe::Welcome", ids.at("Traveller"));
    CHECK(WaitUntil([&get_log]() { return get_log().size() == 1; }));
    ServerNetworkTests::UnloadCritter(alpha, ids.at("Traveller"));
    CheckOwners(network, ids, owners);
    CallScript(beta, "DutiesProbe::Welcome", ids.at("Traveller"));
    CHECK(WaitUntil([&get_log]() { return get_log().size() == 2; }));
    CHECK(get_log() == vector<string> {strex("Guest {} is with another node", ids.at("Traveller")).str(), strex("Guest {} is here", guest_name).str()});

    // 3. After a restart every node has its own again, whether the other one runs or not
    CallScript(alpha, "DutiesProbe::EndDay");
    string alpha_duties {"Roles: World. Locations: Town. Day timers: 1. Day: 1"};
    CHECK(WaitUntil([&]() { return describe(alpha) == alpha_duties; }));
    network.Stop("Alpha");
    CHECK(describe(network.Start("Alpha")) == alpha_duties);
    network.Stop("Beta");
    network.Stop("Alpha");
    CHECK(describe(network.Start("Alpha")) == alpha_duties);
    CHECK(describe(network.Start("Beta")) == beta_duties);
    CheckOwners(network, ids, owners);
    CHECK(network.GetIds("Locations").size() == 2);
    CHECK(network.FindOwnershipFaults() == "");

    // 4. Without the arguments the same scripts are a single server with both duties
    TestNetwork single_network {make_resources};
    configure(single_network, "", {});
    string all_duties {"Roles: World, Location/Harbor. Locations: Harbor, Town. Day timers: 1. Day: 0"};
    CHECK(describe(single_network.Start("")) == all_duties);
    single_network.Stop("");
    CHECK(describe(single_network.Start("")) == all_duties);
    CHECK(single_network.GetIds("Locations").size() == 2);
}

FO_END_NAMESPACE

#endif
