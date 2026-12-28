// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "DataBase.h"
#include "NodeProtocol.h"

#if FO_DATABASE_MONGO
FO_DISABLE_WARNINGS_PUSH()
#include <mongoc/mongoc.h>
FO_DISABLE_WARNINGS_POP()
#endif

FO_BEGIN_NAMESPACE

namespace
{
    constexpr string_view NODE {"Alpha"};
    constexpr string_view TOKEN {"new"};
    constexpr int64_t NETWORK_VERSION {40};
    constexpr int64_t NEXT_NUMBER {50};

    using FieldValue = variant<int64_t, float64_t, bool, string>;
    using Fields = map<string, FieldValue>;

    struct WantedCall
    {
        NodeCallType Type {};
        optional<DataBaseKey> Owned {};
        Fields Expected {};
        Fields Doc {};
        DataBaseChangeOrder Order {DataBaseChangeOrder::PastQueue};
        int64_t MinNumber {};
        vector<string> Tokens {};
    };

    // One row of the table of decisions with everything that a start has to do about it
    struct StartCase
    {
        string_view Name {};
        Fields Network {}; // Empty without a record
        int64_t Build {10};
        string Fingerprint {"print"};
        vector<string> KnownTokens {};
        bool HasRecoveryLog {};
        NodeStartStatus Status {};
        bool Continued {};
        int64_t EarlierRun {};
        vector<string> OpenNodes {};
        Fields Written {}; // Empty when nothing is written
    };

    auto MakeDocument(const Fields& fields) -> AnyData::Document
    {
        AnyData::Document doc {};

        for (const auto& [name, value] : fields) {
            std::visit([&doc, &field_name = name](const auto& raw_value) { doc.Emplace(field_name, raw_value); }, value);
        }

        return doc;
    }

    auto WithNode(Fields fields, const string& node, string_view state, int64_t run, int64_t claims_from, string_view token) -> Fields
    {
        fields[node + "/State"] = string {state};
        fields[node + "/Run"] = run;
        fields[node + "/ClaimsFrom"] = claims_from;
        fields[node + "/Token"] = string {token};
        return fields;
    }

    auto WithField(Fields fields, const string& name, FieldValue value) -> Fields
    {
        fields[name] = std::move(value);
        return fields;
    }

    auto MakeNetwork(int64_t version = NETWORK_VERSION) -> Fields
    {
        return Fields {{"Format", int64_t {1}}, {"Id", string {"network"}}, {"Version", version}, {"Build", int64_t {10}}, {"Fingerprint", string {"print"}}};
    }

    // The network that a node of these tests has opened its run in, next to an open and a closed node
    auto MakeNetworkOfRun(int64_t version = NEXT_NUMBER, int64_t claims_from = NEXT_NUMBER) -> Fields
    {
        Fields fields {WithNode(MakeNetwork(version), string {NODE}, "Open", NEXT_NUMBER, claims_from, TOKEN)};
        fields = WithNode(std::move(fields), "Beta", "Open", 31, 31, "beta");
        return WithNode(std::move(fields), "Gamma", "Closed", 32, 33, "gamma");
    }

    auto MakeClaim(string_view node, int64_t run) -> Fields
    {
        return Fields {{"Node", string {node}}, {"Run", run}};
    }

    auto PrintFields(const AnyData::Document& doc) -> string
    {
        string text {};

        for (const auto& [name, value] : doc) {
            text += strex("{} = {}; ", name, value.Type() == AnyData::ValueType::Int64 ? strex("{}", value.AsInt64()).str() : string {value.AsString()}).str();
        }

        return text;
    }

    void CheckCall(const NodeOperation& operation, const WantedCall& wanted)
    {
        CAPTURE(operation.Describe());
        REQUIRE_FALSE(operation.IsFinished());

        NodeCall call {operation.GetCall()};
        INFO(strex("expects {} writes {}", PrintFields(call.Expected), PrintFields(call.Doc)).str());
        CHECK(call.Type == wanted.Type);
        CHECK(call.Owned == wanted.Owned);
        CHECK(call.Expected == MakeDocument(wanted.Expected));
        CHECK(call.Doc == MakeDocument(wanted.Doc));
        CHECK(call.Order == wanted.Order);
        CHECK(call.MinNumber == wanted.MinNumber);
        CHECK(call.Tokens == wanted.Tokens);
    }

    void AnswerDone(NodeOperation& operation)
    {
        operation.SetAnswer(NodeAnswer {});
    }

    void AnswerRead(NodeOperation& operation, const Fields& fields)
    {
        operation.SetAnswer(NodeAnswer {.Doc = MakeDocument(fields)});
    }

    void AnswerNumber(NodeOperation& operation, int64_t number)
    {
        operation.SetAnswer(NodeAnswer {.Number = number});
    }

    void AnswerWrite(NodeOperation& operation, bool applied)
    {
        operation.SetAnswer(NodeAnswer {.Applied = applied});
    }

    auto MakeStartRequest(vector<string> known_tokens = {}) -> NodeStartRequest
    {
        return NodeStartRequest {.Build = 10, .Fingerprint = "print", .Token = string {TOKEN}, .KnownTokens = std::move(known_tokens)};
    }

    // A node with an open run, whose claims from before a crash still count when it goes on after one
    auto MakeRunningNode(bool continued = false) -> NodeProtocol
    {
        NodeProtocol protocol {NODE};
        NodeOperation operation {protocol.BeginStart(MakeStartRequest(continued ? vector<string> {"old"} : vector<string> {}))};

        if (continued) {
            AnswerDone(operation);
        }

        AnswerRead(operation, continued ? WithNode(MakeNetwork(), string {NODE}, "Open", 30, 20, "old") : MakeNetwork());
        AnswerNumber(operation, NEXT_NUMBER);
        AnswerDone(operation);
        AnswerWrite(operation, true);
        REQUIRE(protocol.FinishStart(operation).Status == NodeStartStatus::Admitted);
        return protocol;
    }

    void CheckStart(const StartCase& row)
    {
        INFO(row.Name);
        bool is_admitted {row.Status == NodeStartStatus::Admitted};
        NodeProtocol protocol {NODE};
        NodeOperation operation {protocol.BeginStart(NodeStartRequest {.Build = row.Build, .Fingerprint = row.Fingerprint, .Token = string {TOKEN}, .KnownTokens = row.KnownTokens, .HasRecoveryLog = row.HasRecoveryLog})};

        if (!row.KnownTokens.empty()) {
            CheckCall(operation, WantedCall {.Type = NodeCallType::WaitOldWrites});
            AnswerDone(operation);
        }

        CheckCall(operation, WantedCall {.Type = NodeCallType::Read});
        AnswerRead(operation, row.Network);

        if (!row.Written.empty()) {
            CheckCall(operation, WantedCall {.Type = NodeCallType::TakeNumber, .MinNumber = row.Network.empty() ? 0 : NETWORK_VERSION});
            AnswerNumber(operation, NEXT_NUMBER);

            if (is_admitted) {
                vector<string> tokens {row.KnownTokens};
                tokens.emplace_back(TOKEN);
                CheckCall(operation, WantedCall {.Type = NodeCallType::SaveTokens, .Tokens = tokens});
                AnswerDone(operation);
            }

            if (row.Network.empty()) {
                CheckCall(operation, WantedCall {.Type = NodeCallType::Insert, .Doc = row.Written});
            }
            else {
                CheckCall(operation, WantedCall {.Type = NodeCallType::Update, .Expected = {{"Version", NETWORK_VERSION}}, .Doc = row.Written});
            }

            AnswerWrite(operation, true);
        }

        REQUIRE(operation.IsFinished());
        bool has_network {!row.Network.empty() && row.Status != NodeStartStatus::BrokenRecord};
        NodeStartResult result {protocol.FinishStart(operation)};
        CHECK(result.Status == row.Status);
        CHECK(result.Run == (is_admitted ? NEXT_NUMBER : 0));
        CHECK(result.Continued == row.Continued);
        CHECK(result.EarlierRun == row.EarlierRun);
        CHECK(result.EarlierRunClosed == (!is_admitted && !row.Written.empty()));
        CHECK(result.OpenNodes == row.OpenNodes);
        CHECK(result.NetworkId == (has_network ? "network" : is_admitted ? TOKEN : ""));
        CHECK(result.NetworkBuild == (is_admitted ? row.Build : has_network ? 10 : 0));
        CHECK(result.NetworkFingerprint == (is_admitted ? string_view {row.Fingerprint} : has_network ? "print" : ""));
        CHECK(protocol.GetRun() == result.Run);
        CHECK(protocol.BeginDropOldClaims().IsFinished() == !row.Continued);
        CHECK(protocol.FinishClaim(protocol.BeginClaim(ident_t {1})).Status == (is_admitted ? NodeClaimStatus::Failed : NodeClaimStatus::NoRun));
    }

    enum class TestKeyState : uint8_t
    {
        None,
        Claiming,
        Held,
        Unused,
        Unsure,
        Releasing,
    };

    // What the text of the protocol says about the only key of a test
    auto GetTestKeyState(const NodeProtocol& protocol) -> TestKeyState
    {
        string text {protocol.Describe()};
        string_view states_text {string_view {text}.substr(0, text.find(", to release"))};
        constexpr array<pair<string_view, TestKeyState>, 5> STATES {{{" Claiming", TestKeyState::Claiming}, {" Held", TestKeyState::Held}, {" Unused", TestKeyState::Unused}, {" Unsure", TestKeyState::Unsure}, {" Releasing", TestKeyState::Releasing}}};

        for (const auto& [name, state] : STATES) {
            if (states_text.ends_with(name)) {
                return state;
            }
        }

        return TestKeyState::None;
    }

    auto MakeNodeWithKey(const DataBaseKey& key, TestKeyState state) -> NodeProtocol
    {
        NodeProtocol protocol {MakeRunningNode()};

        if (state == TestKeyState::Claiming || state == TestKeyState::Unsure) {
            NodeOperation claim {protocol.BeginClaim(key)};

            if (state == TestKeyState::Unsure) {
                REQUIRE(protocol.FinishClaim(claim).Status == NodeClaimStatus::Failed);
            }
        }
        else if (state != TestKeyState::None) {
            (void)protocol.RegisterPart(std::get<ident_t>(key));

            if (state != TestKeyState::Held) {
                protocol.Release(key);
            }
            if (state == TestKeyState::Releasing) {
                (void)protocol.BeginRelease(key);
            }
        }

        REQUIRE(GetTestKeyState(protocol) == state);
        return protocol;
    }

    auto FinishClaimOfFreePart(NodeOperation claim, const Fields& network) -> NodeOperation
    {
        AnswerRead(claim, {});
        AnswerWrite(claim, true);
        AnswerWrite(claim, true);
        AnswerRead(claim, network);
        REQUIRE(claim.IsFinished());
        return claim;
    }
}

TEST_CASE("NodeProtocolRecords")
{
    SECTION("NamesStayAsTheyAreInTheDatabases")
    {
        CHECK(NETWORK_FORMAT == 1);
        CHECK(NETWORK_COLLECTION == "NetworkState");
        CHECK(PARTS_COLLECTION == "NetworkParts");
        CHECK(ROLES_COLLECTION == "NetworkRoles");
        CHECK(NETWORK_RECORD_KEY == "Network");
        CHECK(NETWORK_NUMBERS_KEY == "NetworkNumbers");
    }

    SECTION("NodeNames")
    {
        CHECK(IsValidNodeName("A"));
        CHECK(IsValidNodeName("alpha-2_Z9"));
        CHECK(IsValidNodeName(string(64, 'n')));

        for (string_view name : {string_view {""}, string_view {"a/b"}, string_view {"a.b"}, string_view {"a b"}, string_view {"a\0b", 3}, string_view {"a:b"}, string_view {"\xD0\xB0"}, string_view {"a\n"}}) {
            CAPTURE(name);
            CHECK_FALSE(IsValidNodeName(name));
        }

        CHECK_FALSE(IsValidNodeName(string(65, 'n')));
    }

    Fields fields {WithNode(WithNode(MakeNetwork(), "Alpha", "Open", 30, 20, "a"), "Beta", "Closed", 35, 40, "b")};

    SECTION("NetworkRecord")
    {
        optional<NetworkRecord> network {ParseNetworkRecord(MakeDocument(fields))};
        REQUIRE(network);
        CHECK(network->Id == "network");
        CHECK(network->Version == NETWORK_VERSION);
        CHECK(network->Build == 10);
        CHECK(network->Fingerprint == "print");
        REQUIRE(network->Nodes.size() == 2);
        CHECK(network->Nodes.at("Alpha").State == NodeRunState::Open);
        CHECK(network->Nodes.at("Alpha").Run == 30);
        CHECK(network->Nodes.at("Alpha").ClaimsFrom == 20);
        CHECK(network->Nodes.at("Alpha").Token == "a");
        CHECK(network->Nodes.at("Beta").State == NodeRunState::Closed);
        CHECK(network->Nodes.at("Beta").Run == 35);
        CHECK(network->Nodes.at("Beta").ClaimsFrom == 40);
        CHECK(network->Nodes.at("Beta").Token == "b");
        CHECK(ParseNetworkRecord(MakeDocument(MakeNetwork())));
    }

    SECTION("NetworkRecordKeepsFieldsOfLaterStages")
    {
        Fields extended {fields};
        extended["Extra"] = true;
        extended["Alpha/Return"] = int64_t {500};
        extended["Gamma/Address"] = string {"somewhere"};
        optional<NetworkRecord> network {ParseNetworkRecord(MakeDocument(extended))};
        REQUIRE(network);
        CHECK(network->Nodes.size() == 2);
    }

    SECTION("DamagedNetworkRecord")
    {
        CHECK_FALSE(ParseNetworkRecord(AnyData::Document {}));

        for (const auto& [name, value] : fields) {
            CAPTURE(name);
            Fields damaged {fields};
            damaged.erase(name);
            CHECK_FALSE(ParseNetworkRecord(MakeDocument(damaged)));

            bool is_number {std::holds_alternative<int64_t>(value)};
            CHECK_FALSE(ParseNetworkRecord(MakeDocument(WithField(fields, name, is_number ? FieldValue {string {"30"}} : FieldValue {int64_t {30}}))));
            CHECK_FALSE(ParseNetworkRecord(MakeDocument(WithField(fields, name, float64_t {30.0}))));
            CHECK_FALSE(ParseNetworkRecord(MakeDocument(WithField(fields, name, true))));
        }

        vector<pair<string, FieldValue>> wrong_values {};
        wrong_values.emplace_back("Format", int64_t {0});
        wrong_values.emplace_back("Format", int64_t {2});
        wrong_values.emplace_back("Id", string {});
        wrong_values.emplace_back("Version", int64_t {0});
        wrong_values.emplace_back("Version", int64_t {39}); // Below the numbers of the nodes
        wrong_values.emplace_back("Version", int64_t {-40});
        wrong_values.emplace_back("Alpha/State", string {"Forced"});
        wrong_values.emplace_back("Alpha/State", string {"open"});
        wrong_values.emplace_back("Alpha/State", string {});
        wrong_values.emplace_back("Alpha/Run", int64_t {0});
        wrong_values.emplace_back("Alpha/Run", int64_t {41});
        wrong_values.emplace_back("Alpha/ClaimsFrom", int64_t {0});
        wrong_values.emplace_back("Alpha/ClaimsFrom", int64_t {41});
        wrong_values.emplace_back("Alpha/Token", string {});

        for (const auto& [name, value] : wrong_values) {
            CAPTURE(name);
            CHECK_FALSE(ParseNetworkRecord(MakeDocument(WithField(fields, name, value))));
        }

        CHECK_FALSE(ParseNetworkRecord(MakeDocument(WithNode(fields, "Al.pha", "Open", 30, 20, "c"))));
        CHECK_FALSE(ParseNetworkRecord(MakeDocument(WithNode(fields, "", "Open", 30, 20, "c"))));

        // Without a node, and with a node that has only one of its fields
        CHECK_FALSE(ParseNetworkRecord(MakeDocument(MakeNetwork(0))));

        for (string_view name : {"Alpha/State", "Alpha/Run", "Alpha/ClaimsFrom", "Alpha/Token"}) {
            CAPTURE(name);
            CHECK_FALSE(ParseNetworkRecord(MakeDocument(WithField(MakeNetwork(), string {name}, fields.at(string {name})))));
        }
    }

    SECTION("ClaimRecord")
    {
        optional<NodeClaim> claim {ParseNodeClaim(MakeDocument(MakeClaim("Alpha", 30)))};
        REQUIRE(claim);
        CHECK(claim->Node == "Alpha");
        CHECK(claim->Run == 30);
        CHECK(ParseNodeClaim(MakeDocument(MakeClaim("Alpha", 0))));
        CHECK(ParseNodeClaim(MakeDocument(WithField(MakeClaim("Alpha", 30), "Stamp", int64_t {5}))));

        CHECK_FALSE(ParseNodeClaim(AnyData::Document {}));
        CHECK_FALSE(ParseNodeClaim(MakeDocument(Fields {{"Node", string {"Alpha"}}})));
        CHECK_FALSE(ParseNodeClaim(MakeDocument(Fields {{"Run", int64_t {30}}})));
        CHECK_FALSE(ParseNodeClaim(MakeDocument(WithField(MakeClaim("Alpha", 30), "Run", string {"30"}))));
        CHECK_FALSE(ParseNodeClaim(MakeDocument(WithField(MakeClaim("Alpha", 30), "Run", float64_t {30.0}))));
        CHECK_FALSE(ParseNodeClaim(MakeDocument(WithField(MakeClaim("Alpha", 30), "Node", int64_t {1}))));
        CHECK_FALSE(ParseNodeClaim(MakeDocument(MakeClaim("Alpha", -1))));
        CHECK_FALSE(ParseNodeClaim(MakeDocument(MakeClaim("", 30))));
        CHECK_FALSE(ParseNodeClaim(MakeDocument(MakeClaim("a/b", 30))));
    }

    SECTION("ClaimsThatCount")
    {
        optional<NetworkRecord> network {ParseNetworkRecord(MakeDocument(fields))};
        REQUIRE(network);
        CHECK_FALSE(IsClaimValid(*network, NodeClaim {.Node = "Alpha", .Run = 19}));
        CHECK(IsClaimValid(*network, NodeClaim {.Node = "Alpha", .Run = 20}));
        CHECK(IsClaimValid(*network, NodeClaim {.Node = "Alpha", .Run = 30}));
        CHECK_FALSE(IsClaimValid(*network, NodeClaim {.Node = "Beta", .Run = 35}));
        CHECK_FALSE(IsClaimValid(*network, NodeClaim {.Node = "Gamma", .Run = 35}));

        // An older copy of the network record does not know this run yet, and it must not give the part away
        CHECK(IsClaimValid(*network, NodeClaim {.Node = "Alpha", .Run = 1000}));
    }
}

TEST_CASE("NodeProtocolStartDecisions")
{
    Fields empty_network {MakeNetwork()};
    Fields own_open {WithNode(empty_network, "Alpha", "Open", 30, 20, "old")};
    Fields own_closed {WithNode(empty_network, "Alpha", "Closed", 30, 35, "old")};
    Fields other_open {WithNode(empty_network, "Beta", "Open", 31, 31, "beta")};
    Fields other_closed {WithNode(empty_network, "Beta", "Closed", 31, 36, "beta")};
    Fields both_open {WithNode(own_open, "Beta", "Open", 31, 31, "beta")};
    Fields continued_fields {{"Version", NEXT_NUMBER}, {"Alpha/State", string {"Open"}}, {"Alpha/Run", NEXT_NUMBER}, {"Alpha/Token", string {TOKEN}}};
    Fields fresh_fields {WithField(continued_fields, "Alpha/ClaimsFrom", NEXT_NUMBER)};
    Fields closed_fields {{"Version", NEXT_NUMBER}, {"Alpha/State", string {"Closed"}}, {"Alpha/ClaimsFrom", NEXT_NUMBER}};
    Fields created_fields {fresh_fields};
    created_fields["Format"] = int64_t {1};
    created_fields["Id"] = string {TOKEN};
    created_fields["Build"] = int64_t {10};
    created_fields["Fingerprint"] = string {"print"};

    // The first row that matches decides, so most cases match some of the later rows too
    vector<StartCase> cases {};
    cases.emplace_back(StartCase {.Name = "1: no record, a log", .HasRecoveryLog = true, .Status = NodeStartStatus::ForeignLog});
    cases.emplace_back(StartCase {.Name = "2: no record", .Status = NodeStartStatus::Admitted, .Written = created_fields});
    cases.emplace_back(StartCase {.Name = "2: no record, a token that no record names", .KnownTokens = {"old"}, .Status = NodeStartStatus::Admitted, .Written = created_fields});
    cases.emplace_back(StartCase {.Name = "3: another format", .Network = WithField(own_open, "Format", int64_t {2}), .Build = 9, .HasRecoveryLog = true, .Status = NodeStartStatus::BrokenRecord});
    cases.emplace_back(StartCase {.Name = "3: unknown state of another node", .Network = WithField(other_open, "Beta/State", string {"Waiting"}), .Status = NodeStartStatus::BrokenRecord});
    cases.emplace_back(StartCase {.Name = "4: own run open, no token", .Network = both_open, .Build = 9, .HasRecoveryLog = true, .Status = NodeStartStatus::RunsElsewhere, .EarlierRun = 30, .OpenNodes = {"Beta"}});
    cases.emplace_back(StartCase {.Name = "4: own run open, other tokens", .Network = own_open, .KnownTokens = {"older", "beta"}, .Status = NodeStartStatus::RunsElsewhere, .EarlierRun = 30});
    cases.emplace_back(StartCase {.Name = "5: lower build", .Network = both_open, .Build = 9, .KnownTokens = {"old"}, .HasRecoveryLog = true, .Status = NodeStartStatus::OlderBuild, .EarlierRun = 30, .OpenNodes = {"Beta"}});
    cases.emplace_back(StartCase {.Name = "5: lower build in a stopped network", .Network = other_closed, .Build = 9, .Status = NodeStartStatus::OlderBuild});
    cases.emplace_back(StartCase {.Name = "6: no own entry, a log", .Network = other_open, .Build = 11, .HasRecoveryLog = true, .Status = NodeStartStatus::ForeignLog, .OpenNodes = {"Beta"}});
    cases.emplace_back(StartCase {.Name = "6: own run closed, a log", .Network = own_closed, .KnownTokens = {"old"}, .HasRecoveryLog = true, .Status = NodeStartStatus::ForeignLog});
    cases.emplace_back(StartCase {.Name = "7: higher build, another node is open", .Network = other_open, .Build = 11, .Status = NodeStartStatus::OtherBuild, .OpenNodes = {"Beta"}});
    cases.emplace_back(StartCase {.Name = "7: another fingerprint, two nodes are open", .Network = WithNode(other_open, "Gamma", "Open", 32, 32, "gamma"), .Fingerprint = "other", .Status = NodeStartStatus::OtherBuild, .OpenNodes = {"Beta", "Gamma"}});
    cases.emplace_back(StartCase {.Name = "7: own ended run", .Network = both_open, .Build = 11, .KnownTokens = {"old"}, .Status = NodeStartStatus::OtherBuild, .EarlierRun = 30, .OpenNodes = {"Beta"}, .Written = closed_fields});
    cases.emplace_back(StartCase {.Name = "7: own ended run with a log", .Network = both_open, .Build = 11, .KnownTokens = {"old"}, .HasRecoveryLog = true, .Status = NodeStartStatus::OtherBuild, .EarlierRun = 30, .OpenNodes = {"Beta"}});
    cases.emplace_back(StartCase {.Name = "8: own ended run", .Network = both_open, .KnownTokens = {"older", "old"}, .Status = NodeStartStatus::Admitted, .Continued = true, .EarlierRun = 30, .OpenNodes = {"Beta"}, .Written = continued_fields});
    cases.emplace_back(StartCase {.Name = "8: own ended run with a log, higher build", .Network = own_open, .Build = 11, .Fingerprint = "other", .KnownTokens = {"old"}, .HasRecoveryLog = true, .Status = NodeStartStatus::Admitted, .Continued = true, .EarlierRun = 30, .Written = WithField(WithField(continued_fields, "Build", int64_t {11}), "Fingerprint", string {"other"})});
    cases.emplace_back(StartCase {.Name = "9: new node", .Network = other_open, .Status = NodeStartStatus::Admitted, .OpenNodes = {"Beta"}, .Written = fresh_fields});
    cases.emplace_back(StartCase {.Name = "9: own run closed, its token is still in the file", .Network = own_closed, .KnownTokens = {"old"}, .Status = NodeStartStatus::Admitted, .Written = fresh_fields});
    cases.emplace_back(StartCase {.Name = "9: own run closed, another directory", .Network = own_closed, .Status = NodeStartStatus::Admitted, .Written = fresh_fields});
    cases.emplace_back(StartCase {.Name = "9: higher build in a stopped network", .Network = other_closed, .Build = 11, .Status = NodeStartStatus::Admitted, .Written = WithField(fresh_fields, "Build", int64_t {11})});
    cases.emplace_back(StartCase {.Name = "9: another fingerprint in a stopped network", .Network = other_closed, .Fingerprint = "other", .Status = NodeStartStatus::Admitted, .Written = WithField(fresh_fields, "Fingerprint", string {"other"})});

    for (const StartCase& row : cases) {
        CheckStart(row);
    }
}

TEST_CASE("NodeProtocolCallsOfAStart")
{
    NodeProtocol protocol {NODE};
    Fields expected_version {{"Version", int64_t {45}}};
    Fields fresh_fields {{"Version", NEXT_NUMBER}, {"Alpha/State", string {"Open"}}, {"Alpha/Run", NEXT_NUMBER}, {"Alpha/Token", string {TOKEN}}, {"Alpha/ClaimsFrom", NEXT_NUMBER}};

    SECTION("LostRacesOfTheFirstNodes")
    {
        NodeOperation operation {protocol.BeginStart(MakeStartRequest())};
        AnswerRead(operation, {});
        AnswerNumber(operation, NEXT_NUMBER);
        AnswerDone(operation);
        CHECK(operation.GetCall().Type == NodeCallType::Insert);
        AnswerWrite(operation, false);

        // Neither the number nor the token is needed again while the number is above every other one
        CheckCall(operation, WantedCall {.Type = NodeCallType::Read});
        AnswerRead(operation, WithNode(MakeNetwork(45), "Beta", "Open", 45, 45, "beta"));
        CheckCall(operation, WantedCall {.Type = NodeCallType::Update, .Expected = expected_version, .Doc = fresh_fields});
        AnswerWrite(operation, false);

        // Beta has taken a higher number meanwhile
        AnswerRead(operation, WithNode(MakeNetwork(60), "Beta", "Open", 60, 60, "beta"));
        CheckCall(operation, WantedCall {.Type = NodeCallType::TakeNumber, .MinNumber = 60});
        AnswerNumber(operation, 61);
        Fields later_fields {WithField(WithField(WithField(fresh_fields, "Version", int64_t {61}), "Alpha/Run", int64_t {61}), "Alpha/ClaimsFrom", int64_t {61})};
        CheckCall(operation, WantedCall {.Type = NodeCallType::Update, .Expected = {{"Version", int64_t {60}}}, .Doc = later_fields});
        AnswerWrite(operation, true);

        NodeStartResult result {protocol.FinishStart(operation)};
        CHECK(result.Status == NodeStartStatus::Admitted);
        CHECK(result.Run == 61);
        CHECK(result.NetworkId == "network");
    }

    SECTION("LostRaceOfTheOwnEndedRun")
    {
        // The other node closes its run just before this one gives its own ended run up
        Fields network {WithNode(MakeNetwork(), "Alpha", "Open", 30, 20, "old")};
        NodeStartRequest request {MakeStartRequest({"old"})};
        request.Build = 11;
        NodeOperation operation {protocol.BeginStart(std::move(request))};
        AnswerDone(operation);
        AnswerRead(operation, WithNode(network, "Beta", "Open", 31, 31, "beta"));
        AnswerNumber(operation, NEXT_NUMBER);
        CHECK(operation.GetCall().Doc.Contains("Alpha/ClaimsFrom"));
        AnswerWrite(operation, false);
        AnswerRead(operation, WithNode(WithField(network, "Version", int64_t {45}), "Beta", "Closed", 31, 45, "beta"));

        // The number is there already, the token is not
        CheckCall(operation, WantedCall {.Type = NodeCallType::SaveTokens, .Tokens = {"old", string {TOKEN}}});
        AnswerDone(operation);
        Fields written {WithField(fresh_fields, "Build", int64_t {11})};
        written.erase("Alpha/ClaimsFrom");
        CheckCall(operation, WantedCall {.Type = NodeCallType::Update, .Expected = expected_version, .Doc = written});
        AnswerWrite(operation, true);

        NodeStartResult result {protocol.FinishStart(operation)};
        CHECK(result.Status == NodeStartStatus::Admitted);
        CHECK(result.Continued);
        CHECK(result.EarlierRun == 30);
    }

    SECTION("DroppedStartChangesNothing")
    {
        NodeOperation operation {protocol.BeginStart(MakeStartRequest({"old"}))};
        string text {protocol.Describe()};

        for (int32_t step {0}; step < 5; step++) {
            CAPTURE(operation.Describe());
            REQUIRE_FALSE(operation.IsFinished());
            CHECK(protocol.FinishStart(operation).Status == NodeStartStatus::Failed);
            CHECK(protocol.Describe() == text);

            if (operation.GetCall().Type == NodeCallType::Read) {
                AnswerRead(operation, MakeNetwork());
            }
            else {
                operation.SetAnswer(NodeAnswer {.Applied = true, .Number = NEXT_NUMBER});
            }
        }

        CHECK(protocol.FinishStart(operation).Status == NodeStartStatus::Admitted);
        CHECK_THROWS_AS(protocol.FinishStart(operation), VerificationException);
        CHECK_THROWS_AS(protocol.BeginStart(MakeStartRequest()), VerificationException);
    }

    SECTION("WrongRequests")
    {
        NodeStartRequest request {MakeStartRequest()};
        request.Token = {};
        CHECK_THROWS_AS(protocol.BeginStart(std::move(request)), VerificationException);
        CHECK_THROWS_AS(NodeProtocol {"a/b"}.BeginStart(MakeStartRequest()), VerificationException);
    }

    SECTION("NumberThatIsNotAboveTheVersion")
    {
        NodeOperation operation {protocol.BeginStart(MakeStartRequest())};
        AnswerRead(operation, MakeNetwork());
        string text {operation.Describe()};
        CHECK_THROWS_AS(operation.SetAnswer(NodeAnswer {.Number = NETWORK_VERSION}), VerificationException);
        CHECK(operation.Describe() == text);
    }
}

TEST_CASE("NodeProtocolCallsOfAClaim")
{
    NodeProtocol protocol {MakeRunningNode()};
    DataBaseKey key {ident_t {7}};
    Fields own_claim {MakeClaim(NODE, NEXT_NUMBER)};
    NodeOperation operation {protocol.BeginClaim(key)};
    CheckCall(operation, WantedCall {.Type = NodeCallType::Read, .Owned = key});

    auto check_last_read {[&]() {
        CheckCall(operation, WantedCall {.Type = NodeCallType::Read});

        // Until this answer nobody may raise the writer number
        NodeClaimResult dropped {NodeProtocol {protocol}.FinishClaim(operation)};
        CHECK(dropped.Status == NodeClaimStatus::Failed);
        CHECK(dropped.WriterNumber == 0);

        AnswerRead(operation, MakeNetworkOfRun(55));
        REQUIRE(operation.IsFinished());
        NodeClaimResult result {protocol.FinishClaim(operation)};
        CHECK(result.Status == NodeClaimStatus::Owned);
        CHECK(result.WriterNumber == 55);
        CHECK(protocol.IsHeld(key));
    }};

    auto check_result {[&](NodeClaimStatus status) {
        CAPTURE(operation.Describe());
        REQUIRE(operation.IsFinished());
        NodeClaimResult result {protocol.FinishClaim(operation)};
        CHECK(result.Status == status);
        CHECK(result.WriterNumber == 0);
        CHECK_FALSE(protocol.IsHeld(key));
        CHECK(protocol.IsRunLost() == (status == NodeClaimStatus::RunLost));
    }};

    SECTION("FreePart")
    {
        AnswerRead(operation, {});
        CheckCall(operation, WantedCall {.Type = NodeCallType::LookForRoot, .Owned = key});
        AnswerWrite(operation, true);
        CheckCall(operation, WantedCall {.Type = NodeCallType::Insert, .Owned = key, .Doc = own_claim});
        AnswerWrite(operation, true);
        check_last_read();
    }

    SECTION("FreePartWithoutARootRecord")
    {
        AnswerRead(operation, {});
        AnswerWrite(operation, false);
        check_result(NodeClaimStatus::NotFound);
        CHECK(protocol.GetKeysToRelease().empty());
    }

    SECTION("FreeRole")
    {
        key = string {"Auction"};
        operation = protocol.BeginClaim(key);
        CheckCall(operation, WantedCall {.Type = NodeCallType::Read, .Owned = key});
        AnswerRead(operation, {});
        CheckCall(operation, WantedCall {.Type = NodeCallType::Insert, .Owned = key, .Doc = own_claim});
        AnswerWrite(operation, true);
        check_last_read();
    }

    SECTION("VoidClaimOfAnotherNode")
    {
        for (const auto& [node, run] : {pair<string, int64_t> {"Beta", 30}, pair<string, int64_t> {"Gamma", 32}, pair<string, int64_t> {"Delta", 34}}) {
            CAPTURE(node);
            NodeProtocol copy {protocol};
            NodeOperation claim {operation};
            AnswerRead(claim, MakeClaim(node, run));
            CheckCall(claim, WantedCall {.Type = NodeCallType::Read});
            AnswerRead(claim, MakeNetworkOfRun(55));
            CheckCall(claim, WantedCall {.Type = NodeCallType::Update, .Owned = key, .Expected = MakeClaim(node, run), .Doc = own_claim});
            AnswerWrite(claim, true);
            CheckCall(claim, WantedCall {.Type = NodeCallType::Read});
            AnswerRead(claim, MakeNetworkOfRun(56));
            CHECK(copy.FinishClaim(claim).WriterNumber == 56);
        }
    }

    SECTION("ClaimOfAnotherNode")
    {
        AnswerRead(operation, MakeClaim("Beta", 31));
        CheckCall(operation, WantedCall {.Type = NodeCallType::Read});
        AnswerRead(operation, MakeNetworkOfRun(55));
        CHECK(NodeProtocol {protocol}.FinishClaim(operation).Owner == "Beta");
        check_result(NodeClaimStatus::OtherOwner);
        CHECK(protocol.GetKeysToRelease().empty());
    }

    SECTION("OwnClaimOfAnEarlierRun")
    {
        AnswerRead(operation, MakeClaim(NODE, 30));
        CheckCall(operation, WantedCall {.Type = NodeCallType::Update, .Owned = key, .Expected = MakeClaim(NODE, 30), .Doc = own_claim});
        AnswerWrite(operation, true);
        check_last_read();
    }

    SECTION("OwnClaimOfThisRun")
    {
        AnswerRead(operation, own_claim);
        check_last_read();
    }

    SECTION("OwnClaimOfALaterRun")
    {
        // It belongs to the successor of this process, so it is not written over
        AnswerRead(operation, MakeClaim(NODE, NEXT_NUMBER + 1));
        check_result(NodeClaimStatus::RunLost);
    }

    SECTION("LostRace")
    {
        AnswerRead(operation, {});
        AnswerWrite(operation, true);
        AnswerWrite(operation, false);
        CheckCall(operation, WantedCall {.Type = NodeCallType::Read, .Owned = key});
        AnswerRead(operation, MakeClaim("Gamma", 32));
        AnswerRead(operation, MakeNetworkOfRun());
        AnswerWrite(operation, false);
        CheckCall(operation, WantedCall {.Type = NodeCallType::Read, .Owned = key});
        AnswerRead(operation, {});

        // The part may have been destroyed meanwhile
        CheckCall(operation, WantedCall {.Type = NodeCallType::LookForRoot, .Owned = key});
        AnswerWrite(operation, false);
        check_result(NodeClaimStatus::NotFound);
    }

    SECTION("BrokenRecords")
    {
        NodeOperation claim {operation};
        AnswerRead(claim, WithField(MakeClaim("Beta", 31), "Run", string {"31"}));
        CHECK(NodeProtocol {protocol}.FinishClaim(claim).Status == NodeClaimStatus::BrokenRecord);

        AnswerRead(operation, MakeClaim("Beta", 31));
        AnswerRead(operation, WithField(MakeNetworkOfRun(), "Format", int64_t {2}));
        check_result(NodeClaimStatus::BrokenRecord);
        CHECK(protocol.GetKeysToRelease().empty());
    }

    SECTION("BrokenNetworkRecordAfterTheWrite")
    {
        // The claim is in the storage, so somebody has to take it back
        operation = FinishClaimOfFreePart(operation, WithField(MakeNetworkOfRun(), "Format", int64_t {2}));
        check_result(NodeClaimStatus::BrokenRecord);
        CHECK(protocol.GetKeysToRelease() == vector<DataBaseKey> {key});
    }

    SECTION("OwnRunIsOver")
    {
        Fields closed {WithField(MakeNetworkOfRun(), "Alpha/State", string {"Closed"})};
        Fields taken {WithNode(MakeNetworkOfRun(60), "Alpha", "Open", 60, NEXT_NUMBER, "other")};
        Fields foreign {WithNode(MakeNetwork(), "Beta", "Open", 31, 31, "beta")};

        for (const Fields& network : {closed, taken, foreign, Fields {}}) {
            NodeProtocol copy {protocol};
            CHECK(copy.FinishClaim(FinishClaimOfFreePart(operation, network)).Status == NodeClaimStatus::RunLost);
            CHECK(copy.IsRunLost());
        }

        // The read before the write only tells whose claim counts, and without a network record none does
        AnswerRead(operation, MakeClaim("Beta", 31));
        AnswerRead(operation, {});
        CheckCall(operation, WantedCall {.Type = NodeCallType::Update, .Owned = key, .Expected = MakeClaim("Beta", 31), .Doc = own_claim});
        AnswerWrite(operation, true);
        AnswerRead(operation, {});
        check_result(NodeClaimStatus::RunLost);
    }
}

TEST_CASE("NodeProtocolCallsOfAReleaseAndOfTheEnd")
{
    Fields expected_version {{"Version", int64_t {55}}};

    SECTION("Release")
    {
        DataBaseKey key {GENERATE(DataBaseKey {ident_t {7}}, DataBaseKey {string {"Auction"}})};
        bool applied {GENERATE(true, false)};
        NodeProtocol protocol {MakeRunningNode()};
        REQUIRE(protocol.FinishClaim(protocol.BeginClaim(key)).Status == NodeClaimStatus::Failed);

        NodeOperation operation {protocol.BeginRelease(key)};
        CheckCall(operation, WantedCall {.Type = NodeCallType::Delete, .Owned = key, .Expected = MakeClaim(NODE, NEXT_NUMBER), .Order = DataBaseChangeOrder::AfterQueue});
        AnswerWrite(operation, applied);
        CHECK(operation.IsFinished());
        protocol.FinishRelease(operation);
        CHECK(protocol.GetKeysToRelease().empty());
    }

    SECTION("OldClaims")
    {
        NodeProtocol protocol {MakeRunningNode(true)};
        NodeOperation operation {protocol.BeginDropOldClaims()};
        CheckCall(operation, WantedCall {.Type = NodeCallType::Read});
        AnswerRead(operation, MakeNetworkOfRun(55, 20));
        CheckCall(operation, WantedCall {.Type = NodeCallType::TakeNumber, .MinNumber = 55});
        AnswerNumber(operation, 57);
        Fields written {{"Version", int64_t {57}}, {"Alpha/ClaimsFrom", NEXT_NUMBER}};
        CheckCall(operation, WantedCall {.Type = NodeCallType::Update, .Expected = expected_version, .Doc = written});
        AnswerWrite(operation, false);
        AnswerRead(operation, MakeNetworkOfRun(56, 20));
        CheckCall(operation, WantedCall {.Type = NodeCallType::Update, .Expected = {{"Version", int64_t {56}}}, .Doc = written});
        CHECK_FALSE(protocol.FinishDropOldClaims(operation));
        CHECK_FALSE(protocol.BeginDropOldClaims().IsFinished());
        AnswerWrite(operation, true);
        CHECK(protocol.FinishDropOldClaims(operation));

        NodeOperation nothing {protocol.BeginDropOldClaims()};
        CHECK(nothing.IsFinished());
        CHECK(protocol.FinishDropOldClaims(nothing));
    }

    SECTION("Close")
    {
        NodeProtocol protocol {MakeRunningNode()};
        NodeOperation operation {protocol.BeginClose()};
        CheckCall(operation, WantedCall {.Type = NodeCallType::Read});
        AnswerRead(operation, MakeNetworkOfRun(55));
        CheckCall(operation, WantedCall {.Type = NodeCallType::TakeNumber, .MinNumber = 55});
        AnswerNumber(operation, 57);
        Fields written {{"Version", int64_t {57}}, {"Alpha/State", string {"Closed"}}, {"Alpha/ClaimsFrom", int64_t {57}}};
        CheckCall(operation, WantedCall {.Type = NodeCallType::Update, .Expected = expected_version, .Doc = written, .Order = DataBaseChangeOrder::AfterQueue});
        AnswerWrite(operation, false);
        CheckCall(operation, WantedCall {.Type = NodeCallType::Read});
        AnswerRead(operation, MakeNetworkOfRun(58));
        CheckCall(operation, WantedCall {.Type = NodeCallType::TakeNumber, .MinNumber = 58});
        CHECK_FALSE(NodeProtocol {protocol}.FinishClose(operation));
        AnswerNumber(operation, 59);
        AnswerWrite(operation, true);
        CheckCall(operation, WantedCall {.Type = NodeCallType::SaveTokens});

        // The run is closed even if its tokens stay in the file
        CHECK(NodeProtocol {protocol}.FinishClose(operation));
        AnswerDone(operation);
        CHECK(operation.IsFinished());
        CHECK(protocol.FinishClose(operation));
        CHECK_THROWS_AS(protocol.BeginClose(), VerificationException);
    }

    SECTION("OwnRunIsOver")
    {
        Fields closed {WithField(MakeNetworkOfRun(), "Alpha/State", string {"Closed"})};
        Fields taken {WithNode(MakeNetworkOfRun(60), "Alpha", "Open", 60, 20, "other")};

        for (const Fields& network : {closed, taken, Fields {}}) {
            NodeProtocol protocol {MakeRunningNode(true)};
            NodeProtocol closing {protocol};
            NodeOperation drop {protocol.BeginDropOldClaims()};
            AnswerRead(drop, network);
            CHECK(drop.IsFinished());
            CHECK_FALSE(protocol.FinishDropOldClaims(drop));
            CHECK(protocol.IsRunLost());
            CHECK(protocol.BeginDropOldClaims().IsFinished());

            NodeOperation close {closing.BeginClose()};
            AnswerRead(close, network);
            CHECK(close.IsFinished());
            CHECK_FALSE(closing.FinishClose(close));
            CHECK(closing.IsRunLost());
        }
    }

    SECTION("BrokenNetworkRecord")
    {
        // Nobody can tell whether the run is over
        Fields network {WithField(MakeNetworkOfRun(), "Format", int64_t {2})};
        NodeProtocol protocol {MakeRunningNode(true)};
        NodeOperation drop {protocol.BeginDropOldClaims()};
        AnswerRead(drop, network);
        CHECK(drop.IsFinished());
        CHECK_FALSE(protocol.FinishDropOldClaims(drop));
        CHECK_FALSE(protocol.IsRunLost());

        NodeOperation close {protocol.BeginClose()};
        AnswerRead(close, network);
        CHECK(close.IsFinished());
        CHECK_FALSE(protocol.FinishClose(close));
        CHECK_FALSE(protocol.IsRunLost());
    }

    SECTION("NothingToClose")
    {
        NodeProtocol protocol {NODE};
        NodeOperation operation {protocol.BeginClose()};
        CHECK(operation.IsFinished());
        CHECK_FALSE(protocol.FinishClose(operation));
    }

    SECTION("FinishedOperationHasNoCall")
    {
        NodeProtocol protocol {MakeRunningNode()};
        NodeOperation operation {protocol.BeginDropOldClaims()};
        CHECK(operation.IsFinished());
        CHECK_THROWS_AS(operation.GetCall(), VerificationException);
        CHECK_THROWS_AS(operation.SetAnswer(NodeAnswer {}), VerificationException);
    }
}

TEST_CASE("NodeProtocolTableOfKeys")
{
    DataBaseKey key {ident_t {7}};
    NodeProtocol source {MakeRunningNode()};
    NodeOperation dropped_claim {source.BeginClaim(key)};
    NodeOperation owned_claim {FinishClaimOfFreePart(dropped_claim, MakeNetworkOfRun())};
    NodeOperation refused_claim {dropped_claim};
    AnswerRead(refused_claim, {});
    AnswerWrite(refused_claim, false);
    REQUIRE(source.FinishClaim(dropped_claim).Status == NodeClaimStatus::Failed);
    NodeOperation dropped_release {source.BeginRelease(key)};
    NodeOperation finished_release {dropped_release};
    AnswerWrite(finished_release, true);

    using Event = function<void(NodeProtocol&)>;
    using KeyStates = array<optional<TestKeyState>, 6>;

    // In the order of the states: none, claiming, held, unused, unsure, releasing. Without a next state the event has to throw
    auto check_event {[&key](string_view name, const Event& event, const KeyStates& next_states) {
        for (size_t i {0}; i < next_states.size(); i++) {
            NodeProtocol protocol {MakeNodeWithKey(key, static_cast<TestKeyState>(i))};
            string text {protocol.Describe()};
            CAPTURE(name, text);

            if (next_states[i]) {
                event(protocol);
                CHECK(GetTestKeyState(protocol) == *next_states[i]);
            }
            else {
                CHECK_THROWS_AS(event(protocol), VerificationException);
                CHECK(protocol.Describe() == text);
            }
        }
    }};

    constexpr auto NONE {TestKeyState::None};
    constexpr auto CLAIMING {TestKeyState::Claiming};
    constexpr auto HELD {TestKeyState::Held};
    constexpr auto UNUSED {TestKeyState::Unused};
    constexpr auto UNSURE {TestKeyState::Unsure};
    constexpr auto RELEASING {TestKeyState::Releasing};
    constexpr optional<TestKeyState> THROWS {};

    check_event("BeginClaim", [&key](NodeProtocol& protocol) { (void)protocol.BeginClaim(key); }, KeyStates {CLAIMING, CLAIMING, HELD, HELD, CLAIMING, RELEASING});
    check_event("RegisterPart", [](NodeProtocol& protocol) { (void)protocol.RegisterPart(ident_t {7}); }, KeyStates {HELD, THROWS, HELD, HELD, THROWS, THROWS});
    check_event("DropNewPart", [](NodeProtocol& protocol) { protocol.DropNewPart(ident_t {7}); }, KeyStates {THROWS, THROWS, UNSURE, THROWS, THROWS, THROWS});
    check_event("Release", [&key](NodeProtocol& protocol) { protocol.Release(key); }, KeyStates {THROWS, THROWS, UNUSED, THROWS, THROWS, THROWS});
    check_event("BeginRelease", [&key](NodeProtocol& protocol) { (void)protocol.BeginRelease(key); }, KeyStates {NONE, CLAIMING, HELD, RELEASING, RELEASING, THROWS});
    check_event("FinishClaim, owned", [&owned_claim](NodeProtocol& protocol) { (void)protocol.FinishClaim(owned_claim); }, KeyStates {THROWS, HELD, THROWS, THROWS, THROWS, THROWS});
    check_event("FinishClaim, dropped", [&dropped_claim](NodeProtocol& protocol) { (void)protocol.FinishClaim(dropped_claim); }, KeyStates {THROWS, UNSURE, THROWS, THROWS, THROWS, THROWS});
    check_event("FinishClaim, refused", [&refused_claim](NodeProtocol& protocol) { (void)protocol.FinishClaim(refused_claim); }, KeyStates {THROWS, NONE, THROWS, THROWS, THROWS, THROWS});
    check_event("FinishRelease, finished", [&finished_release](NodeProtocol& protocol) { protocol.FinishRelease(finished_release); }, KeyStates {THROWS, THROWS, THROWS, THROWS, THROWS, NONE});
    check_event("FinishRelease, dropped", [&dropped_release](NodeProtocol& protocol) { protocol.FinishRelease(dropped_release); }, KeyStates {THROWS, THROWS, THROWS, THROWS, THROWS, UNSURE});

    SECTION("AnswersWithoutARequest")
    {
        for (const auto& [state, status] : {pair {CLAIMING, NodeClaimStatus::Busy}, pair {HELD, NodeClaimStatus::AlreadyHeld}, pair {UNUSED, NodeClaimStatus::Owned}, pair {RELEASING, NodeClaimStatus::Busy}}) {
            NodeProtocol protocol {MakeNodeWithKey(key, state)};
            NodeOperation claim {protocol.BeginClaim(key)};
            CHECK(claim.IsFinished());
            string text {protocol.Describe()};
            NodeClaimResult result {protocol.FinishClaim(claim)};
            CHECK(result.Status == status);
            CHECK(result.WriterNumber == 0);
            CHECK(protocol.Describe() == text);
        }

        for (TestKeyState state : {NONE, CLAIMING, HELD}) {
            NodeProtocol protocol {MakeNodeWithKey(key, state)};
            NodeOperation release {protocol.BeginRelease(key)};
            CHECK(release.IsFinished());
            protocol.FinishRelease(release);
            CHECK(GetTestKeyState(protocol) == state);
        }
    }

    SECTION("RecordOfANewPart")
    {
        NodeProtocol protocol {MakeRunningNode()};
        optional<AnyData::Document> record {protocol.RegisterPart(ident_t {7})};
        REQUIRE(record);
        CHECK(*record == MakeDocument(MakeClaim(NODE, NEXT_NUMBER)));
        CHECK_FALSE(protocol.RegisterPart(ident_t {7}));

        // Its release was not sent, so the storage has the record already
        protocol.Release(key);
        CHECK_FALSE(protocol.RegisterPart(ident_t {7}));

        // Nobody knows whether this record has reached the storage, so it goes away before the next one is made
        protocol.DropNewPart(ident_t {7});
        CHECK(protocol.GetKeysToRelease() == vector<DataBaseKey> {key});
        NodeOperation release {protocol.BeginRelease(key)};
        AnswerWrite(release, false);
        protocol.FinishRelease(release);
        CHECK(protocol.RegisterPart(ident_t {7}) == record);
        CHECK_THROWS_AS(NodeProtocol {NODE}.RegisterPart(ident_t {7}), VerificationException);
    }

    SECTION("Queries")
    {
        NodeProtocol protocol {MakeRunningNode()};

        for (int64_t id : {9, 2, 5, 4, 3}) {
            (void)protocol.RegisterPart(ident_t {id});
        }
        for (string_view role : {"Weather", "Auction", "Market"}) {
            NodeOperation claim {protocol.BeginClaim(string {role})};
            AnswerRead(claim, {});
            AnswerWrite(claim, true);
            AnswerRead(claim, MakeNetworkOfRun());
            REQUIRE(protocol.FinishClaim(claim).Status == NodeClaimStatus::Owned);
        }

        protocol.Release(string {"Market"});
        protocol.Release(ident_t {9});
        protocol.Release(ident_t {4});
        protocol.Release(ident_t {3});
        protocol.FinishRelease(protocol.BeginRelease(ident_t {4}));
        NodeOperation release {protocol.BeginRelease(ident_t {3})};
        NodeOperation claim {protocol.BeginClaim(ident_t {8})};
        NodeOperation role_claim {protocol.BeginClaim(string {"Harbor"})};

        CHECK(protocol.IsHeld(ident_t {2}));
        CHECK_FALSE(protocol.IsHeld(ident_t {9}));
        CHECK_FALSE(protocol.IsHeld(ident_t {8}));
        CHECK_FALSE(protocol.IsHeld(string {"Harbor"}));
        CHECK(protocol.IsHeld(string {"Auction"}));
        CHECK(protocol.IsInProgress(ident_t {3}));
        CHECK(protocol.IsInProgress(ident_t {8}));
        CHECK(protocol.IsInProgress(string {"Harbor"}));

        for (const DataBaseKey& other_key : {DataBaseKey {ident_t {2}}, DataBaseKey {ident_t {4}}, DataBaseKey {ident_t {9}}, DataBaseKey {ident_t {11}}, DataBaseKey {string {"Market"}}}) {
            CHECK_FALSE(protocol.IsInProgress(other_key));
        }

        CHECK(protocol.GetKeysToRelease() == vector<DataBaseKey> {string {"Market"}, ident_t {9}, ident_t {4}});

        NodeKeyStats stats {protocol.GetKeyStats()};
        CHECK(stats.HeldParts == 2);
        CHECK(stats.HeldRoles == vector<string> {"Auction", "Weather"});
        CHECK(stats.WaitingReleases == 4);
    }

    SECTION("OrderOfReleases")
    {
        // What has been unloaded with a location goes away before the location does
        NodeProtocol protocol {MakeRunningNode()};

        for (int64_t id : {1, 2, 3, 4}) {
            (void)protocol.RegisterPart(ident_t {id});
        }
        for (int64_t id : {4, 2, 3, 1}) {
            protocol.Release(ident_t {id});
        }

        CHECK(protocol.GetKeysToRelease() == vector<DataBaseKey> {ident_t {4}, ident_t {2}, ident_t {3}, ident_t {1}});

        // A key that the storage always refuses must not hold up the others
        protocol.FinishRelease(protocol.BeginRelease(ident_t {4}));
        CHECK(protocol.GetKeysToRelease() == vector<DataBaseKey> {ident_t {2}, ident_t {3}, ident_t {1}, ident_t {4}});

        // Taken back and released once more
        REQUIRE(protocol.FinishClaim(protocol.BeginClaim(ident_t {2})).Status == NodeClaimStatus::Owned);
        CHECK(protocol.GetKeysToRelease() == vector<DataBaseKey> {ident_t {3}, ident_t {1}, ident_t {4}});
        protocol.Release(ident_t {2});
        CHECK(protocol.GetKeysToRelease() == vector<DataBaseKey> {ident_t {3}, ident_t {1}, ident_t {4}, ident_t {2}});

        NodeOperation dropped_claim_of_role {protocol.BeginClaim(string {"Market"})};
        (void)protocol.FinishClaim(dropped_claim_of_role);
        (void)protocol.RegisterPart(ident_t {5});
        protocol.DropNewPart(ident_t {5});
        CHECK(protocol.GetKeysToRelease() == vector<DataBaseKey> {ident_t {3}, ident_t {1}, ident_t {4}, ident_t {2}, string {"Market"}, ident_t {5}});
        CHECK(string_view {protocol.Describe()}.ends_with(R"(, to release part 3 part 1 part 4 part 2 role "Market" part 5)"));
    }

    SECTION("EndOfTheRun")
    {
        for (bool is_lost : {false, true}) {
            CAPTURE(is_lost);
            NodeProtocol protocol {MakeRunningNode(true)};
            NodeOperation claim {protocol.BeginClaim(ident_t {8})};
            NodeOperation other_claim {protocol.BeginClaim(ident_t {9})};
            NodeOperation drop {protocol.BeginDropOldClaims()};
            (void)protocol.RegisterPart(ident_t {7});
            (void)protocol.RegisterPart(ident_t {10});
            protocol.Release(ident_t {10});
            NodeOperation release {protocol.BeginRelease(ident_t {10})};

            if (is_lost) {
                CHECK(protocol.FinishClaim(FinishClaimOfFreePart(other_claim, {})).Status == NodeClaimStatus::RunLost);
            }
            else {
                (void)protocol.BeginClose();
            }

            string text {protocol.Describe()};
            CHECK(protocol.IsRunLost() == is_lost);
            CHECK_FALSE(protocol.IsHeld(key));
            CHECK(protocol.GetKeysToRelease().empty());

            // Who has closed its own run and finds it closed has not lost it
            for (const Fields& network : {MakeNetworkOfRun(), WithField(MakeNetworkOfRun(), "Alpha/State", string {"Closed"})}) {
                CHECK(protocol.FinishClaim(FinishClaimOfFreePart(claim, network)).Status == (is_lost ? NodeClaimStatus::RunLost : NodeClaimStatus::NoRun));
            }

            AnswerRead(drop, WithField(MakeNetworkOfRun(), "Alpha/State", string {"Closed"}));
            CHECK_FALSE(protocol.FinishDropOldClaims(drop));
            CHECK(protocol.FinishClaim(protocol.BeginClaim(key)).Status == NodeClaimStatus::NoRun);
            AnswerWrite(release, true);
            protocol.FinishRelease(release);
            protocol.Release(key);
            protocol.DropNewPart(ident_t {7});
            CHECK(protocol.BeginRelease(key).IsFinished());
            CHECK(protocol.BeginDropOldClaims().IsFinished());
            CHECK_THROWS_AS(protocol.RegisterPart(ident_t {11}), VerificationException);
            CHECK(protocol.Describe() == text);
        }
    }

    SECTION("OperationsOfOthers")
    {
        NodeProtocol protocol {MakeRunningNode()};
        NodeOperation claim {protocol.BeginClaim(key)};
        CHECK_THROWS_AS(protocol.FinishRelease(claim), VerificationException);
        CHECK_THROWS_AS(protocol.FinishStart(claim), VerificationException);
        CHECK_THROWS_AS(protocol.FinishDropOldClaims(claim), VerificationException);
        CHECK_THROWS_AS(protocol.FinishClose(claim), VerificationException);
        CHECK_THROWS_AS(protocol.FinishClaim(protocol.BeginDropOldClaims()), VerificationException);
        CHECK_THROWS_AS(NodeProtocol {"Beta"}.FinishClaim(claim), VerificationException);
        CHECK_THROWS_AS(NodeProtocol {NODE}.FinishClaim(claim), VerificationException); // Without the run of the operation
        CHECK_THROWS_AS(NodeProtocol {"Beta"}.FinishRelease(dropped_release), VerificationException);
        CHECK_THROWS_AS(NodeProtocol {"Beta"}.FinishStart(NodeProtocol {NODE}.BeginStart(MakeStartRequest())), VerificationException);
    }
}

TEST_CASE("NodeProtocolDescriptions")
{
    // The enumeration of the orders takes equal texts for equal states, so no field may be missing
    SECTION("Start")
    {
        NodeStartRequest request {MakeStartRequest({"old", "older"})};
        request.HasRecoveryLog = true;
        NodeOperation operation {NodeProtocol {NODE}.BeginStart(std::move(request))};
        AnswerDone(operation);
        AnswerRead(operation, WithNode(WithNode(MakeNetwork(), "Alpha", "Open", 30, 20, "old"), "Beta", "Open", 31, 32, "beta"));
        AnswerNumber(operation, NEXT_NUMBER);
        string start {R"(Start of node "Alpha", run 0, token "new", step )"};
        string request_text {R"(, calls true, build 10, fingerprint "print", known tokens ["old", "older"], recovery log true)"};
        string result_text {R"(, continued true, earlier run 30, closed false, network id "network", network build 10, network fingerprint "print", open nodes ["Beta"], number 50)"};
        string network_text {R"(, network [id "network", version 40, build 10, fingerprint "print", "Alpha" Open run 30 claims from 20 token "old", "Beta" Open run 31 claims from 32 token "beta"], run lost false)"};
        CHECK(operation.Describe() == start + "SaveTokens" + request_text + ", tokens saved false, status 1, new run 0" + result_text + network_text + ", done false");
        AnswerDone(operation);
        CHECK(operation.Describe() == start + "WriteNetwork" + request_text + ", tokens saved true, status 1, new run 0" + result_text + network_text + ", done false");
        AnswerWrite(operation, true);
        CHECK(operation.Describe() == start + "Finished" + request_text + ", tokens saved true, status 1, new run 50" + result_text + network_text + ", done true");
    }

    SECTION("Claim")
    {
        NodeProtocol protocol {MakeRunningNode()};
        NodeOperation refused {protocol.BeginClaim(ident_t {7})};
        AnswerRead(refused, MakeClaim("Beta", 31));
        string claim {R"(Claim of node "Alpha", run 50, token "new", step )"};
        CHECK(refused.Describe() == claim + R"(ReadOwner, calls true, key part 7, claim [node "Beta", run 31], status 0, owner "", writer number 0, number 0, network none, run lost false, done false)");
        AnswerRead(refused, WithNode(MakeNetwork(), "Beta", "Closed", 31, 31, "beta"));
        string network_text {R"(network [id "network", version 40, build 10, fingerprint "print", "Beta" Closed run 31 claims from 31 token "beta"])"};
        CHECK(refused.Describe() == claim + R"(Finished, calls true, key part 7, claim [node "Beta", run 31], status 4, owner "Beta", writer number 0, number 0, )" + network_text + ", run lost false, done false");

        NodeOperation owned {FinishClaimOfFreePart(protocol.BeginClaim(ident_t {8}), WithNode(MakeNetwork(55), "Alpha", "Open", NEXT_NUMBER, NEXT_NUMBER, TOKEN))};
        CHECK(owned.Describe().find(R"(key part 8, claim [node "Alpha", run 50], status 1, owner "", writer number 55)") != string::npos);
        NodeOperation lost {FinishClaimOfFreePart(protocol.BeginClaim(ident_t {9}), {})};
        CHECK(lost.Describe().find("status 7") != string::npos);
        CHECK(lost.Describe().find("run lost true") != string::npos);
    }

    SECTION("Protocol")
    {
        NodeProtocol protocol {MakeRunningNode(true)};
        (void)protocol.BeginClaim(string {"Auction"});
        (void)protocol.RegisterPart(ident_t {8});
        (void)protocol.RegisterPart(ident_t {7});
        protocol.Release(ident_t {7});
        CHECK(protocol.Describe() == R"(Node "Alpha", phase Running, run 50, token "new", old claims true, part 7 Unused, part 8 Held, role "Auction" Claiming, to release part 7)");
        (void)protocol.BeginClose();
        CHECK(protocol.Describe() == R"(Node "Alpha", phase Closing, run 50, token "new", old claims true)");
    }

    SECTION("NamesWithQuotes")
    {
        // The quotes in a name must not look like the end of it
        NodeProtocol first {MakeRunningNode()};
        NodeProtocol second {first};
        (void)first.BeginClaim(string {"a\" Claiming, role \"b"});
        (void)second.BeginClaim(string {"a"});
        (void)second.BeginClaim(string {"b"});
        CHECK(first.Describe() != second.Describe());
    }
}

TEST_CASE("NodeProtocolOfASingleServer")
{
    NodeProtocol protocol {""};
    DataBaseKey part {ident_t {7}};
    DataBaseKey role {string {"Auction"}};
    CHECK_FALSE(protocol.IsNetwork());
    CHECK(NodeProtocol {NODE}.IsNetwork());
    CHECK(protocol.GetRun() == 0);

    // The server may skip the start
    if (GENERATE(true, false)) {
        NodeOperation start {protocol.BeginStart(NodeStartRequest {})};
        CHECK(start.IsFinished());
        CHECK(protocol.FinishStart(start).Status == NodeStartStatus::Admitted);
        NodeOperation drop {protocol.BeginDropOldClaims()};
        CHECK(drop.IsFinished());
        CHECK(protocol.FinishDropOldClaims(drop));
    }

    for (const DataBaseKey& key : {part, role}) {
        NodeOperation claim {protocol.BeginClaim(key)};
        CHECK(claim.IsFinished());
        NodeClaimResult result {protocol.FinishClaim(claim)};
        CHECK(result.Status == NodeClaimStatus::Owned);
        CHECK(result.WriterNumber == 0);
        CHECK(protocol.IsHeld(key));
        CHECK(protocol.FinishClaim(protocol.BeginClaim(key)).Status == NodeClaimStatus::AlreadyHeld);

        protocol.Release(key);
        CHECK_FALSE(protocol.IsHeld(key));
        CHECK(protocol.GetKeysToRelease().empty());
        CHECK(protocol.GetKeyStats().WaitingReleases == 0);
        NodeOperation release {protocol.BeginRelease(key)};
        CHECK(release.IsFinished());
        protocol.FinishRelease(release);
        CHECK_THROWS_AS(protocol.Release(key), VerificationException);
    }

    CHECK_FALSE(protocol.RegisterPart(ident_t {8}));
    CHECK(protocol.IsHeld(ident_t {8}));
    CHECK_FALSE(protocol.RegisterPart(ident_t {8}));
    CHECK(protocol.GetKeyStats().HeldParts == 1);
    CHECK_FALSE(protocol.IsInProgress(ident_t {8}));
    protocol.DropNewPart(ident_t {8});
    CHECK(protocol.GetKeyStats().HeldParts == 0);
    CHECK(protocol.GetKeysToRelease().empty());

    NodeOperation close {protocol.BeginClose()};
    CHECK(close.IsFinished());
    CHECK(protocol.FinishClose(close));
    CHECK_FALSE(protocol.IsRunLost());
    CHECK(protocol.FinishClaim(protocol.BeginClaim(part)).Status == NodeClaimStatus::NoRun);
}

namespace
{
    constexpr size_t THREAD_NODES {4};
    constexpr size_t COMMON_KEYS {4}; // Parts that exist from the beginning, the last key is a role
    constexpr size_t ROLE_INDEX {COMMON_KEYS - 1};
    constexpr size_t ROUNDS_PER_NODE {4};
    constexpr size_t MAX_CALLS {100000}; // Of one operation, far more than the races of all nodes can cost

    template<typename T>
    auto OverrideNetworkSetting(const T& setting) noexcept -> ptr<T>
    {
        return const_cast<T*>(&setting);
    }

    auto GetSharedProviders() -> vector<string>
    {
        vector<string> providers {"Memory"};
#if FO_DATABASE_SQLITE
        providers.emplace_back("SQLite");
#endif
#if FO_DATABASE_MONGO
        if (nptr<const char> uri {std::getenv("FO_TEST_MONGO_URI")}; uri && string_view {uri.get()}.starts_with("mongodb://127.0.0.1:")) {
            providers.emplace_back("Mongo");
        }
#endif
        return providers;
    }

    // A database that several nodes keep open at once, with a collection for the root records of the parts
    class NetworkStorage final
    {
    public:
        explicit NetworkStorage(string_view provider)
        {
            static std::atomic_int32_t storage_number {};
            _name = strex("fo_network_{}_{}", std::chrono::system_clock::now().time_since_epoch().count(), ++storage_number).str();

            _settings.SetupDefaultSettings();
            *OverrideNetworkSetting(_settings.DataBase.OpLogEnabled) = false;
            *OverrideNetworkSetting(_settings.DataBase.PanicShutdownTimeout) = std::numeric_limits<int32_t>::max();

            if (provider == "Memory") {
                _connection = strex("Memory {}", _name).str();
                _anchor = Open();
            }
#if FO_DATABASE_MONGO
            else if (provider == "Mongo") {
                _mongoUri = std::getenv("FO_TEST_MONGO_URI");
                _connection = strex("Mongo {} {}", _mongoUri, _name).str();
            }
#endif
            else {
                _dir = strex("{}/{}", fs::path_to_string(std::filesystem::temp_directory_path()), _name).str();
                _connection = strex("{} {}", provider, _dir).str();
            }
        }

        NetworkStorage(const NetworkStorage&) = delete;
        NetworkStorage(NetworkStorage&&) noexcept = delete;
        auto operator=(const NetworkStorage&) = delete;
        auto operator=(NetworkStorage&&) noexcept = delete;

        ~NetworkStorage()
        {
            if (!_dir.empty()) {
                std::error_code ec {};
                std::filesystem::remove_all(std::filesystem::path {fs::make_path(_dir)}, ec);
            }

#if FO_DATABASE_MONGO
            if (!_mongoUri.empty()) {
                auto client {make_nptr(mongoc_client_new(_mongoUri.c_str()))};

                if (client) {
                    auto database {make_ptr(mongoc_client_get_database(client.get(), _name.c_str()))};
                    (void)mongoc_database_drop(database.get(), nullptr);
                    mongoc_database_destroy(database.get());
                    mongoc_client_destroy(client.get());
                }
            }
#endif
        }

        [[nodiscard]] auto Network() const noexcept -> hstring { return _network; }
        [[nodiscard]] auto Parts() const noexcept -> hstring { return _parts; }
        [[nodiscard]] auto Roles() const noexcept -> hstring { return _roles; }
        [[nodiscard]] auto Counters() const noexcept -> hstring { return _counters; }
        [[nodiscard]] auto Roots() const noexcept -> hstring { return _roots; }
        [[nodiscard]] auto PanicCount() const noexcept -> int32_t { return _panicCount; }

        auto Open() -> DataBase
        {
            DataBaseCollectionSchemas schemas {{_network, DataBaseKeyType::String}, {_parts, DataBaseKeyType::IntId}, {_roles, DataBaseKeyType::String}, {_counters, DataBaseKeyType::String}, {_roots, DataBaseKeyType::IntId}};
            return ConnectToDataBase(&_settings, _connection, schemas, [this]() { ++_panicCount; });
        }

    private:
        GlobalSettings _settings {false};
        hash_storage _hashes {};
        hstring _network {_hashes.to_hashed_string(NETWORK_COLLECTION)};
        hstring _parts {_hashes.to_hashed_string(PARTS_COLLECTION)};
        hstring _roles {_hashes.to_hashed_string(ROLES_COLLECTION)};
        hstring _counters {_hashes.to_hashed_string("NetworkCounters")};
        hstring _roots {_hashes.to_hashed_string("network_roots")};
        string _name {};
        string _connection {};
        string _dir {};
        string _mongoUri {};
        std::atomic_int32_t _panicCount {};
        optional<DataBase> _anchor {}; // Keeps the records of a storage that lives in memory
    };

    // Runs the operations of one node on a database, as a server does
    class StorageNode final
    {
    public:
        explicit StorageNode(ptr<NetworkStorage> storage, string_view name) :
            _storage {storage},
            _name {name}
        {
        }

        [[nodiscard]] auto Db() -> DataBase& { return *_db; }
        [[nodiscard]] auto Protocol() -> NodeProtocol& { return *_protocol; }

        auto Start(int64_t build = 10, bool has_recovery_log = false) -> NodeStartResult
        {
            _db = _storage->Open();
            _protocol.emplace(_name);
            NodeOperation operation {_protocol->BeginStart(NodeStartRequest {.Build = build, .Fingerprint = "print", .Token = strex("{}-{}", _name, ++_starts), .KnownTokens = _tokens, .HasRecoveryLog = has_recovery_log})};
            Run(operation);

            NodeStartResult result {_protocol->FinishStart(operation)};

            if (result.Status == NodeStartStatus::Admitted) {
                _db->RaiseWriterNumber(result.Run);
                _db->StartCommitChanges();
            }

            return result;
        }

        auto DropOldClaims() -> bool
        {
            NodeOperation operation {_protocol->BeginDropOldClaims()};
            Run(operation);
            return _protocol->FinishDropOldClaims(operation);
        }

        auto Claim(const DataBaseKey& key) -> NodeClaimResult
        {
            NodeOperation operation {_protocol->BeginClaim(key)};
            Run(operation);

            NodeClaimResult result {_protocol->FinishClaim(operation)};
            _db->RaiseWriterNumber(result.WriterNumber);
            return result;
        }

        void CreatePart(ident_t id, int64_t value)
        {
            optional<AnyData::Document> claim {_protocol->RegisterPart(id)};
            FO_VERIFY_AND_THROW(claim, "New part of a network has no claim record", id);

            _db->Insert(_storage->Parts(), id, *claim);
            _db->Insert(_storage->Roots(), id, MakeDocument({{"Value", value}}));
        }

        void RunReleases()
        {
            for (const DataBaseKey& key : _protocol->GetKeysToRelease()) {
                NodeOperation operation {_protocol->BeginRelease(key)};
                Run(operation);
                _protocol->FinishRelease(operation);
            }
        }

        auto Stop() -> bool
        {
            FO_VERIFY_AND_THROW(_db->WaitCommitChanges(), "Changes of a node have not reached the storage", _name);

            NodeOperation operation {_protocol->BeginClose()};
            Run(operation);
            return _protocol->FinishClose(operation);
        }

        // The process ends and leaves its tokens, its run and its claims
        void Crash()
        {
            _protocol.reset();
            _db.reset();
        }

    private:
        void Run(NodeOperation& operation)
        {
            for (size_t calls {0}; !operation.IsFinished(); calls++) {
                FO_VERIFY_AND_THROW(calls < MAX_CALLS, "Operation of a node does not end", _name, operation.Describe());
                operation.SetAnswer(ExecuteCall(operation.GetCall()));
            }
        }

        auto ExecuteCall(const NodeCall& call) -> NodeAnswer
        {
            DataBaseKey key {call.Owned.value_or(DataBaseKey {string {NETWORK_RECORD_KEY}})};
            hstring collection {!call.Owned ? _storage->Network() : std::holds_alternative<ident_t>(key) ? _storage->Parts() : _storage->Roles()};
            NodeAnswer answer {};

            switch (call.Type) {
            case NodeCallType::WaitOldWrites:
                // A closed database has nothing on its way
                break;
            case NodeCallType::SaveTokens:
                _tokens = call.Tokens;
                break;
            case NodeCallType::TakeNumber:
                answer.Number = _db->AdvanceCounter(_storage->Counters(), string {NETWORK_NUMBERS_KEY}, 1, call.MinNumber) + 1;
                break;
            case NodeCallType::Read:
                answer.Doc = _db->Get(collection, key);
                break;
            case NodeCallType::LookForRoot:
                answer.Applied = _db->Valid(_storage->Roots(), key);
                break;
            case NodeCallType::Insert:
                answer.Applied = _db->TryInsert(collection, key, call.Doc, call.Order);
                break;
            case NodeCallType::Update:
                answer.Applied = _db->TryUpdate(collection, key, call.Expected, call.Doc, call.Order);
                break;
            case NodeCallType::Delete:
                answer.Applied = _db->TryDelete(collection, key, call.Expected, call.Order);
                break;
            }

            return answer;
        }

        ptr<NetworkStorage> _storage;
        string _name;
        int32_t _starts {};
        vector<string> _tokens {};
        optional<NodeProtocol> _protocol {};
        optional<DataBase> _db {};
    };

    // A part or a role as it is known outside of the network
    struct WatchedKey
    {
        DataBaseKey Key {};
        std::atomic_int32_t Holders {};
        std::atomic_int64_t Value {}; // The last one that a holder has written, zero without a root record
    };

    // What the threads of all nodes share besides the storage
    struct WatchedNetwork
    {
        array<WatchedKey, COMMON_KEYS + THREAD_NODES * ROUNDS_PER_NODE> Keys {};
        array<std::atomic_int32_t, ROUNDS_PER_NODE> RoleWinners {};
        std::atomic_size_t Arrivals {};
        std::atomic_bool HasFailedNode {};
    };

    // The life of one node among others: it claims, changes, creates, destroys and releases, and ends cleanly or not
    class ThreadNode final
    {
    public:
        explicit ThreadNode(ptr<NetworkStorage> storage, ptr<WatchedNetwork> network, size_t index, size_t steps_per_round) :
            _storage {storage},
            _network {network},
            _index {index},
            _stepsPerRound {steps_per_round},
            _node {storage, strex("Node{}", index).str()},
            _random {numeric_cast<uint32_t>(index + 1)}
        {
        }

        [[nodiscard]] auto GetErrors() const noexcept -> const set<string>& { return _errors; }

        void Live()
        {
            bool has_crashed {false};

            for (size_t round {0}; round < ROUNDS_PER_NODE; round++) {
                NodeStartResult start {_node.Start()};
                Check(start.Status == NodeStartStatus::Admitted && start.Continued == has_crashed, "A start has a wrong result");
                CompeteForRole(round);

                for (size_t step {0}; step < _stepsPerRound; step++) {
                    if (step == _stepsPerRound / 3) {
                        Create(COMMON_KEYS + _index * ROUNDS_PER_NODE + round);
                    }
                    if (step == _stepsPerRound / 2) {
                        Check(_node.DropOldClaims(), "Old claims are not dropped");
                    }

                    TakeStep();
                }

                has_crashed = round + 1 != ROUNDS_PER_NODE && (round + _index) % 2 == 0;
                EndRound(has_crashed);
            }
        }

    private:
        // All nodes claim the role at the same time, also the one that has held it at its crash
        void CompeteForRole(size_t round)
        {
            MeetOthers();
            Load(ROLE_INDEX);

            if (IsLoaded(ROLE_INDEX)) {
                _network->RoleWinners[round]++;
            }

            MeetOthers();
        }

        void MeetOthers()
        {
            _meetings++;
            _network->Arrivals++;

            while (_network->Arrivals < THREAD_NODES * _meetings && !_network->HasFailedNode) {
                std::this_thread::yield();
            }
        }

        void TakeStep()
        {
            // Most of the time everybody wants the same keys
            bool is_common {_random.next_below(4) != 0};
            size_t index {is_common ? _random.next_below(numeric_cast<uint32_t>(COMMON_KEYS)) : COMMON_KEYS + _random.next_below(numeric_cast<uint32_t>(THREAD_NODES * ROUNDS_PER_NODE))};

            if (!IsLoaded(index)) {
                Load(index);
            }
            else if (!is_common && _random.next_below(4) == 0) {
                Destroy(index);
            }
            else {
                if (index != ROLE_INDEX) {
                    Change(index);
                }
                if (_random.next_below(3) != 0) {
                    Unload(index);
                }
            }

            if (_random.next_below(3) != 0) {
                _node.RunReleases();
            }
        }

        auto IsLoaded(size_t index) const -> bool { return std::ranges::find(_loaded, index) != _loaded.end(); }

        void Load(size_t index)
        {
            WatchedKey& key {_network->Keys[index]};
            NodeClaimResult result {_node.Claim(key.Key)};

            if (result.Status == NodeClaimStatus::Owned) {
                Check(key.Holders.fetch_add(1) == 0, "Two nodes hold one key");
                _loaded.emplace_back(index);

                if (index != ROLE_INDEX) {
                    ReadPart(index);
                }
            }
            else if (result.Status == NodeClaimStatus::OtherOwner) {
                Check(result.Owner.starts_with("Node") && result.Owner != strex("Node{}", _index).str(), "A refusal names a wrong owner");
            }
            else {
                Check(result.Status == NodeClaimStatus::NotFound && index >= COMMON_KEYS, "A claim has a wrong result");
            }
        }

        void ReadPart(size_t index)
        {
            WatchedKey& key {_network->Keys[index]};
            AnyData::Document root {_node.Db().Get(_storage->Roots(), key.Key)};

            if (!root.Empty()) {
                Check(root["Value"].AsInt64() == key.Value, "A loaded part has an old value");
                Change(index);
            }
            else {
                // A node that crashes after it has destroyed a part leaves the claim of nothing
                Check(key.Value == 0, "A loaded part has no root record");
                Unload(index);
            }
        }

        void Create(size_t index)
        {
            WatchedKey& key {_network->Keys[index]};
            Check(key.Holders.fetch_add(1) == 0, "Two nodes hold a new part");
            key.Value = 1;
            _node.CreatePart(std::get<ident_t>(key.Key), 1);
            _loaded.emplace_back(index);
        }

        void Change(size_t index)
        {
            WatchedKey& key {_network->Keys[index]};
            int64_t value {key.Value + 1};
            _node.Db().Update(_storage->Roots(), key.Key, "Value", value);
            key.Value = value;
        }

        void Destroy(size_t index)
        {
            WatchedKey& key {_network->Keys[index]};
            _node.Db().Delete(_storage->Roots(), key.Key);
            key.Value = 0;
            Unload(index);
        }

        void Unload(size_t index)
        {
            WatchedKey& key {_network->Keys[index]};
            std::erase(_loaded, index);
            key.Holders--;
            _node.Protocol().Release(key.Key);
        }

        void EndRound(bool has_crashed)
        {
            // A dead node holds nothing, but its claims still count
            if (has_crashed) {
                _node.Crash();
            }

            for (size_t index : _loaded) {
                _network->Keys[index].Holders--;
            }

            _loaded.clear();

            if (!has_crashed) {
                Check(_node.Stop(), "A run is not closed");
            }
        }

        void Check(bool condition, string_view error)
        {
            if (!condition) {
                _errors.emplace(error);
            }
        }

        ptr<NetworkStorage> _storage;
        ptr<WatchedNetwork> _network;
        size_t _index;
        size_t _stepsPerRound;
        StorageNode _node;
        random_generator _random;
        size_t _meetings {};
        vector<size_t> _loaded {};
        set<string> _errors {};
    };
}

// A claim of any other key would fail on every call, and so would its release for ever after
TEST_CASE("NodeProtocolTableTakesOnlyKeysOfAStorage")
{
    NetworkStorage storage {"Memory"};
    DataBase db {storage.Open()};

    for (NodeProtocol protocol : {MakeRunningNode(), NodeProtocol {""}}) {
        string text {protocol.Describe()};
        CAPTURE(text);

        for (const DataBaseKey& key : {DataBaseKey {ident_t {}}, DataBaseKey {string {}}, DataBaseKey {string {"Auction\xFF"}}}) {
            CHECK_THROWS_AS(db.Get(std::holds_alternative<ident_t>(key) ? storage.Parts() : storage.Roles(), key), DataBaseException);
            CHECK_THROWS_AS(protocol.BeginClaim(key), VerificationException);
        }

        CHECK_THROWS_AS(protocol.RegisterPart(ident_t {}), VerificationException);
        CHECK(protocol.Describe() == text);
    }
}

TEST_CASE("NodeProtocolTwoEndedNodesAndANewBuild")
{
    NetworkStorage storage {"Memory"};
    StorageNode first {&storage, "First"};
    StorageNode second {&storage, "Second"};
    ident_t part {7};

    REQUIRE(first.Start(10).Status == NodeStartStatus::Admitted);
    REQUIRE(second.Start(10).Status == NodeStartStatus::Admitted);
    first.CreatePart(part, 1);
    REQUIRE(first.Db().WaitCommitChanges());
    CHECK(second.Claim(part).Owner == "First");
    int64_t first_run {first.Protocol().GetRun()};
    first.Crash();
    second.Crash();

    SECTION("FirstOneClosesItsRunAndComesLater")
    {
        NodeStartResult refused {first.Start(11)};
        CHECK(refused.Status == NodeStartStatus::OtherBuild);
        CHECK(refused.OpenNodes == vector<string> {"Second"});
        CHECK(refused.EarlierRun == first_run);
        CHECK(refused.NetworkBuild == 10);

        NodeStartResult admitted {second.Start(11)};
        CHECK(admitted.Status == NodeStartStatus::Admitted);
        CHECK(admitted.Continued);
        CHECK(admitted.NetworkBuild == 11);
        CHECK(second.Claim(part).Status == NodeClaimStatus::Owned);

        CHECK(first.Start(10).Status == NodeStartStatus::OlderBuild);
        NodeStartResult last {first.Start(11)};
        CHECK(last.Status == NodeStartStatus::Admitted);
        CHECK_FALSE(last.Continued);
        CHECK(last.NetworkId == admitted.NetworkId);
        CHECK(first.Claim(part).Owner == "Second");
    }

    SECTION("RunWithARecoveryLogStaysOpen")
    {
        NodeStartResult refused {first.Start(11, true)};
        CHECK(refused.Status == NodeStartStatus::OtherBuild);
        CHECK(refused.EarlierRun == first_run);
        CHECK(second.Start(11).OpenNodes == vector<string> {"First"});

        // The old build has to replay its log
        NodeStartResult replayed {first.Start(10, true)};
        CHECK(replayed.Status == NodeStartStatus::Admitted);
        CHECK(replayed.Continued);
        CHECK(first.Claim(part).Status == NodeClaimStatus::Owned);
        CHECK(second.Start(11).Status == NodeStartStatus::OtherBuild);
        CHECK(first.Stop());

        NodeStartResult admitted {second.Start(11)};
        CHECK(admitted.Status == NodeStartStatus::Admitted);
        CHECK_FALSE(admitted.Continued);
        CHECK(second.Claim(part).Status == NodeClaimStatus::Owned);
        CHECK(first.Start(11).Status == NodeStartStatus::Admitted);
    }

    CHECK(storage.PanicCount() == 0);
}

TEST_CASE("NodeProtocolOverASharedStorage")
{
    string provider {GENERATE(from_range(GetSharedProviders()))};
    CAPTURE(provider);
    NetworkStorage storage {provider};
    DataBase observer {storage.Open()};
    WatchedNetwork network {};

    for (size_t i {0}; i < network.Keys.size(); i++) {
        WatchedKey& key {network.Keys[i]};
        key.Key = i == ROLE_INDEX ? DataBaseKey {string {"Auction"}} : DataBaseKey {ident_t {numeric_cast<int64_t>(i + 1)}};

        if (i < ROLE_INDEX) {
            REQUIRE(observer.TryInsert(storage.Roots(), key.Key, MakeDocument({{"Value", int64_t {1}}})));
            key.Value = 1;
        }
    }

    vector<unique_ptr<ThreadNode>> nodes {};
    vector<thread> threads {};
    vector<std::exception_ptr> exceptions {vector<std::exception_ptr>(THREAD_NODES)};

    // Without a disk far more steps take the same time
    size_t steps_per_round {provider == "Memory" ? 3000U : 15U};

    for (size_t i {0}; i < THREAD_NODES; i++) {
        nodes.emplace_back(safe_alloc::make_unique<ThreadNode>(&storage, &network, i, steps_per_round));
    }

    for (size_t i {0}; i < THREAD_NODES; i++) {
        threads.emplace_back(run_thread("NetworkNode", [&nodes, &network, &exceptions, i] {
            try {
                nodes[i]->Live();
            }
            catch (const std::exception&) {
                exceptions[i] = std::current_exception();
                network.HasFailedNode = true;
            }
        }));
    }

    for (thread& running : threads) {
        running.join();
    }

    for (const std::exception_ptr& exception : exceptions) {
        if (exception) {
            std::rethrow_exception(exception);
        }
    }

    for (const unique_ptr<ThreadNode>& node : nodes) {
        CHECK(node->GetErrors() == set<string> {});
    }

    for (const std::atomic_int32_t& winners : network.RoleWinners) {
        CHECK(winners == 1);
    }

    CHECK(storage.PanicCount() == 0);

    optional<NetworkRecord> record {ParseNetworkRecord(observer.Get(storage.Network(), string {NETWORK_RECORD_KEY}))};
    REQUIRE(record);
    CHECK(record->Nodes.size() == THREAD_NODES);

    for (const auto& [name, run] : record->Nodes) {
        CAPTURE(name);
        CHECK(run.State == NodeRunState::Closed);
    }

    // Nothing is reserved, and one more node gets everything that exists
    StorageNode last {&storage, "Last"};
    REQUIRE(last.Start().Status == NodeStartStatus::Admitted);

    for (size_t i {0}; i < network.Keys.size(); i++) {
        CAPTURE(i);
        const WatchedKey& key {network.Keys[i]};
        AnyData::Document claim {observer.Get(i == ROLE_INDEX ? storage.Roles() : storage.Parts(), key.Key)};
        CHECK((claim.Empty() || !IsClaimValid(*record, ParseNodeClaim(claim).value())));
        CHECK(key.Holders == 0);

        bool has_record {i == ROLE_INDEX || key.Value != 0 || !claim.Empty()};
        CHECK(last.Claim(key.Key).Status == (has_record ? NodeClaimStatus::Owned : NodeClaimStatus::NotFound));

        if (i != ROLE_INDEX) {
            AnyData::Document root {last.Db().Get(storage.Roots(), key.Key)};
            CHECK((root.Empty() ? 0 : root["Value"].AsInt64()) == key.Value);
        }
    }

    CHECK(last.Stop());
}

namespace
{
    // The counter of a simulated network starts here, so a smaller number in a text is a build, a value or a part of a name
    constexpr int64_t FIRST_NUMBER {1000};
    // A destroyed part counts as newer than every value it has had
    constexpr int32_t GONE_VALUE {99};
    constexpr int32_t REST_ROUNDS {5};
    constexpr size_t MAX_KEYS {2};
    constexpr size_t MAX_DIRECTORIES {3};
    constexpr size_t MAIN_SLOT {0}; // Runs a start, a claim or a close
    constexpr size_t SIDE_SLOT {1}; // Runs a release or the end of the old claims
    constexpr size_t BATCH_SLOT {2};
    constexpr size_t SLOTS_COUNT {3};

    // Ways to break the protocol from outside: other calls, other answers or another order. Each of them has to be found
    enum class BrokenRule : uint8_t
    {
        None,
        NetworkWrittenWithoutCondition,
        RunsOfOtherBuildNotSeen,
        LostAnswerTakenForApplied,
        TokensSavedAfterRecord,
        TokenFileReplaced,
        OneTokenFileForAllNames,
        TokensSavedOnlyWithNewNumber,
        OldWritesNotWaitedFor,
        UnknownTokenAccepted,
        ClaimWithoutCondition,
        ReleaseWithoutCondition,
        ReleaseDoesNotWaitForQueue,
        CloseDoesNotWaitForQueue,
        ReleaseIsQueued,
        UnsureKeyTakenBack,
        ReconnectionConfirmsNothing,
        OldClaimsDroppedAtAdmission,
        OlderClaimTakenForCurrent,
        RootQueuedBeforeClaim,
        ClaimWithoutLook,
        LookBeforeRead,
        RunClosedInSpiteOfLog,
        EndedRunLeftOpen,
        NumberKeptAfterLostRace,
        VersionWithoutCounter,
        NetworkRemovedDuringOldWrites,
    };

    enum class SimTable : uint8_t
    {
        Network,
        Claims,
        Roots,
    };

    // A printed piece of a state. The protocol only compares its numbers, so a state remembers no more than their order
    struct SimText
    {
        uint64_t Hash {}; // Of everything but the numbers
        vector<int64_t> Numbers {};
    };

    // One record of the simulated storage. It never changes, so the copies of a state share it
    struct SimRecord
    {
        AnyData::Document Doc {};
        SimText Text {};
        uint64_t Id {};
        NetworkRecord Network {};
        NodeClaim Claim {};
        int32_t Value {};
    };

    using SimRecordPtr = shared_ptr<SimRecord>; // Empty for an absent record

    struct SimChange
    {
        NodeCallType Type {};
        SimTable Table {};
        size_t Key {};
        bool IsConditional {};
        AnyData::Document Expected {};
        AnyData::Document Doc {};
        string Node {}; // The author
        int64_t Run {};
        SimText Text {};
    };

    // A change on its way to the storage, with what only the test knows about it
    struct SimWrite
    {
        shared_ptr<SimChange> Change {};
        bool IsStale {}; // Another process has loaded the part since then
        array<int32_t, MAX_KEYS> LeftValues {}; // What a release or a close leaves to the next owner
    };

    using SimWrites = vector<SimWrite>;

    struct SimOperation
    {
        NodeOperation Operation;
        NodeCall Call {};
        shared_ptr<SimChange> Change {}; // Of a call that writes
        SimText Text {};
        uint64_t Id {};
    };

    struct SimProtocol
    {
        NodeProtocol Protocol;
        array<bool, MAX_KEYS> IsHeld {};
        array<bool, MAX_KEYS> IsToRelease {};
        bool HasOldClaims {};
        SimText Text {};
        uint64_t Id {};
    };

    enum class SimJob : uint8_t
    {
        Start,
        Claim,
        Release,
        DropOldClaims,
        Close,
    };

    // An operation that a process runs
    struct SimSlot
    {
        shared_ptr<SimOperation> Operation {};
        SimJob Job {};
        size_t Key {};
        size_t QueueBefore {}; // The write goes after so many changes of the queue
        bool IsVisible {}; // The write is in the storage, and its answer is on its way
        bool WasNumberTaken {}; // The rest is for the broken rules
        bool WasRootSeen {};
        int64_t FirstNumber {};
    };

    enum class SimStage : uint8_t
    {
        Starting,
        Running,
        Closing,
    };

    enum class SimConnection : uint8_t
    {
        Works,
        Failed, // Reads and conditional changes throw, queued changes go to the recovery log
        Replays, // The same, while the storage takes the recovery log
    };

    struct SimProcess
    {
        string Node {};
        int64_t Build {};
        string Token {};
        SimStage Stage {};
        SimConnection Connection {};
        shared_ptr<SimProtocol> Protocol {};
        array<SimSlot, 2> Slots {};
        SimWrites Queue {};
        size_t ReplayedChanges {}; // Of the recovery log
        size_t VisibleChanges {}; // The next changes of the queue or of the log that are in the storage without an answer
        vector<SimWrites> LostWrites {}; // Each list may still land in its order, until the storage works again
        array<int32_t, MAX_KEYS> Values {}; // The last value of the part that this process has seen or written
        array<bool, MAX_KEYS> IsLoaded {};
        SimText Text {};
    };

    // What a node has on its disk, and what its dead processes have left on the way to the storage
    struct SimDirectory
    {
        size_t StartedProcesses {};
        map<string, vector<string>> TokenFiles {};
        SimWrites Log {};
        bool IsLogForeign {}; // An operator has removed the network record since then
        vector<SimWrites> OldWrites {};
        SimText Files {};
        SimText Text {};
    };

    // A write that a crash of the storage can take back
    struct SimUndo
    {
        SimTable Table {};
        size_t Key {};
        SimRecordPtr Before {};
        optional<size_t> Writer {}; // Who waits for the answer
    };

    // What may still happen
    struct SimBudget
    {
        int32_t Changes {};
        int32_t LostAnswers {};
        int32_t Deaths {};
        int32_t Crashes {};
        int32_t Removals {};
        int32_t Creations {};
        int32_t Destructions {};
    };

    struct SimWorld
    {
        SimRecordPtr Network {};
        array<SimRecordPtr, MAX_KEYS> Claims {};
        array<SimRecordPtr, MAX_KEYS> Roots {};
        int64_t Counter {FIRST_NUMBER};
        vector<SimUndo> Undo {}; // Empty when the storage can't crash any more
        array<shared_ptr<SimDirectory>, MAX_DIRECTORIES> Directories {};
        array<shared_ptr<SimProcess>, MAX_DIRECTORIES> Processes {};
        SimBudget Budget {};
        array<int32_t, MAX_KEYS> LeftValues {}; // What the next owner has to see at least
        array<bool, MAX_KEYS> IsDestroyed {};
        array<bool, MAX_KEYS> WasRootVisible {};
        vector<int64_t> UsedVersions {};
    };

    struct SimStart
    {
        string_view Node {};
        int64_t Build {10};
    };

    struct SimConfig
    {
        string_view Name {};
        vector<vector<SimStart>> Directories {}; // What is started in the directory of a node, one after another
        size_t AdmittedNodes {}; // So many directories have finished their first start at the beginning
        size_t PartsCount {};
        size_t RolesCount {};
        SimBudget Budget {};
        array<bool, MAX_DIRECTORIES> MayDie {true, true, true};
        array<size_t, MAX_DIRECTORIES> WantedKeys {MAX_KEYS, MAX_KEYS, MAX_KEYS}; // The first so many keys
        bool MayStop {true};
        bool ClaimsNeedVisibleRoot {}; // A node claims only the ids that it could find in a record
    };

    enum class SimAction : uint8_t
    {
        StartProcess,
        RunCall, // Index is the slot
        AnswerCall,
        LoseCall,
        FailCall,
        CommitChange,
        AnswerBatch,
        LoseBatch,
        LandLostWrite, // Index is the list
        LandOldWrite,
        Reconnect,
        Claim, // Index is the key
        Load,
        FailLoad,
        Change,
        Unload,
        Create,
        Destroy,
        Release,
        DropOldClaims,
        Stop,
        StopWithoutClose,
        Die,
        RemoveNetwork,
        CrashStorage, // Index is the number of writes that are taken back
    };

    struct SimStep
    {
        SimAction Action {};
        uint8_t Directory {};
        uint8_t Index {};
    };

    struct SimAnswer
    {
        bool IsApplied {};
        int64_t Number {};
        SimRecordPtr Record {};
    };

    struct SimViolation
    {
        string Rule {};
        string Text {};
    };

    auto MixHash(uint64_t hash, uint64_t value) noexcept -> uint64_t
    {
        uint64_t mixed {hash + value + 0x9E3779B97F4A7C15ULL};
        mixed = (mixed ^ (mixed >> 30)) * 0xBF58476D1CE4E5B9ULL;
        mixed = (mixed ^ (mixed >> 27)) * 0x94D049BB133111EBULL;
        return mixed ^ (mixed >> 31);
    }

    auto HashText(string_view text) noexcept -> uint64_t
    {
        return hashing::hash<string_view> {}(text);
    }

    auto ReadText(string_view printed) -> SimText
    {
        SimText text {};
        string rest {};
        rest.reserve(printed.length());

        for (size_t i {0}; i < printed.length();) {
            size_t end {i};
            int64_t number {0};

            while (end < printed.length() && printed[end] >= '0' && printed[end] <= '9') {
                number = number * 10 + (printed[end] - '0');
                end++;
            }

            if (number >= FIRST_NUMBER) {
                text.Numbers.emplace_back(number);
                rest += '#';
            }
            else {
                end = std::max(end, i + 1);
                rest += printed.substr(i, end - i);
            }

            i = end;
        }

        text.Hash = HashText(rest);
        return text;
    }

    void AppendValue(SimText& text, uint64_t value) noexcept
    {
        text.Hash = MixHash(text.Hash, value);
    }

    void AppendText(SimText& text, const SimText& piece)
    {
        AppendValue(text, piece.Hash);
        text.Numbers.insert(text.Numbers.end(), piece.Numbers.begin(), piece.Numbers.end());
    }

    void AppendWrites(SimText& text, const SimWrites& writes)
    {
        AppendValue(text, writes.size());

        for (const SimWrite& write : writes) {
            AppendText(text, write.Change->Text);
            AppendValue(text, write.IsStale ? 1 : 0);

            for (int32_t value : write.LeftValues) {
                AppendValue(text, numeric_cast<uint64_t>(value));
            }
        }
    }

    auto PrintDocument(const AnyData::Document& doc) -> string
    {
        string text {};

        for (const auto& [name, value] : doc) {
            text += name;
            text += '=';
            text += value.Type() == AnyData::ValueType::Int64 ? strex("{}", value.AsInt64()).str() : string(value.AsString());
            text += ' ';
        }

        return text;
    }

    auto PrintCall(const NodeCall& call) -> string
    {
        string text {strex("type {} key {} order {} above {} expected {} doc {} tokens", static_cast<int32_t>(call.Type), call.Owned ? strex("{}", *call.Owned).str() : "network", static_cast<int32_t>(call.Order), call.MinNumber, PrintDocument(call.Expected), PrintDocument(call.Doc)).str()};

        for (const string& token : call.Tokens) {
            text += strex(" {}", token).str();
        }

        return text;
    }

    auto IsWriteCall(NodeCallType type) noexcept -> bool
    {
        return type == NodeCallType::Insert || type == NodeCallType::Update || type == NodeCallType::Delete;
    }

    auto IsStorageCall(NodeCallType type) noexcept -> bool
    {
        return type != NodeCallType::WaitOldWrites && type != NodeCallType::SaveTokens;
    }

    // Reads the fields without the code under test. A broken rule may leave a record without some of them
    auto ReadNetworkFields(const AnyData::Document& doc) -> NetworkRecord
    {
        auto get_number {[&doc](const string& name) -> int64_t { return doc.Contains(name) ? doc[name].AsInt64() : 0; }};
        auto get_text {[&doc](const string& name) -> string { return doc.Contains(name) ? string(doc[name].AsString()) : string {}; }};
        NetworkRecord network {.Id = get_text("Id"), .Version = get_number("Version"), .Build = get_number("Build"), .Fingerprint = get_text("Fingerprint")};

        for (const auto& name : doc | std::views::keys) {
            if (string_view {name}.ends_with("/State")) {
                string node {name.substr(0, name.find('/'))};
                NodeRunState state {get_text(name) == "Open" ? NodeRunState::Open : NodeRunState::Closed};
                network.Nodes.emplace(node, NodeRun {.State = state, .Run = get_number(node + "/Run"), .ClaimsFrom = get_number(node + "/ClaimsFrom"), .Token = get_text(node + "/Token")});
            }
        }

        return network;
    }

    auto MakeRecord(SimTable table, AnyData::Document doc) -> SimRecordPtr
    {
        string printed {PrintDocument(doc)};
        auto record {safe_alloc::make_shared<SimRecord>()};
        record->Text = ReadText(printed);
        record->Id = HashText(printed);

        switch (table) {
        case SimTable::Network:
            record->Network = ReadNetworkFields(doc);
            break;
        case SimTable::Claims:
            record->Claim = NodeClaim {.Node = string(doc["Node"].AsString()), .Run = doc["Run"].AsInt64()};
            break;
        case SimTable::Roots:
            record->Value = numeric_cast<int32_t>(doc["Value"].AsInt64());
            break;
        }

        record->Doc = std::move(doc);
        return record;
    }

    auto MakeRootDocument(int32_t value) -> AnyData::Document
    {
        AnyData::Document doc {};
        doc.Emplace("Value", int64_t {value});
        return doc;
    }

    auto MakeChange(NodeCallType type, SimTable table, size_t key, bool is_conditional, const AnyData::Document& expected, const AnyData::Document& doc, string_view node, int64_t run) -> shared_ptr<SimChange>
    {
        auto change {safe_alloc::make_shared<SimChange>()};
        change->Type = type;
        change->Table = table;
        change->Key = key;
        change->IsConditional = is_conditional;
        change->Expected = expected.Copy();
        change->Doc = doc.Copy();
        change->Node = node;
        change->Run = run;
        change->Text = ReadText(strex("type {} table {} key {} conditional {} expected {} doc {} by {} {}", static_cast<int32_t>(type), static_cast<int32_t>(table), key, is_conditional, PrintDocument(expected), PrintDocument(doc), node, run).str());
        return change;
    }

    auto HasFields(const AnyData::Document& doc, const AnyData::Document& fields) -> bool
    {
        return std::ranges::all_of(fields, [&doc](const auto& field) { return doc.Contains(field.first) && doc[field.first] == field.second; });
    }

    void AssignFields(AnyData::Document& doc, const AnyData::Document& fields)
    {
        for (const auto& [name, value] : fields) {
            doc.Assign(name, value.Copy());
        }
    }

    // As the storage applies a conditional change
    auto DoesMatch(const SimRecordPtr& record, const SimChange& change) -> bool
    {
        return change.Type == NodeCallType::Insert ? !record : record && HasFields(record->Doc, change.Expected);
    }

    auto ApplyChange(const SimRecordPtr& record, const SimChange& change) -> SimRecordPtr
    {
        if (change.Type == NodeCallType::Delete || (change.Type == NodeCallType::Update && !record)) {
            return {};
        }

        AnyData::Document doc {change.Type == NodeCallType::Update ? record->Doc.Copy() : AnyData::Document {}};
        AssignFields(doc, change.Doc);
        return MakeRecord(change.Table, std::move(doc));
    }

    // The directory that has made the token
    auto GetTokenDirectory(string_view token) -> size_t
    {
        return numeric_cast<size_t>(token[1] - '0');
    }

    auto GetActionName(SimAction action) noexcept -> string_view
    {
        switch (action) {
        case SimAction::StartProcess:
            return "starts";
        case SimAction::RunCall:
            return "runs a call";
        case SimAction::AnswerCall:
            return "gets the answer of a write";
        case SimAction::LoseCall:
            return "loses the answer of a call";
        case SimAction::FailCall:
            return "calls a storage that has failed";
        case SimAction::CommitChange:
            return "commits a queued change";
        case SimAction::AnswerBatch:
            return "gets the answer of a batch";
        case SimAction::LoseBatch:
            return "loses the answer of a batch";
        case SimAction::LandLostWrite:
            return "has its lost write landed";
        case SimAction::LandOldWrite:
            return "has a write of its dead process landed";
        case SimAction::Reconnect:
            return "reconnects";
        case SimAction::Claim:
            return "claims";
        case SimAction::Load:
            return "loads";
        case SimAction::FailLoad:
            return "fails to load";
        case SimAction::Change:
            return "changes";
        case SimAction::Unload:
            return "unloads";
        case SimAction::Create:
            return "creates";
        case SimAction::Destroy:
            return "destroys";
        case SimAction::Release:
            return "releases";
        case SimAction::DropOldClaims:
            return "drops its old claims";
        case SimAction::Stop:
            return "stops";
        case SimAction::StopWithoutClose:
            return "stops without closing its run";
        case SimAction::Die:
            return "dies";
        case SimAction::RemoveNetwork:
            return "loses the network record to an operator";
        case SimAction::CrashStorage:
            return "sees the storage crash";
        }

        return "?";
    }

    // A few nodes and their storage, copyable at any moment together with everything that is on its way between them.
    // The nodes run the class under test, everything around it obeys the rules of the storage or breaks one of them
    class SimNetwork final
    {
    public:
        explicit SimNetwork(const SimConfig& config, BrokenRule rule) :
            _config {config},
            _rule {rule}
        {
            for (size_t i {0}; i < config.PartsCount; i++) {
                _keys.emplace_back(ident_t {numeric_cast<int64_t>(i + 1)});
            }
            for (size_t i {0}; i < config.RolesCount; i++) {
                _keys.emplace_back(strex("Role{}", i).str());
            }

            FO_VERIFY_AND_THROW(_keys.size() <= MAX_KEYS && config.Directories.size() <= MAX_DIRECTORIES, "Simulated network is too large", config.Name);
        }

        [[nodiscard]] auto GetViolation() const noexcept -> const optional<SimViolation>& { return _violation; }

        auto MakeFirstWorld() -> SimWorld
        {
            SimWorld world {};

            for (size_t dir {0}; dir < _config.Directories.size(); dir++) {
                world.Directories[dir] = safe_alloc::make_shared<SimDirectory>();
                SealDirectory(*world.Directories[dir]);
            }

            for (size_t key {0}; key < _config.PartsCount && _config.Budget.Creations == 0; key++) {
                world.Roots[key] = MakeRecord(SimTable::Roots, MakeRootDocument(1));
                world.LeftValues[key] = 1;
                world.WasRootVisible[key] = true;
            }

            for (size_t dir {0}; dir < _config.AdmittedNodes; dir++) {
                TakeStep(world, SimStep {.Action = SimAction::StartProcess, .Directory = numeric_cast<uint8_t>(dir)});
                RunSlot(world, dir, MAIN_SLOT);
            }

            world.Budget = _config.Budget;
            return world;
        }

        void CollectSteps(const SimWorld& world, vector<SimStep>& steps) const
        {
            steps.clear();

            bool has_processes {false};
            bool has_unanswered_writes {false};

            for (size_t dir {0}; dir < _config.Directories.size(); dir++) {
                const SimDirectory& directory {*world.Directories[dir]};

                if (world.Processes[dir]) {
                    const SimProcess& process {*world.Processes[dir]};
                    CollectConnectionSteps(world, dir, steps);
                    CollectNodeSteps(world, dir, steps);

                    has_processes = true;
                    has_unanswered_writes = has_unanswered_writes || process.VisibleChanges != 0 || process.Slots[MAIN_SLOT].IsVisible || process.Slots[SIDE_SLOT].IsVisible;
                }
                else if (directory.StartedProcesses < _config.Directories[dir].size()) {
                    AddStep(steps, SimAction::StartProcess, dir);
                }

                for (size_t i {0}; i < directory.OldWrites.size(); i++) {
                    AddStep(steps, SimAction::LandOldWrite, dir, i);
                }
            }

            if (world.Budget.Removals != 0 && world.Network && !has_processes) {
                AddStep(steps, SimAction::RemoveNetwork, 0);
            }

            if (world.Budget.Crashes != 0) {
                for (size_t count {has_unanswered_writes ? 0U : 1U}; count <= world.Undo.size(); count++) {
                    AddStep(steps, SimAction::CrashStorage, 0, count);
                }
            }
        }

        void TakeStep(SimWorld& world, SimStep step)
        {
            _editedProcesses = {};
            _editedDirectories = {};

            size_t dir {step.Directory};
            size_t index {step.Index};

            switch (step.Action) {
            case SimAction::StartProcess:
                StartNextProcess(world, dir);
                break;
            case SimAction::RunCall:
                RunCall(world, dir, index);
                break;
            case SimAction::AnswerCall:
                ConfirmWrites(world, GetWriter(dir, index));
                AnswerOperation(world, dir, index, SimAnswer {.IsApplied = true});
                break;
            case SimAction::LoseCall:
                LoseCall(world, dir, index);
                break;
            case SimAction::FailCall:
                FinishOperation(world, dir, index);
                break;
            case SimAction::CommitChange:
                CommitChange(world, dir);
                break;
            case SimAction::AnswerBatch:
                AnswerBatch(world, dir);
                break;
            case SimAction::LoseBatch:
                LoseBatch(world, dir);
                break;
            case SimAction::LandLostWrite:
                LandFirstWrite(world, EditProcess(world, dir).LostWrites, index);
                break;
            case SimAction::LandOldWrite:
                LandFirstWrite(world, EditDirectory(world, dir).OldWrites, index);
                break;
            case SimAction::Reconnect:
                Reconnect(world, dir);
                break;
            case SimAction::Claim:
                ClaimKey(world, dir, index);
                break;
            case SimAction::Load:
                LoadPart(world, dir, index);
                break;
            case SimAction::FailLoad:
            case SimAction::Unload:
                ReleaseKey(world, dir, index);
                break;
            case SimAction::Change:
                ChangePart(world, dir, index);
                break;
            case SimAction::Create:
                CreatePart(world, dir, index);
                break;
            case SimAction::Destroy:
                DestroyPart(world, dir, index);
                break;
            case SimAction::Release:
                RunRelease(world, dir, index);
                break;
            case SimAction::DropOldClaims:
                BeginOperation(world, dir, SIDE_SLOT, SimJob::DropOldClaims, 0, world.Processes[dir]->Protocol->Protocol.BeginDropOldClaims());
                break;
            case SimAction::Stop:
                CloseRun(world, dir);
                break;
            case SimAction::StopWithoutClose:
                EndProcess(world, dir);
                break;
            case SimAction::Die:
                world.Budget.Deaths--;
                EndProcess(world, dir);
                break;
            case SimAction::RemoveNetwork:
                RemoveNetwork(world);
                break;
            case SimAction::CrashStorage:
                CrashStorage(world, index);
                break;
            }

            for (size_t i {0}; i < MAX_DIRECTORIES && !_isResting; i++) {
                if (_editedProcesses[i] && world.Processes[i]) {
                    SealProcess(*world.Processes[i]);
                }
                if (_editedDirectories[i]) {
                    SealDirectory(*world.Directories[i]);
                }
            }
        }

        // What has to be true after every step
        void CheckWorld(const SimWorld& world)
        {
            array<int32_t, MAX_KEYS> holders {};

            for (size_t dir {0}; dir < _config.Directories.size(); dir++) {
                if (world.Processes[dir]) {
                    CheckProcess(world, dir, holders);
                }
                else {
                    CheckAbandonedLog(world, *world.Directories[dir]);
                }
            }

            for (size_t key {0}; key < _keys.size(); key++) {
                const SimRecordPtr& claim {world.Claims[key]};
                const SimRecordPtr& root {world.Roots[key]};

                if (holders[key] > 1) {
                    Fail("I1", strex("{} processes hold {}", holders[key], _keys[key]));
                }
                // Whoever claims it next reads what is there now
                if ((!claim || !IsClaimCounted(world, claim->Claim)) && !IsNewEnough(world, root, key)) {
                    Fail("I7", strex("{} is free and has the value {} instead of {}", _keys[key], root ? root->Value : 0, world.LeftValues[key]));
                }
            }

            if (world.Network) {
                for (const auto& [node, run] : world.Network->Network.Nodes) {
                    if (run.State == NodeRunState::Open && !HasToken(*world.Directories[GetTokenDirectory(run.Token)], node, run.Token)) {
                        Fail("I8", strex("The token {} of the open run {} of {} is not in its file", run.Token, run.Run, node));
                    }
                }
            }
        }

        // All processes die, their calls are lost, and the nodes run one after another until nothing is left to do
        void CheckRest(const SimWorld& world)
        {
            size_t logs_count {0};
            bool is_new_build_possible {true};

            for (size_t dir {0}; dir < _config.Directories.size(); dir++) {
                if (HasOwnLog(*world.Directories[dir])) {
                    logs_count++;
                    is_new_build_possible = is_new_build_possible && GetOpenNodes(world, dir).size() == 1;
                }
            }

            int64_t build {world.Network ? world.Network->Network.Build : _config.Directories.front().front().Build};
            is_new_build_possible = is_new_build_possible && logs_count <= 1 && world.Network;

            _isResting = true;

            for (int64_t rest_build {build}; rest_build <= (is_new_build_possible ? build + 1 : build); rest_build++) {
                RunToRest(world, rest_build, false, {});
                RunToRest(world, rest_build, true, {});

                // Whoever has no open run may stay away for ever, and one node is enough to claim everything
                for (size_t dir {0}; dir < _config.Directories.size() && !_keys.empty(); dir++) {
                    array<bool, MAX_DIRECTORIES> is_away {};

                    for (size_t i {0}; i < _config.Directories.size(); i++) {
                        is_away[i] = i != dir && GetOpenNodes(world, i).empty();
                    }

                    if (std::ranges::find(is_away, true) != is_away.end()) {
                        RunToRest(world, rest_build, false, is_away);
                    }
                }
            }

            _isResting = false;
        }

        auto MakeStateId(SimWorld& world) -> uint64_t
        {
            SimText& text {_scratchText};
            text.Hash = 0;
            text.Numbers.clear();
            AppendContent(text, world);

            for (size_t dir {0}; dir < _config.Directories.size(); dir++) {
                AppendText(text, world.Directories[dir]->Text);
                AppendValue(text, world.Processes[dir] ? 1 : 0);

                if (world.Processes[dir]) {
                    AppendText(text, world.Processes[dir]->Text);
                }
            }

            AppendValue(text, world.Undo.size());

            for (const SimUndo& undo : world.Undo) {
                AppendValue(text, static_cast<uint64_t>(undo.Table));
                AppendValue(text, undo.Key);
                AppendValue(text, undo.Writer ? *undo.Writer + 1 : 0);
                AppendRecord(text, undo.Before);
            }

            for (int32_t budget : {world.Budget.Changes, world.Budget.LostAnswers, world.Budget.Deaths, world.Budget.Crashes, world.Budget.Removals, world.Budget.Creations, world.Budget.Destructions}) {
                AppendValue(text, numeric_cast<uint64_t>(budget));
            }

            for (size_t key {0}; key < _keys.size() && _config.ClaimsNeedVisibleRoot; key++) {
                AppendValue(text, world.WasRootVisible[key] ? 1 : 0);
            }

            uint64_t id {RankNumbers(text)};

            // A number that is nowhere in the state can't be written any more
            std::erase_if(world.UsedVersions, [this](int64_t version) { return !std::ranges::binary_search(_scratchNumbers, version); });

            for (int64_t number : _scratchNumbers) {
                id = MixHash(id, std::ranges::find(world.UsedVersions, number) != world.UsedVersions.end() ? 1 : 0);
            }

            return id;
        }

        // Of what is left when all processes are gone
        auto MakeContentId(const SimWorld& world) -> uint64_t
        {
            SimText& text {_scratchText};
            text.Hash = 0;
            text.Numbers.clear();
            AppendContent(text, world);

            return RankNumbers(text);
        }

        auto DescribeStep(const SimWorld& world, SimStep step) const -> string
        {
            size_t dir {step.Directory};
            const auto& starts {_config.Directories[dir]};
            size_t started {world.Directories[dir]->StartedProcesses};
            string_view node {step.Action == SimAction::StartProcess ? starts[started].Node : starts[started != 0 ? started - 1 : 0].Node};
            string text {strex("{}@{} {}", node, dir, GetActionName(step.Action)).str()};

            if (step.Action == SimAction::RunCall || step.Action == SimAction::AnswerCall || step.Action == SimAction::LoseCall || step.Action == SimAction::FailCall) {
                text += strex(": {}", PrintCall(world.Processes[dir]->Slots[step.Index].Operation->Call)).str();
            }
            else {
                text += strex(" {}", step.Index).str();
            }

            return text;
        }

        auto DescribeWorld(const SimWorld& world) const -> string
        {
            string text {strex("network {}\n", world.Network ? PrintDocument(world.Network->Doc) : "none").str()};

            for (size_t key {0}; key < _keys.size(); key++) {
                text += strex("{}: claim {}, root {}, left value {}\n", _keys[key], world.Claims[key] ? PrintDocument(world.Claims[key]->Doc) : "none", world.Roots[key] ? world.Roots[key]->Value : 0, world.LeftValues[key]).str();
            }

            for (size_t dir {0}; dir < _config.Directories.size(); dir++) {
                const SimDirectory& directory {*world.Directories[dir]};
                text += strex("directory {}: log {}{}, old writes {}", dir, directory.Log.size(), directory.IsLogForeign ? " of a removed network" : "", directory.OldWrites.size()).str();

                for (const auto& [node, tokens] : directory.TokenFiles) {
                    text += strex(", tokens of {}:", node).str();

                    for (const string& token : tokens) {
                        text += strex(" {}", token).str();
                    }
                }

                text += "\n";

                if (world.Processes[dir]) {
                    const SimProcess& process {*world.Processes[dir]};
                    text += strex("  stage {}, connection {}, queue {}, visible {}, lost writes {}, values {} {}, {}\n", static_cast<int32_t>(process.Stage), static_cast<int32_t>(process.Connection), process.Queue.size(), process.VisibleChanges, process.LostWrites.size(), process.Values[0], process.Values[1], process.Protocol->Protocol.Describe()).str();

                    for (const SimSlot& slot : process.Slots) {
                        if (slot.Operation) {
                            text += strex("  {}\n", slot.Operation->Operation.Describe()).str();
                        }
                    }
                }
            }

            return text;
        }

    private:
        static void AddStep(vector<SimStep>& steps, SimAction action, size_t dir, size_t index = 0) { steps.emplace_back(SimStep {.Action = action, .Directory = numeric_cast<uint8_t>(dir), .Index = numeric_cast<uint8_t>(index)}); }
        static auto GetWriter(size_t dir, size_t slot_index) noexcept -> size_t { return dir * SLOTS_COUNT + slot_index; }

        // The storage answers, or it does not
        void CollectConnectionSteps(const SimWorld& world, size_t dir, vector<SimStep>& steps) const
        {
            const SimProcess& process {*world.Processes[dir]};
            bool may_lose {world.Budget.LostAnswers != 0};

            for (size_t i {0}; i < process.Slots.size(); i++) {
                const SimSlot& slot {process.Slots[i]};

                if (!slot.Operation) {
                    continue;
                }

                bool is_ready {slot.QueueBefore == 0};

                if (slot.IsVisible) {
                    AddStep(steps, SimAction::AnswerCall, dir, i);
                }
                else if (process.Connection != SimConnection::Works && IsStorageCall(slot.Operation->Call.Type)) {
                    AddStep(steps, SimAction::FailCall, dir, i);
                    continue;
                }
                else if (is_ready) {
                    AddStep(steps, SimAction::RunCall, dir, i);
                }

                if (may_lose && is_ready) {
                    AddStep(steps, SimAction::LoseCall, dir, i);
                }
            }

            size_t batch_size {CountBatch(world, dir)};

            if (process.VisibleChanges < batch_size) {
                AddStep(steps, SimAction::CommitChange, dir);
            }
            if (process.VisibleChanges != 0) {
                AddStep(steps, SimAction::AnswerBatch, dir);
            }
            if (batch_size != 0 && may_lose) {
                AddStep(steps, SimAction::LoseBatch, dir);
            }

            for (size_t i {0}; i < process.LostWrites.size(); i++) {
                AddStep(steps, SimAction::LandLostWrite, dir, i);
            }

            if (process.Connection == SimConnection::Failed) {
                AddStep(steps, SimAction::Reconnect, dir);
            }
        }

        // The game wants something, or the process ends
        void CollectNodeSteps(const SimWorld& world, size_t dir, vector<SimStep>& steps) const
        {
            const SimProcess& process {*world.Processes[dir]};
            const SimProtocol& protocol {*process.Protocol};
            bool works {process.Connection == SimConnection::Works};
            bool is_main_free {!process.Slots[MAIN_SLOT].Operation};
            bool is_side_free {!process.Slots[SIDE_SLOT].Operation};

            if (world.Budget.Deaths != 0 && _config.MayDie[dir]) {
                AddStep(steps, SimAction::Die, dir);
            }

            if (process.Stage != SimStage::Running) {
                return;
            }

            for (size_t key {0}; key < _keys.size(); key++) {
                bool is_part {key < _config.PartsCount};
                bool is_created {world.Budget.Creations == 0};

                if (protocol.IsHeld[key] && process.IsLoaded[key]) {
                    AddStep(steps, SimAction::Unload, dir, key);

                    if (is_part && world.Budget.Changes != 0) {
                        AddStep(steps, SimAction::Change, dir, key);
                    }
                    if (is_part && world.Budget.Destructions != 0 && dir == 0) {
                        AddStep(steps, SimAction::Destroy, dir, key);
                    }
                }
                else if (protocol.IsHeld[key]) {
                    AddStep(steps, works ? SimAction::Load : SimAction::FailLoad, dir, key);
                }
                else {
                    bool is_id_known {_config.ClaimsNeedVisibleRoot ? world.WasRootVisible[key] || (is_created && dir == 0) : is_created || dir != 0};

                    // A claim of a key that is being released waits for the end of the release
                    bool is_busy {!is_side_free && process.Slots[SIDE_SLOT].Job == SimJob::Release && process.Slots[SIDE_SLOT].Key == key};

                    // Both may begin while the storage is away, then their first call throws
                    if (is_main_free && key < _config.WantedKeys[dir] && is_id_known && !is_busy) {
                        AddStep(steps, SimAction::Claim, dir, key);
                    }
                    if (is_side_free && protocol.IsToRelease[key]) {
                        AddStep(steps, SimAction::Release, dir, key);
                    }
                    if (!is_created && dir == 0) {
                        AddStep(steps, SimAction::Create, dir, key);
                    }
                }
            }

            if (works && is_side_free && protocol.HasOldClaims) {
                AddStep(steps, SimAction::DropOldClaims, dir);
            }
            if (is_main_free && is_side_free && _config.MayStop) {
                AddStep(steps, works ? SimAction::Stop : SimAction::StopWithoutClose, dir);
            }
        }

        void StartNextProcess(SimWorld& world, size_t dir)
        {
            SimDirectory& directory {EditDirectory(world, dir)};
            size_t number {directory.StartedProcesses++};
            const SimStart& start {_config.Directories[dir][number]};
            LaunchProcess(world, dir, start.Node, start.Build, strex("d{}s{}", dir, number));
        }

        void LaunchProcess(SimWorld& world, size_t dir, string_view node, int64_t build, string_view token)
        {
            const SimDirectory& directory {*world.Directories[dir]};
            NodeStartRequest request {.Build = build, .Fingerprint = MakeFingerprint(build), .Token = string(token), .KnownTokens = GetTokens(directory, node), .HasRecoveryLog = !directory.Log.empty()};

            if (_rule == BrokenRule::RunClosedInSpiteOfLog) {
                request.HasRecoveryLog = false;
            }
            if (_rule == BrokenRule::UnknownTokenAccepted) {
                for (size_t i {0}; i < _config.Directories.size(); i++) {
                    for (size_t number {0}; number < _config.Directories[i].size(); number++) {
                        request.KnownTokens.emplace_back(strex("d{}s{}", i, number));
                    }
                }
            }

            NodeProtocol protocol {node};
            NodeOperation operation {protocol.BeginStart(std::move(request))};

            auto process {safe_alloc::make_shared<SimProcess>()};
            process->Node = node;
            process->Build = build;
            process->Token = token;
            process->Protocol = MakeProtocol(std::move(protocol));
            world.Processes[dir] = std::move(process);
            _editedProcesses[dir] = true;

            BeginOperation(world, dir, MAIN_SLOT, SimJob::Start, 0, std::move(operation));
        }

        // Whatever the process has sent may still land, until its successor waits for it
        void EndProcess(SimWorld& world, size_t dir)
        {
            shared_ptr<SimProcess> process {world.Processes[dir]};
            SimDirectory& directory {EditDirectory(world, dir)};

            for (const SimWrites& writes : process->LostWrites) {
                AddWrites(directory.OldWrites, writes);
            }

            AddWrites(directory.OldWrites, GetUnsentWrites(world, dir));

            for (size_t i {0}; i < process->Slots.size(); i++) {
                const SimSlot& slot {process->Slots[i]};
                bool is_sent {slot.Operation && slot.Operation->Change && !slot.IsVisible && slot.QueueBefore == 0 && process->Connection == SimConnection::Works};

                if (is_sent) {
                    AddWrites(directory.OldWrites, SimWrites {MakeWrite(*process, slot)});
                }

                ForgetWriter(world, GetWriter(dir, i));
            }

            ForgetWriter(world, GetWriter(dir, BATCH_SLOT));
            world.Processes[dir] = {};
        }

        void BeginOperation(SimWorld& world, size_t dir, size_t slot_index, SimJob job, size_t key, NodeOperation operation)
        {
            SimProcess& process {EditProcess(world, dir)};
            bool was_root_seen {_rule == BrokenRule::LookBeforeRead && job == SimJob::Claim && ReadRecord(world, dir, SimTable::Roots, key)};
            process.Slots[slot_index] = SimSlot {.Operation = MakeOperation(std::move(operation), process.Node, process.Protocol->Protocol.GetRun()), .Job = job, .Key = key, .WasRootSeen = was_root_seen};
            PrepareCall(world, dir, slot_index);
        }

        void PrepareCall(SimWorld& world, size_t dir, size_t slot_index)
        {
            SimProcess& process {EditProcess(world, dir)};
            SimSlot& slot {process.Slots[slot_index]};
            shared_ptr<SimOperation> operation {slot.Operation};

            if (operation->Operation.IsFinished()) {
                FinishOperation(world, dir, slot_index);
                return;
            }

            if (operation->Change) {
                slot.QueueBefore = CountQueueBefore(process, slot);
            }

            NodeCallType type {operation->Call.Type};

            if (type == NodeCallType::LookForRoot && _rule == BrokenRule::ClaimWithoutLook) {
                AnswerOperation(world, dir, slot_index, SimAnswer {.IsApplied = true});
            }
            else if (type == NodeCallType::LookForRoot && _rule == BrokenRule::LookBeforeRead) {
                AnswerOperation(world, dir, slot_index, SimAnswer {.IsApplied = slot.WasRootSeen});
            }
            else if (type == NodeCallType::SaveTokens && slot.Job == SimJob::Start && (_rule == BrokenRule::TokensSavedAfterRecord || (_rule == BrokenRule::TokensSavedOnlyWithNewNumber && !slot.WasNumberTaken))) {
                AnswerOperation(world, dir, slot_index, SimAnswer {});
            }
            else if (_rule == BrokenRule::EndedRunLeftOpen && slot.Job == SimJob::Start && operation->Change && !operation->Call.Doc.Contains(process.Node + "/Run")) {
                EndProcess(world, dir);
            }
        }

        void AnswerOperation(SimWorld& world, size_t dir, size_t slot_index, const SimAnswer& answer)
        {
            SimProcess& process {EditProcess(world, dir)};
            SimSlot& slot {process.Slots[slot_index]};
            slot.IsVisible = false;
            slot.QueueBefore = 0;
            slot.WasNumberTaken = _rule == BrokenRule::TokensSavedOnlyWithNewNumber && slot.Operation->Call.Type == NodeCallType::TakeNumber;
            slot.Operation = AdvanceOperation(*slot.Operation, answer, process);
            PrepareCall(world, dir, slot_index);
        }

        // Ends a dropped operation too
        void FinishOperation(SimWorld& world, size_t dir, size_t slot_index)
        {
            SimProcess& process {EditProcess(world, dir)};
            SimSlot slot {std::exchange(process.Slots[slot_index], SimSlot {})};
            const NodeOperation& operation {slot.Operation->Operation};
            NodeProtocol protocol {process.Protocol->Protocol};

            ForgetWriter(world, GetWriter(dir, slot_index));

            switch (slot.Job) {
            case SimJob::Start: {
                NodeStartResult result {protocol.FinishStart(operation)};

                if (_rule == BrokenRule::None && (result.Status == NodeStartStatus::Failed) == operation.IsFinished()) {
                    Fail("Result", "A start ends with a wrong status");
                }

                if (world.Directories[dir]->IsLogForeign && result.Status == NodeStartStatus::Admitted) {
                    Fail("I9", strex("{} takes the recovery log of a run that is no longer in the network record", process.Node));
                }

                if (result.Status != NodeStartStatus::Admitted) {
                    EndProcess(world, dir);

                    // The refusal tells the operator to throw the log away, unless it belongs to another node of this directory
                    if (result.Status == NodeStartStatus::ForeignLog && world.Directories[dir]->IsLogForeign) {
                        SimDirectory& directory {EditDirectory(world, dir)};
                        directory.Log.clear();
                        directory.IsLogForeign = false;
                    }

                    return;
                }

                if (_rule == BrokenRule::TokensSavedAfterRecord) {
                    vector<string> tokens {GetTokens(*world.Directories[dir], process.Node)};
                    tokens.emplace_back(process.Token);
                    SaveTokens(world, dir, process.Node, tokens);
                }

                process.Stage = SimStage::Running;
                process.Protocol = MakeProtocol(std::move(protocol));

                if (!world.Directories[dir]->Log.empty()) {
                    BeginReplay(world, dir);
                }

                return;
            }
            case SimJob::Claim: {
                NodeClaimResult result {protocol.FinishClaim(operation)};
                bool is_expected {operation.IsFinished() ? result.Status == NodeClaimStatus::Owned || result.Status == NodeClaimStatus::OtherOwner || result.Status == NodeClaimStatus::NotFound : result.Status == NodeClaimStatus::Failed};

                if (_rule == BrokenRule::None && !is_expected) {
                    Fail("Result", strex("A claim ends with the status {}", static_cast<int32_t>(result.Status)));
                }
                if (_rule == BrokenRule::None && result.Status == NodeClaimStatus::Owned && result.WriterNumber != world.Network->Network.Version) {
                    Fail("Result", "A claim returns a writer number that is not the version it has seen last");
                }

                process.IsLoaded[slot.Key] = result.Status == NodeClaimStatus::Owned && slot.Key >= _config.PartsCount;

                if (operation.IsFinished() && result.Status != NodeClaimStatus::Owned) {
                    process.Values[slot.Key] = 0;
                }

                break;
            }
            case SimJob::Release:
                protocol.FinishRelease(operation);

                if (operation.IsFinished()) {
                    process.Values[slot.Key] = 0;
                }

                break;
            case SimJob::DropOldClaims: {
                bool is_dropped {protocol.FinishDropOldClaims(operation)};

                if (_rule == BrokenRule::None && is_dropped != operation.IsFinished()) {
                    Fail("Result", "The end of the old claims has a wrong result");
                }

                break;
            }
            case SimJob::Close: {
                bool is_closed {protocol.FinishClose(operation)};

                if (_rule == BrokenRule::None && operation.IsFinished() && !is_closed) {
                    Fail("Result", "A finished close has not closed the run");
                }

                EndProcess(world, dir);
                return;
            }
            }

            process.Protocol = MakeProtocol(std::move(protocol));
        }

        void RunCall(SimWorld& world, size_t dir, size_t slot_index)
        {
            SimProcess& process {EditProcess(world, dir)};
            SimSlot& slot {process.Slots[slot_index]};
            shared_ptr<SimOperation> operation {slot.Operation};
            const NodeCall& call {operation->Call};
            SimAnswer answer {};

            switch (call.Type) {
            case NodeCallType::WaitOldWrites:
                if (_rule != BrokenRule::OldWritesNotWaitedFor) {
                    EditDirectory(world, dir).OldWrites.clear();
                }

                break;
            case NodeCallType::SaveTokens:
                if (_rule == BrokenRule::TokenFileReplaced && slot.Job == SimJob::Start) {
                    SaveTokens(world, dir, process.Node, {process.Token});
                }
                else {
                    SaveTokens(world, dir, process.Node, call.Tokens);
                }

                break;
            case NodeCallType::TakeNumber:
                if (_rule == BrokenRule::VersionWithoutCounter) {
                    answer.Number = call.MinNumber + 1;
                }
                else {
                    world.Counter = std::max(world.Counter, call.MinNumber) + 1;
                    answer.Number = world.Counter;
                }

                if (_rule == BrokenRule::NumberKeptAfterLostRace && slot.FirstNumber == 0) {
                    slot.FirstNumber = answer.Number;
                }

                // The number is durable, and so is everything before it
                world.Undo.clear();
                break;
            case NodeCallType::Read:
                answer.Record = ReadForCall(world, dir, slot);
                break;
            case NodeCallType::LookForRoot:
                answer.IsApplied = !!ReadRecord(world, dir, SimTable::Roots, slot.Key);
                break;
            case NodeCallType::Insert:
            case NodeCallType::Update:
            case NodeCallType::Delete:
                answer.IsApplied = LandWrite(world, MakeWrite(process, slot), GetWriter(dir, slot_index));

                if (answer.IsApplied && world.Budget.Crashes != 0) {
                    slot.IsVisible = true;
                    return;
                }

                break;
            }

            AnswerOperation(world, dir, slot_index, answer);
        }

        // The call lands later or never, the operation is over
        void LoseCall(SimWorld& world, size_t dir, size_t slot_index)
        {
            SimProcess& process {EditProcess(world, dir)};
            const SimSlot& slot {process.Slots[slot_index]};
            NodeCallType type {slot.Operation->Call.Type};
            world.Budget.LostAnswers--;

            if (IsWriteCall(type) && !slot.IsVisible) {
                AddWrites(process.LostWrites, SimWrites {MakeWrite(process, slot)});
            }

            if (IsWriteCall(type) && _rule == BrokenRule::LostAnswerTakenForApplied) {
                ForgetWriter(world, GetWriter(dir, slot_index));
                AnswerOperation(world, dir, slot_index, SimAnswer {.IsApplied = true});
                return;
            }

            if (IsStorageCall(type)) {
                FailConnection(world, dir);
            }

            FinishOperation(world, dir, slot_index);
        }

        void SaveTokens(SimWorld& world, size_t dir, string_view node, const vector<string>& tokens)
        {
            string file {GetTokenFileName(node)};
            SimDirectory& directory {EditDirectory(world, dir)};

            if (tokens.empty()) {
                directory.TokenFiles.erase(file);
            }
            else {
                directory.TokenFiles[file] = tokens;
            }
        }

        auto ReadForCall(const SimWorld& world, size_t dir, const SimSlot& slot) const -> SimRecordPtr
        {
            const string& node {world.Processes[dir]->Node};

            if (slot.Operation->Call.Owned) {
                SimRecordPtr claim {ReadRecord(world, dir, SimTable::Claims, slot.Key)};

                if (_rule == BrokenRule::OlderClaimTakenForCurrent && claim && claim->Claim.Node == node) {
                    AnyData::Document doc {claim->Doc.Copy()};
                    doc.Assign("Run", world.Processes[dir]->Protocol->Protocol.GetRun());
                    return MakeRecord(SimTable::Claims, std::move(doc));
                }

                return claim;
            }

            if (_rule == BrokenRule::RunsOfOtherBuildNotSeen && slot.Job == SimJob::Start && world.Network && world.Network->Network.Build != world.Processes[dir]->Build) {
                AnyData::Document doc {world.Network->Doc.Copy()};

                for (const auto& name : world.Network->Network.Nodes | std::views::keys) {
                    if (name != node) {
                        doc.Assign(name + "/State", string("Closed"));
                    }
                }

                return MakeRecord(SimTable::Network, std::move(doc));
            }

            return world.Network;
        }

        // The storage takes the next change of the queue, or of the recovery log after a failure
        void CommitChange(SimWorld& world, size_t dir)
        {
            SimProcess& process {EditProcess(world, dir)};
            SimWrite write {process.Connection == SimConnection::Works ? process.Queue[process.VisibleChanges] : world.Directories[dir]->Log[process.ReplayedChanges + process.VisibleChanges]};
            LandWrite(world, write, GetWriter(dir, BATCH_SLOT));
            process.VisibleChanges++;

            if (world.Budget.Crashes == 0) {
                AnswerBatch(world, dir);
            }
        }

        void AnswerBatch(SimWorld& world, size_t dir)
        {
            SimProcess& process {EditProcess(world, dir)};
            size_t count {std::exchange(process.VisibleChanges, size_t {0})};
            ConfirmWrites(world, GetWriter(dir, BATCH_SLOT));

            if (process.Connection == SimConnection::Replays) {
                process.ReplayedChanges += count;
                EndReplay(world, dir);
                return;
            }

            process.Queue.erase(process.Queue.begin(), process.Queue.begin() + numeric_cast<ptrdiff_t>(count));

            for (SimSlot& slot : process.Slots) {
                slot.QueueBefore -= std::min(slot.QueueBefore, count);
            }
        }

        void LoseBatch(SimWorld& world, size_t dir)
        {
            SimProcess& process {EditProcess(world, dir)};
            AddWrites(process.LostWrites, GetUnsentWrites(world, dir));
            world.Budget.LostAnswers--;
            FailConnection(world, dir);
        }

        // From here on the queue lives in the recovery log
        void FailConnection(SimWorld& world, size_t dir)
        {
            SimProcess& process {EditProcess(world, dir)};

            if (!process.Queue.empty()) {
                SimDirectory& directory {EditDirectory(world, dir)};
                directory.Log.insert(directory.Log.end(), process.Queue.begin(), process.Queue.end());
                process.Queue.clear();
            }

            for (SimSlot& slot : process.Slots) {
                slot.QueueBefore = 0;
            }

            process.Connection = SimConnection::Failed;
            process.VisibleChanges = 0;
            process.ReplayedChanges = 0;
            ForgetWriter(world, GetWriter(dir, BATCH_SLOT));
        }

        // The old calls are over, and no crash can take back what is visible now
        void Reconnect(SimWorld& world, size_t dir)
        {
            SimProcess& process {EditProcess(world, dir)};
            process.LostWrites.clear();

            if (_rule != BrokenRule::ReconnectionConfirmsNothing) {
                world.Undo.clear();
            }

            BeginReplay(world, dir);
        }

        void BeginReplay(SimWorld& world, size_t dir)
        {
            SimProcess& process {EditProcess(world, dir)};
            optional<size_t> applied {CountAppliedChanges(world, world.Directories[dir]->Log)};

            if (!applied) {
                Fail("I10", "The recovery log contradicts the storage");
            }

            process.Connection = SimConnection::Replays;
            process.ReplayedChanges = applied.value_or(0);
            EndReplay(world, dir);
        }

        void EndReplay(SimWorld& world, size_t dir)
        {
            SimProcess& process {EditProcess(world, dir)};

            if (process.ReplayedChanges != world.Directories[dir]->Log.size()) {
                return;
            }

            if (process.ReplayedChanges != 0) {
                EditDirectory(world, dir).Log.clear();
            }

            process.Connection = SimConnection::Works;
            process.ReplayedChanges = 0;
        }

        void LandFirstWrite(SimWorld& world, vector<SimWrites>& lists, size_t index)
        {
            SimWrite write {lists[index].front()};
            lists[index].erase(lists[index].begin());

            if (lists[index].empty()) {
                lists.erase(lists.begin() + numeric_cast<ptrdiff_t>(index));
            }

            LandWrite(world, write, std::nullopt);
        }

        // Applies the change as the storage does, false when its condition does not match
        auto LandWrite(SimWorld& world, const SimWrite& write, optional<size_t> writer) -> bool
        {
            const SimChange& change {*write.Change};
            SimRecordPtr& record {EditRecord(world, change.Table, change.Key)};

            if (change.IsConditional && !IsConditionBroken(change) && !DoesMatch(record, change)) {
                return false;
            }

            if (!change.IsConditional && change.Type == NodeCallType::Insert && record) {
                Fail("I10", strex("A queued insert of {} meets a record", change.Node));
            }
            if (!change.IsConditional && change.Type != NodeCallType::Insert && !record && _rule == BrokenRule::None) {
                Fail("Order", strex("A queued change of {} finds no record", change.Node));
            }

            SimRecordPtr changed {ApplyChange(record, change)};

            if (change.Table == SimTable::Network) {
                CheckNetworkChange(world, record, changed);
                world.UsedVersions.emplace_back(changed->Network.Version);
            }
            else if (!change.IsConditional) {
                CheckPartChange(world, write, record, changed);
            }

            KeepLeftValues(world, write, record, changed);

            if (world.Budget.Crashes != 0) {
                world.Undo.emplace_back(SimUndo {.Table = change.Table, .Key = change.Key, .Before = record, .Writer = writer});
            }

            record = std::move(changed);

            if (change.Table == SimTable::Roots && record) {
                world.WasRootVisible[change.Key] = true;
            }

            return true;
        }

        void CheckNetworkChange(const SimWorld& world, const SimRecordPtr& before, const SimRecordPtr& after)
        {
            const NetworkRecord& network {after->Network};

            if (std::ranges::find(world.UsedVersions, network.Version) != world.UsedVersions.end()) {
                Fail("I5", strex("Two changes of the network record have the version {}", network.Version));
            }
            if (before && network.Version <= before->Network.Version) {
                Fail("I5", strex("The version of the network record goes from {} to {}", before->Network.Version, network.Version));
            }
            if (_rule == BrokenRule::None && before && network.Build < before->Network.Build) {
                Fail("Order", strex("The build of the network goes from {} to {}", before->Network.Build, network.Build));
            }

            for (const auto& [node, run] : network.Nodes) {
                if (run.Run > network.Version || run.ClaimsFrom > network.Version) {
                    Fail("I5", strex("The numbers of {} are above the version of the network record", node));
                }

                if (before && before->Network.Nodes.contains(node)) {
                    const NodeRun& earlier {before->Network.Nodes.at(node)};

                    if (run.Run < earlier.Run || run.ClaimsFrom < earlier.ClaimsFrom) {
                        Fail("I5", strex("The numbers of {} fall", node));
                    }
                }
            }
        }

        void CheckPartChange(const SimWorld& world, const SimWrite& write, const SimRecordPtr& before, const SimRecordPtr& after)
        {
            const SimChange& change {*write.Change};
            const SimRecordPtr& claim {world.Claims[change.Key]};
            bool is_owned {claim && IsClaimCounted(world, claim->Claim)};

            if (write.IsStale) {
                Fail("I6", strex("A change of {} lands after another process has loaded the part", change.Node));
            }
            if (is_owned && claim->Claim.Node != change.Node) {
                Fail("I10", strex("A change of {} lands in a part of {}", change.Node, claim->Claim.Node));
            }

            // Not a rule of the protocol by itself, but nothing else is expected from it
            if (_rule == BrokenRule::None && change.Table == SimTable::Roots) {
                if (!is_owned) {
                    Fail("Order", strex("A change of {} lands in a part that nobody owns", change.Node));
                }
                if (before && after && after->Value != before->Value + 1) {
                    Fail("Order", strex("The value of a part goes from {} to {}", before->Value, after->Value));
                }
            }
        }

        // A release or a close ends the claim of its author, who has written this value before
        void KeepLeftValues(SimWorld& world, const SimWrite& write, const SimRecordPtr& before, const SimRecordPtr& after) const
        {
            const SimChange& change {*write.Change};

            if (change.Table == SimTable::Claims && before && !after) {
                world.LeftValues[change.Key] = std::max(world.LeftValues[change.Key], write.LeftValues[change.Key]);
            }

            for (size_t key {0}; key < _keys.size() && change.Table == SimTable::Network; key++) {
                const SimRecordPtr& claim {world.Claims[key]};

                if (claim && claim->Claim.Node == change.Node && claim->Claim.Run == change.Run) {
                    world.LeftValues[key] = std::max(world.LeftValues[key], write.LeftValues[key]);
                }
            }
        }

        void ClaimKey(SimWorld& world, size_t dir, size_t key)
        {
            SimProcess& process {EditProcess(world, dir)};
            NodeProtocol protocol {process.Protocol->Protocol};
            bool was_to_release {process.Protocol->IsToRelease[key]};
            NodeOperation operation {protocol.BeginClaim(_keys[key])};

            if (operation.IsFinished()) {
                NodeClaimResult result {protocol.FinishClaim(operation)};

                if (!was_to_release || result.Status != NodeClaimStatus::Owned || result.WriterNumber != 0) {
                    Fail("Result", "A claim without a request does not take an unused key back");
                }

                process.IsLoaded[key] = key >= _config.PartsCount;
                process.Protocol = MakeProtocol(std::move(protocol));
                return;
            }

            process.Protocol = MakeProtocol(std::move(protocol));
            BeginOperation(world, dir, MAIN_SLOT, SimJob::Claim, key, std::move(operation));

            if (_rule == BrokenRule::UnsureKeyTakenBack && was_to_release) {
                AnyData::Document doc {};
                doc.Emplace("Node", process.Node);
                doc.Emplace("Run", process.Protocol->Protocol.GetRun());
                AnswerOperation(world, dir, MAIN_SLOT, SimAnswer {.Record = MakeRecord(SimTable::Claims, std::move(doc))});
            }
        }

        void LoadPart(SimWorld& world, size_t dir, size_t key)
        {
            SimRecordPtr root {ReadRecord(world, dir, SimTable::Roots, key)};

            if (!IsNewEnough(world, root, key)) {
                Fail("I7", strex("{} is loaded with the value {} instead of {}", _keys[key], root ? root->Value : 0, world.LeftValues[key]));
            }

            SimProcess& process {EditProcess(world, dir)};

            if (!root) {
                process.Values[key] = 0;
                ReleaseKey(world, dir, key);
                return;
            }

            process.Values[key] = root->Value;
            process.IsLoaded[key] = true;
            MarkStaleWrites(world, dir, key);
        }

        void ReleaseKey(SimWorld& world, size_t dir, size_t key)
        {
            SimProcess& process {EditProcess(world, dir)};
            NodeProtocol protocol {process.Protocol->Protocol};
            protocol.Release(_keys[key]);
            process.Protocol = MakeProtocol(std::move(protocol));
            process.IsLoaded[key] = false;
        }

        void ChangePart(SimWorld& world, size_t dir, size_t key)
        {
            SimProcess& process {EditProcess(world, dir)};
            process.Values[key]++;
            world.Budget.Changes--;
            QueueChange(world, dir, NodeCallType::Update, SimTable::Roots, key, MakeRootDocument(process.Values[key]));
        }

        void CreatePart(SimWorld& world, size_t dir, size_t key)
        {
            SimProcess& process {EditProcess(world, dir)};
            NodeProtocol protocol {process.Protocol->Protocol};
            optional<AnyData::Document> claim {protocol.RegisterPart(std::get<ident_t>(_keys[key]))};
            FO_VERIFY_AND_THROW(claim, "New part of a network has no claim record", _keys[key]);

            process.Protocol = MakeProtocol(std::move(protocol));
            process.Values[key] = 1;
            process.IsLoaded[key] = true;
            world.Budget.Creations--;

            if (_rule == BrokenRule::RootQueuedBeforeClaim) {
                QueueChange(world, dir, NodeCallType::Insert, SimTable::Roots, key, MakeRootDocument(1));
                QueueChange(world, dir, NodeCallType::Insert, SimTable::Claims, key, *claim);
            }
            else {
                QueueChange(world, dir, NodeCallType::Insert, SimTable::Claims, key, *claim);
                QueueChange(world, dir, NodeCallType::Insert, SimTable::Roots, key, MakeRootDocument(1));
            }
        }

        void DestroyPart(SimWorld& world, size_t dir, size_t key)
        {
            SimProcess& process {EditProcess(world, dir)};
            process.Values[key] = GONE_VALUE;
            world.IsDestroyed[key] = true;
            world.Budget.Destructions--;
            QueueChange(world, dir, NodeCallType::Delete, SimTable::Roots, key, AnyData::Document {});
            ReleaseKey(world, dir, key);
        }

        void RunRelease(SimWorld& world, size_t dir, size_t key)
        {
            SimProcess& process {EditProcess(world, dir)};
            NodeProtocol protocol {process.Protocol->Protocol};
            bool is_queued {_rule == BrokenRule::ReleaseIsQueued && NodeProtocol {protocol}.BeginClaim(_keys[key]).IsFinished()};
            NodeOperation operation {protocol.BeginRelease(_keys[key])};
            process.Protocol = MakeProtocol(std::move(protocol));
            BeginOperation(world, dir, SIDE_SLOT, SimJob::Release, key, std::move(operation));

            if (is_queued) {
                SimWrite write {MakeWrite(process, process.Slots[SIDE_SLOT])};
                write.Change = MakeChange(NodeCallType::Delete, SimTable::Claims, key, false, AnyData::Document {}, AnyData::Document {}, process.Node, process.Protocol->Protocol.GetRun());
                QueueWrite(world, dir, std::move(write));
                AnswerOperation(world, dir, SIDE_SLOT, SimAnswer {.IsApplied = true});
            }
        }

        void CloseRun(SimWorld& world, size_t dir)
        {
            SimProcess& process {EditProcess(world, dir)};
            NodeProtocol protocol {process.Protocol->Protocol};
            NodeOperation operation {protocol.BeginClose()};
            process.Protocol = MakeProtocol(std::move(protocol));
            process.Stage = SimStage::Closing;
            process.IsLoaded = {};
            BeginOperation(world, dir, MAIN_SLOT, SimJob::Close, 0, std::move(operation));
        }

        // The operator waits until the old writes are over. No run may use the logs that are left
        void RemoveNetwork(SimWorld& world)
        {
            world.Budget.Removals--;
            world.Network = {};
            world.Undo.clear();

            for (size_t dir {0}; dir < _config.Directories.size(); dir++) {
                SimDirectory& directory {EditDirectory(world, dir)};
                directory.IsLogForeign = !directory.Log.empty();

                if (_rule != BrokenRule::NetworkRemovedDuringOldWrites) {
                    directory.OldWrites.clear();
                }
            }
        }

        // Takes back the last visible writes. Whoever waits for an answer gets none, everybody else notices nothing
        void CrashStorage(SimWorld& world, size_t count)
        {
            for (size_t i {0}; i < count; i++) {
                SimUndo undo {std::move(world.Undo.back())};
                world.Undo.pop_back();
                EditRecord(world, undo.Table, undo.Key) = std::move(undo.Before);
            }

            world.Undo.clear();
            world.Budget.Crashes--;

            for (size_t dir {0}; dir < _config.Directories.size(); dir++) {
                if (!world.Directories[dir]->OldWrites.empty()) {
                    EditDirectory(world, dir).OldWrites.clear();
                }
                if (!world.Processes[dir]) {
                    continue;
                }

                const SimProcess& process {*world.Processes[dir]};
                array<bool, 2> is_lost {process.Slots[MAIN_SLOT].IsVisible, process.Slots[SIDE_SLOT].IsVisible};

                if (!process.LostWrites.empty()) {
                    EditProcess(world, dir).LostWrites.clear();
                }
                if (is_lost[MAIN_SLOT] || is_lost[SIDE_SLOT] || process.VisibleChanges != 0) {
                    FailConnection(world, dir);
                }

                for (size_t i {0}; i < is_lost.size(); i++) {
                    if (is_lost[i] && world.Processes[dir]) {
                        EditProcess(world, dir).Slots[i].IsVisible = false;
                        FinishOperation(world, dir, i);
                    }
                }
            }
        }

        void QueueChange(SimWorld& world, size_t dir, NodeCallType type, SimTable table, size_t key, const AnyData::Document& doc)
        {
            const SimProcess& process {*world.Processes[dir]};
            QueueWrite(world, dir, SimWrite {.Change = MakeChange(type, table, key, false, AnyData::Document {}, doc, process.Node, process.Protocol->Protocol.GetRun())});
        }

        void QueueWrite(SimWorld& world, size_t dir, SimWrite write)
        {
            SimProcess& process {EditProcess(world, dir)};
            SimWrites& target {process.Connection == SimConnection::Works ? process.Queue : EditDirectory(world, dir).Log};
            target.emplace_back(std::move(write));
        }

        // The storage has the writes up to the answered one for good
        void ConfirmWrites(SimWorld& world, size_t writer) const
        {
            for (size_t i {world.Undo.size()}; i != 0; i--) {
                if (world.Undo[i - 1].Writer == writer) {
                    world.Undo.erase(world.Undo.begin(), world.Undo.begin() + numeric_cast<ptrdiff_t>(i));
                    return;
                }
            }
        }

        void ForgetWriter(SimWorld& world, size_t writer) const
        {
            for (SimUndo& undo : world.Undo) {
                if (undo.Writer == writer) {
                    undo.Writer = std::nullopt;
                }
            }
        }

        void MarkStaleWrites(SimWorld& world, size_t loader, size_t key)
        {
            auto is_overtaken {[key](const SimWrite& write) { return !write.IsStale && write.Change->Key == key && write.Change->Table != SimTable::Network && !write.Change->IsConditional; }};
            auto has_overtaken {[&is_overtaken](const SimWrites& writes) { return std::ranges::any_of(writes, is_overtaken); }};
            auto mark {[&is_overtaken](SimWrites& writes) {
                for (SimWrite& write : writes) {
                    write.IsStale = write.IsStale || is_overtaken(write);
                }
            }};

            for (size_t dir {0}; dir < _config.Directories.size(); dir++) {
                const SimDirectory& directory {*world.Directories[dir]};

                if (has_overtaken(directory.Log) || std::ranges::any_of(directory.OldWrites, has_overtaken)) {
                    SimDirectory& edited {EditDirectory(world, dir)};
                    mark(edited.Log);
                    std::ranges::for_each(edited.OldWrites, mark);
                }

                if (dir != loader && world.Processes[dir] && (has_overtaken(world.Processes[dir]->Queue) || std::ranges::any_of(world.Processes[dir]->LostWrites, has_overtaken))) {
                    SimProcess& edited {EditProcess(world, dir)};
                    mark(edited.Queue);
                    std::ranges::for_each(edited.LostWrites, mark);
                }
            }
        }

        void CheckProcess(const SimWorld& world, size_t dir, array<int32_t, MAX_KEYS>& holders)
        {
            const SimProcess& process {*world.Processes[dir]};

            if (process.Stage != SimStage::Running) {
                if (std::ranges::find(process.Protocol->IsHeld, true) != process.Protocol->IsHeld.end()) {
                    Fail("I1", strex("{}@{} holds something before its run or after it", process.Node, dir));
                }

                return;
            }

            int64_t run {process.Protocol->Protocol.GetRun()};
            nptr<const NodeRun> entry {FindNodeRun(world, process.Node)};

            if (!entry || entry->State != NodeRunState::Open || entry->Run != run || entry->Token != process.Token) {
                Fail("I3", strex("{}@{} runs with the run {}, which is not the open one", process.Node, dir, run));
                return;
            }
            if (world.Network->Network.Build != process.Build || world.Network->Network.Fingerprint != MakeFingerprint(process.Build)) {
                Fail("I4", strex("{}@{} runs the build {} in a network of the build {}", process.Node, dir, process.Build, world.Network->Network.Build));
            }

            for (size_t key {0}; key < _keys.size(); key++) {
                if (process.Protocol->IsHeld[key]) {
                    SimRecordPtr claim {ReadRecord(world, dir, SimTable::Claims, key)};
                    holders[key]++;

                    if (!claim || claim->Claim.Node != process.Node || claim->Claim.Run != run || !IsClaimCounted(world, claim->Claim)) {
                        Fail("I2", strex("{}@{} holds {}, but the claim is {}", process.Node, dir, _keys[key], claim ? PrintDocument(claim->Doc) : "none"));
                    }
                }
                else if (_rule == BrokenRule::None && world.Claims[key] && !process.Protocol->IsToRelease[key] && !IsKeyInProgress(process, key)) {
                    const NodeClaim& claim {world.Claims[key]->Claim};

                    // Nobody would get the key before the end of this run
                    if (claim.Node == process.Node && claim.Run == run) {
                        Fail("Order", strex("{}@{} has forgotten its claim of {}", process.Node, dir, _keys[key]));
                    }
                }
            }
        }

        static auto IsKeyInProgress(const SimProcess& process, size_t key) -> bool
        {
            return std::ranges::any_of(process.Slots, [key](const SimSlot& slot) { return slot.Operation && (slot.Job == SimJob::Claim || slot.Job == SimJob::Release) && slot.Key == key; });
        }

        void CheckAbandonedLog(const SimWorld& world, const SimDirectory& directory)
        {
            if (!HasOwnLog(directory)) {
                return;
            }

            const SimChange& change {*directory.Log.front().Change};
            nptr<const NodeRun> entry {FindNodeRun(world, change.Node)};

            if (!entry || entry->State != NodeRunState::Open) {
                Fail("I9", strex("The recovery log of the run {} of {} is left without an open run", change.Run, change.Node));
            }
            else if (_rule == BrokenRule::None && entry->ClaimsFrom > change.Run) {
                Fail("Order", strex("The claims of the run {} of {} end before its recovery log is replayed", change.Run, change.Node));
            }
        }

        void RunToRest(SimWorld world, int64_t build, bool is_reversed, const array<bool, MAX_DIRECTORIES>& is_away)
        {
            if (_violation) {
                return;
            }

            array<bool, MAX_KEYS> is_claimed {};
            world.Budget = {};
            world.Undo.clear();

            for (size_t dir {0}; dir < _config.Directories.size(); dir++) {
                world.Processes[dir] = {};
                _editedDirectories = {};
                EditDirectory(world, dir).OldWrites.clear();
            }

            for (int32_t round {0}; round < REST_ROUNDS; round++) {
                for (size_t i {0}; i < _config.Directories.size(); i++) {
                    size_t dir {is_reversed ? _config.Directories.size() - 1 - i : i};
                    vector<string> nodes {is_away[dir] ? vector<string> {} : GetOpenNodes(world, dir)};

                    if (nodes.empty() && !is_away[dir]) {
                        nodes.emplace_back(_config.Directories[dir].front().Node);
                    }

                    for (const string& node : nodes) {
                        uint64_t id {MakeRestId(world, is_away, is_claimed)};

                        for (uint64_t value : {HashText(node), numeric_cast<uint64_t>(dir), numeric_cast<uint64_t>(round), numeric_cast<uint64_t>(build), is_reversed ? uint64_t {1} : uint64_t {0}}) {
                            id = MixHash(id, value);
                        }

                        // From the same place of the same run another state has come to rest before
                        if (!_knownRests.emplace(id).second) {
                            return;
                        }

                        RunNodeOnce(world, dir, node, build, strex("d{}r{}{}", dir, round, node), is_claimed);

                        if (_violation) {
                            _violation->Text = strex("{} (while the network comes to rest with the build {})", _violation->Text, build);
                            return;
                        }
                    }
                }

                if (GetUnrest(world, is_claimed).empty()) {
                    return;
                }
            }

            Fail("I11", strex("{} (with the build {})\n{}", GetUnrest(world, is_claimed), build, DescribeWorld(world)));
        }

        auto MakeRestId(SimWorld& world, const array<bool, MAX_DIRECTORIES>& is_away, const array<bool, MAX_KEYS>& is_claimed) -> uint64_t
        {
            for (size_t dir {0}; dir < _config.Directories.size(); dir++) {
                SealDirectory(*world.Directories[dir]);
            }

            uint64_t id {MakeContentId(world)};

            for (bool value : is_away) {
                id = MixHash(id, value ? 1 : 0);
            }
            for (bool value : is_claimed) {
                id = MixHash(id, value ? 1 : 0);
            }

            return id;
        }

        void RunNodeOnce(SimWorld& world, size_t dir, string_view node, int64_t build, string_view token, array<bool, MAX_KEYS>& is_claimed)
        {
            auto take_step {[this, &world, dir](SimAction action, size_t index) {
                TakeStep(world, SimStep {.Action = action, .Directory = numeric_cast<uint8_t>(dir), .Index = numeric_cast<uint8_t>(index)});
                CheckWorld(world);
            }};

            _editedProcesses = {};
            _editedDirectories = {};
            LaunchProcess(world, dir, node, build, token);
            RunSlot(world, dir, MAIN_SLOT);

            if (!world.Processes[dir]) {
                return;
            }

            while (world.Processes[dir]->Connection == SimConnection::Replays && !_violation) {
                take_step(SimAction::CommitChange, 0);
            }

            for (size_t key {0}; key < _keys.size() && !_violation; key++) {
                take_step(SimAction::Claim, key);
                RunSlot(world, dir, MAIN_SLOT);

                if (world.Processes[dir]->Protocol->IsHeld[key] && !_violation) {
                    is_claimed[key] = true;

                    if (!world.Processes[dir]->IsLoaded[key]) {
                        take_step(SimAction::Load, key);
                    }
                }
            }

            if (world.Processes[dir]->Protocol->HasOldClaims && !_violation) {
                take_step(SimAction::DropOldClaims, 0);
                RunSlot(world, dir, SIDE_SLOT);
            }

            if (!_violation) {
                take_step(SimAction::Stop, 0);
                RunSlot(world, dir, MAIN_SLOT);
            }
        }

        void RunSlot(SimWorld& world, size_t dir, size_t slot_index)
        {
            while (world.Processes[dir] && world.Processes[dir]->Slots[slot_index].Operation && !_violation) {
                TakeStep(world, SimStep {.Action = SimAction::RunCall, .Directory = numeric_cast<uint8_t>(dir), .Index = numeric_cast<uint8_t>(slot_index)});
                CheckWorld(world);
            }
        }

        // What is wrong with a network that should have come to rest
        auto GetUnrest(const SimWorld& world, const array<bool, MAX_KEYS>& is_claimed) const -> string
        {
            for (size_t dir {0}; dir < _config.Directories.size(); dir++) {
                if (HasOwnLog(*world.Directories[dir])) {
                    return strex("A recovery log is left in the directory {}", dir);
                }
            }

            for (size_t key {0}; key < _keys.size(); key++) {
                if (!is_claimed[key] && (key >= _config.PartsCount || world.Roots[key])) {
                    return strex("Nobody could claim {}", _keys[key]);
                }
                if (world.Claims[key] && IsClaimCounted(world, world.Claims[key]->Claim)) {
                    return strex("The claim of {} still counts", _keys[key]);
                }
            }

            if (world.Network) {
                for (const auto& [node, run] : world.Network->Network.Nodes) {
                    if (run.State == NodeRunState::Open) {
                        return strex("The run of {} is still open", node);
                    }
                }
            }

            return {};
        }

        // The nodes that have an open run from this directory
        auto GetOpenNodes(const SimWorld& world, size_t dir) const -> vector<string>
        {
            vector<string> nodes {};

            if (world.Network) {
                for (const auto& [node, run] : world.Network->Network.Nodes) {
                    if (run.State == NodeRunState::Open && GetTokenDirectory(run.Token) == dir) {
                        nodes.emplace_back(node);
                    }
                }
            }

            return nodes;
        }

        static auto HasOwnLog(const SimDirectory& directory) -> bool { return !directory.Log.empty() && !directory.IsLogForeign; }

        auto EditProcess(SimWorld& world, size_t dir) -> SimProcess&
        {
            if (!_editedProcesses[dir]) {
                world.Processes[dir] = safe_alloc::make_shared<SimProcess>(*world.Processes[dir]);
                _editedProcesses[dir] = true;
            }

            return *world.Processes[dir];
        }

        auto EditDirectory(SimWorld& world, size_t dir) -> SimDirectory&
        {
            if (!_editedDirectories[dir]) {
                world.Directories[dir] = safe_alloc::make_shared<SimDirectory>(*world.Directories[dir]);
                _editedDirectories[dir] = true;
            }

            return *world.Directories[dir];
        }

        void SealProcess(SimProcess& process) const
        {
            SimText text {};
            AppendValue(text, HashText(process.Token));
            AppendValue(text, static_cast<uint64_t>(process.Stage));
            AppendValue(text, static_cast<uint64_t>(process.Connection));
            AppendValue(text, process.ReplayedChanges);
            AppendValue(text, process.VisibleChanges);
            AppendText(text, process.Protocol->Text);

            for (const SimSlot& slot : process.Slots) {
                AppendValue(text, slot.Operation ? 1 : 0);

                if (slot.Operation) {
                    AppendText(text, slot.Operation->Text);
                    AppendValue(text, slot.QueueBefore);
                    AppendValue(text, (slot.IsVisible ? 1 : 0) + (slot.WasNumberTaken ? 2 : 0) + (slot.WasRootSeen ? 4 : 0));

                    if (slot.FirstNumber != 0) {
                        text.Numbers.emplace_back(slot.FirstNumber);
                    }
                }
            }

            AppendWrites(text, process.Queue);
            AppendValue(text, process.LostWrites.size());

            for (const SimWrites& writes : process.LostWrites) {
                AppendWrites(text, writes);
            }

            for (size_t key {0}; key < _keys.size(); key++) {
                AppendValue(text, numeric_cast<uint64_t>(process.Values[key]));
                AppendValue(text, process.IsLoaded[key] ? 1 : 0);
            }

            process.Text = std::move(text);
        }

        void SealDirectory(SimDirectory& directory) const
        {
            SimText files {};
            AppendValue(files, directory.TokenFiles.size());

            for (const auto& [name, tokens] : directory.TokenFiles) {
                AppendValue(files, HashText(name));
                AppendValue(files, tokens.size());

                for (const string& token : tokens) {
                    AppendValue(files, HashText(token));
                }
            }

            AppendWrites(files, directory.Log);
            AppendValue(files, directory.IsLogForeign ? 1 : 0);
            directory.Files = std::move(files);

            SimText text {};
            AppendValue(text, directory.StartedProcesses);
            AppendValue(text, directory.OldWrites.size());

            for (const SimWrites& writes : directory.OldWrites) {
                AppendWrites(text, writes);
            }

            directory.Text = std::move(text);
        }

        void AppendRecord(SimText& text, const SimRecordPtr& record) const
        {
            AppendValue(text, record ? 1 : 0);

            if (record) {
                AppendText(text, record->Text);
            }
        }

        // The records and the files, without the counter: it is above every other number
        void AppendContent(SimText& text, const SimWorld& world) const
        {
            AppendRecord(text, world.Network);

            for (size_t key {0}; key < _keys.size(); key++) {
                AppendRecord(text, world.Claims[key]);
                AppendRecord(text, world.Roots[key]);
                AppendValue(text, numeric_cast<uint64_t>(world.LeftValues[key]));
                AppendValue(text, world.IsDestroyed[key] ? 1 : 0);
            }

            for (size_t dir {0}; dir < _config.Directories.size(); dir++) {
                AppendText(text, world.Directories[dir]->Files);
            }
        }

        // Replaces every number by its rank among all of them
        auto RankNumbers(const SimText& text) -> uint64_t
        {
            uint64_t id {text.Hash};
            _scratchNumbers.assign(text.Numbers.begin(), text.Numbers.end());
            std::ranges::sort(_scratchNumbers);
            _scratchNumbers.erase(std::unique(_scratchNumbers.begin(), _scratchNumbers.end()), _scratchNumbers.end());

            for (int64_t number : text.Numbers) {
                id = MixHash(id, numeric_cast<uint64_t>(std::ranges::lower_bound(_scratchNumbers, number) - _scratchNumbers.begin()));
            }

            return id;
        }

        auto MakeProtocol(NodeProtocol protocol) -> shared_ptr<SimProtocol>
        {
            // Any key may be the next to go here, so the order of the releases makes no other state
            string printed {protocol.Describe()};
            printed.erase(std::min(printed.find(", to release"), printed.size()));
            uint64_t id {HashText(printed)};
            auto it {_protocols.find(id)};

            if (it != _protocols.end()) {
                return it->second;
            }

            auto result {safe_alloc::make_shared<SimProtocol>(SimProtocol {.Protocol = std::move(protocol)})};
            vector<DataBaseKey> keys_to_release {result->Protocol.GetKeysToRelease()};

            for (size_t key {0}; key < _keys.size(); key++) {
                result->IsHeld[key] = result->Protocol.IsHeld(_keys[key]);
                result->IsToRelease[key] = std::ranges::find(keys_to_release, _keys[key]) != keys_to_release.end();
            }

            result->HasOldClaims = !result->Protocol.BeginDropOldClaims().IsFinished();
            result->Text = ReadText(printed);
            result->Id = id;
            _protocols.emplace(id, result);
            return result;
        }

        auto MakeOperation(NodeOperation operation, string_view node, int64_t run) -> shared_ptr<SimOperation>
        {
            string printed {operation.Describe()};
            auto result {safe_alloc::make_shared<SimOperation>(SimOperation {.Operation = std::move(operation)})};
            result->Id = HashText(printed);
            result->Text = ReadText(printed);

            if (!result->Operation.IsFinished()) {
                result->Call = result->Operation.GetCall();
            }

            const NodeCall& call {result->Call};

            if (IsWriteCall(call.Type)) {
                size_t key {call.Owned ? numeric_cast<size_t>(std::ranges::find(_keys, *call.Owned) - _keys.begin()) : 0};
                result->Change = MakeChange(call.Type, call.Owned ? SimTable::Claims : SimTable::Network, key, true, call.Expected, call.Doc, node, run);
            }

            // Finds a field that Describe() has forgotten
            uint64_t call_id {HashText(PrintCall(call))};
            auto [it, inserted] {_callsByOperation.try_emplace(result->Id, call_id)};

            if (!inserted && it->second != call_id) {
                Fail("Describe", strex("Equal descriptions have different calls: {}", printed));
            }

            return result;
        }

        auto AdvanceOperation(const SimOperation& operation, const SimAnswer& answer, const SimProcess& process) -> shared_ptr<SimOperation>
        {
            uint64_t id {MixHash(operation.Id, answer.IsApplied ? 1 : 0)};
            id = MixHash(id, numeric_cast<uint64_t>(answer.Number));
            id = MixHash(id, answer.Record ? answer.Record->Id : 0);
            auto it {_nextOperations.find(id)};

            if (it != _nextOperations.end()) {
                return it->second;
            }

            NodeOperation next {operation.Operation};
            next.SetAnswer(NodeAnswer {.Applied = answer.IsApplied, .Number = answer.Number, .Doc = answer.Record ? answer.Record->Doc.Copy() : AnyData::Document {}});

            shared_ptr<SimOperation> result {MakeOperation(std::move(next), process.Node, process.Protocol->Protocol.GetRun())};
            _nextOperations.emplace(id, result);
            return result;
        }

        // The call of an operation as the storage gets it
        auto MakeWrite(const SimProcess& process, const SimSlot& slot) const -> SimWrite
        {
            const NodeCall& call {slot.Operation->Call};
            SimWrite write {.Change = slot.Operation->Change};

            if (slot.Job == SimJob::Release) {
                write.LeftValues[slot.Key] = process.Values[slot.Key];
            }
            if (slot.Job == SimJob::Close) {
                write.LeftValues = process.Values;
            }

            bool is_number_kept {_rule == BrokenRule::NumberKeptAfterLostRace && slot.Job == SimJob::Start};
            bool is_claims_drop {_rule == BrokenRule::OldClaimsDroppedAtAdmission && slot.Job == SimJob::Start && call.Doc.Contains(process.Node + "/Run")};

            if (is_number_kept || is_claims_drop) {
                AnyData::Document doc {call.Doc.Copy()};
                int64_t number {call.Doc["Version"].AsInt64()};

                for (const auto& [name, value] : call.Doc) {
                    if (is_number_kept && value.Type() == AnyData::ValueType::Int64 && value.AsInt64() == number) {
                        doc.Assign(name, slot.FirstNumber);
                    }
                }

                if (is_claims_drop) {
                    doc.Assign(process.Node + "/ClaimsFrom", number);
                }

                write.Change = MakeChange(call.Type, SimTable::Network, 0, true, call.Expected, doc, process.Node, 0);
            }

            return write;
        }

        static void AddWrites(vector<SimWrites>& lists, SimWrites writes)
        {
            if (writes.empty()) {
                return;
            }

            // The lists are independent, so their order must not make two states out of one
            uint64_t order {writes.front().Change->Text.Hash};
            auto it {std::ranges::find_if(lists, [order](const SimWrites& other) { return other.front().Change->Text.Hash > order; })};
            lists.insert(it, std::move(writes));
        }

        auto GetUnsentWrites(const SimWorld& world, size_t dir) const -> SimWrites
        {
            const SimProcess& process {*world.Processes[dir]};
            const SimWrites& log {world.Directories[dir]->Log};
            auto visible_changes {numeric_cast<ptrdiff_t>(process.VisibleChanges)};

            switch (process.Connection) {
            case SimConnection::Works:
                return SimWrites {process.Queue.begin() + visible_changes, process.Queue.end()};
            case SimConnection::Failed:
                return {};
            case SimConnection::Replays:
                return SimWrites {log.begin() + numeric_cast<ptrdiff_t>(process.ReplayedChanges) + visible_changes, log.end()};
            }

            return {};
        }

        auto CountBatch(const SimWorld& world, size_t dir) const -> size_t
        {
            const SimProcess& process {*world.Processes[dir]};

            switch (process.Connection) {
            case SimConnection::Works:
                return process.Queue.size();
            case SimConnection::Failed:
                return 0;
            case SimConnection::Replays:
                return world.Directories[dir]->Log.size() - process.ReplayedChanges;
            }

            return 0;
        }

        auto CountQueueBefore(const SimProcess& process, const SimSlot& slot) const -> size_t
        {
            const SimChange& change {*slot.Operation->Change};

            if ((_rule == BrokenRule::ReleaseDoesNotWaitForQueue && slot.Job == SimJob::Release) || (_rule == BrokenRule::CloseDoesNotWaitForQueue && slot.Job == SimJob::Close)) {
                return 0;
            }

            if (slot.Operation->Call.Order == DataBaseChangeOrder::AfterQueue) {
                return process.Queue.size();
            }

            // A change past the queue waits only for the changes of its record
            for (size_t i {process.Queue.size()}; i != 0; i--) {
                if (process.Queue[i - 1].Change->Table == change.Table && process.Queue[i - 1].Change->Key == change.Key) {
                    return i;
                }
            }

            return 0;
        }

        // The longest beginning of the log that agrees with every record, as a server finds the place where it goes on
        auto CountAppliedChanges(const SimWorld& world, const SimWrites& log) const -> optional<size_t>
        {
            for (size_t count {log.size() + 1}; count != 0; count--) {
                if (std::ranges::all_of(log, [&](const SimWrite& write) { return DoesRecordAgree(world, log, count - 1, *write.Change); })) {
                    return count - 1;
                }
            }

            return std::nullopt;
        }

        // Whether the record can be the result of the first `count` changes
        auto DoesRecordAgree(const SimWorld& world, const SimWrites& log, size_t count, const SimChange& target) const -> bool
        {
            const SimRecordPtr& record {GetRecord(world, target.Table, target.Key)};
            AnyData::Document expected {};
            bool is_known {false};
            bool is_inserted_next {false};

            for (size_t i {0}; i < log.size(); i++) {
                const SimChange& change {*log[i].Change};

                if (change.Table != target.Table || change.Key != target.Key) {
                    continue;
                }

                if (i >= count) {
                    is_inserted_next = change.Type == NodeCallType::Insert;
                    break;
                }

                if (change.Type != NodeCallType::Update) {
                    expected = change.Doc.Copy();
                    is_known = true;
                }
                else if (!is_known || !expected.Empty()) {
                    AssignFields(expected, change.Doc);
                }
            }

            if (is_known) {
                return record ? record->Doc == expected : expected.Empty();
            }

            return !record || (!is_inserted_next && HasFields(record->Doc, expected));
        }

        // The own queue is laid over the storage, and so is the recovery log when the test looks at a failed node
        static auto ReadRecord(const SimWorld& world, size_t dir, SimTable table, size_t key) -> SimRecordPtr
        {
            SimRecordPtr record {GetRecord(world, table, key)};
            LayOver(record, world.Directories[dir]->Log, table, key);
            LayOver(record, world.Processes[dir]->Queue, table, key);
            return record;
        }

        static void LayOver(SimRecordPtr& record, const SimWrites& writes, SimTable table, size_t key)
        {
            for (const SimWrite& write : writes) {
                if (write.Change->Table == table && write.Change->Key == key) {
                    record = ApplyChange(record, *write.Change);
                }
            }
        }

        static auto GetRecord(const SimWorld& world, SimTable table, size_t key) -> const SimRecordPtr&
        {
            switch (table) {
            case SimTable::Network:
                return world.Network;
            case SimTable::Claims:
                return world.Claims[key];
            case SimTable::Roots:
                return world.Roots[key];
            }

            return world.Network;
        }

        static auto EditRecord(SimWorld& world, SimTable table, size_t key) -> SimRecordPtr& { return const_cast<SimRecordPtr&>(GetRecord(world, table, key)); }

        static auto FindNodeRun(const SimWorld& world, const string& node) -> nptr<const NodeRun>
        {
            if (!world.Network) {
                return nullptr;
            }

            auto it {world.Network->Network.Nodes.find(node)};
            return it != world.Network->Network.Nodes.end() ? nptr<const NodeRun> {&it->second} : nullptr;
        }

        static auto IsClaimCounted(const SimWorld& world, const NodeClaim& claim) -> bool
        {
            nptr<const NodeRun> entry {FindNodeRun(world, claim.Node)};
            return entry && claim.Run >= entry->ClaimsFrom;
        }

        static auto IsNewEnough(const SimWorld& world, const SimRecordPtr& root, size_t key) -> bool { return root ? root->Value >= world.LeftValues[key] : world.LeftValues[key] == 0 || world.IsDestroyed[key]; }

        static auto MakeFingerprint(int64_t build) -> string { return strex("f{}", build); }

        auto IsConditionBroken(const SimChange& change) const -> bool
        {
            switch (change.Table) {
            case SimTable::Network:
                return _rule == BrokenRule::NetworkWrittenWithoutCondition;
            case SimTable::Claims:
                return change.Type == NodeCallType::Delete ? _rule == BrokenRule::ReleaseWithoutCondition : _rule == BrokenRule::ClaimWithoutCondition;
            case SimTable::Roots:
                return false;
            }

            return false;
        }

        auto GetTokenFileName(string_view node) const -> string { return _rule == BrokenRule::OneTokenFileForAllNames ? string {} : string {node}; }

        auto GetTokens(const SimDirectory& directory, string_view node) const -> vector<string>
        {
            auto it {directory.TokenFiles.find(GetTokenFileName(node))};
            return it != directory.TokenFiles.end() ? it->second : vector<string> {};
        }

        auto HasToken(const SimDirectory& directory, string_view node, const string& token) const -> bool
        {
            auto it {directory.TokenFiles.find(GetTokenFileName(node))};
            return it != directory.TokenFiles.end() && std::ranges::find(it->second, token) != it->second.end();
        }

        // Only the first violation of a step counts
        void Fail(string_view rule, string_view text)
        {
            if (!_violation) {
                _violation = SimViolation {.Rule = string(rule), .Text = string(text)};
            }
        }

        SimConfig _config;
        BrokenRule _rule;
        vector<DataBaseKey> _keys {};
        optional<SimViolation> _violation {};
        array<bool, MAX_DIRECTORIES> _editedProcesses {}; // Copied for the present step already
        array<bool, MAX_DIRECTORIES> _editedDirectories {};
        bool _isResting {}; // Nobody looks at the texts of the states
        unordered_map<uint64_t, shared_ptr<SimProtocol>> _protocols {};
        unordered_map<uint64_t, shared_ptr<SimOperation>> _nextOperations {}; // By an operation and its answer
        unordered_map<uint64_t, uint64_t> _callsByOperation {};
        unordered_set<uint64_t> _knownRests {};
        SimText _scratchText {};
        vector<int64_t> _scratchNumbers {};
    };

    struct SimVisit
    {
        uint64_t Parent {};
        SimStep Step {};
    };

    struct SimResult
    {
        size_t States {};
        size_t Contents {}; // Of the storage and the files
        size_t Steps {}; // The longest shortest path, or the one to the violation
        optional<SimViolation> Violation {};
        string Path {};
    };

    // Goes through every order of events, breadth first, so the first violation has the shortest path
    auto SearchOrders(const SimConfig& config, BrokenRule rule, bool checks_rest) -> SimResult
    {
        SimNetwork network {config, rule};
        SimResult result {};
        unordered_map<uint64_t, SimVisit> visits {};
        unordered_set<uint64_t> contents {};
        vector<pair<uint64_t, SimWorld>> level {};
        vector<pair<uint64_t, SimWorld>> next_level {};
        vector<SimStep> steps {};

        SimWorld first_world {network.MakeFirstWorld()};
        uint64_t first_id {network.MakeStateId(first_world)};
        visits.emplace(first_id, SimVisit {});

        // Steps that lead to the last state, and what it looks like
        auto describe_path {[&](uint64_t last_id, optional<SimStep> last_step) -> string {
            vector<SimStep> path {};

            if (last_step) {
                path.emplace_back(*last_step);
            }

            for (uint64_t id {last_id}; id != first_id; id = visits.at(id).Parent) {
                path.emplace_back(visits.at(id).Step);
            }

            SimNetwork replay {config, rule};
            SimWorld world {replay.MakeFirstWorld()};
            string text {};

            for (auto it {path.rbegin()}; it != path.rend(); ++it) {
                text += strex("{}\n", replay.DescribeStep(world, *it)).str();
                replay.TakeStep(world, *it);
            }

            text += replay.DescribeWorld(world);
            return text;
        }};

        auto check_new_state {[&](SimWorld& world) {
            network.CheckWorld(world);

            if (!network.GetViolation() && contents.emplace(network.MakeContentId(world)).second && checks_rest) {
                network.CheckRest(world);
            }
        }};

        auto finish {[&]() -> SimResult {
            result.States = visits.size();
            result.Contents = contents.size();
            result.Violation = network.GetViolation();
            return result;
        }};

        check_new_state(first_world);

        if (network.GetViolation()) {
            result.Path = describe_path(first_id, std::nullopt);
            return finish();
        }

        level.emplace_back(first_id, first_world);

        while (!level.empty()) {
            for (auto& [id, world] : level) {
                network.CollectSteps(world, steps);

                for (SimStep step : steps) {
                    SimWorld next {world};
                    network.TakeStep(next, step);

                    uint64_t next_id {network.MakeStateId(next)};
                    bool is_new {!network.GetViolation() && visits.try_emplace(next_id, SimVisit {.Parent = id, .Step = step}).second};

                    if (is_new) {
                        check_new_state(next);
                    }

                    if (network.GetViolation()) {
                        result.Steps++;
                        result.Path = describe_path(id, step);
                        return finish();
                    }

                    if (is_new) {
                        next_level.emplace_back(next_id, std::move(next));
                    }
                }

                world = SimWorld {};
            }

            level.clear();
            level.swap(next_level);
            result.Steps += level.empty() ? 0 : 1;
        }

        return finish();
    }

    // Two nodes that are open at the beginning, and one part that both want
    auto MakePairConfig(string_view name, vector<vector<SimStart>> directories, SimBudget budget) -> SimConfig
    {
        return SimConfig {.Name = name, .Directories = std::move(directories), .AdmittedNodes = 2, .PartsCount = 1, .Budget = budget};
    }

    auto GetDefaultConfigs() -> vector<SimConfig>
    {
        vector<SimConfig> configs {};
        configs.emplace_back(SimConfig {.Name = "U0", .Directories = {{{"X", 10}}, {{"Y", 11}}}});
        configs.emplace_back(SimConfig {.Name = "U1", .Directories = {{{"X", 10}, {"X", 11}}, {{"Y", 11}}}, .Budget = {.LostAnswers = 1, .Deaths = 1}, .MayDie = {true, false, false}});
        configs.emplace_back(SimConfig {.Name = "S1", .Directories = {{{"X", 10}, {"X", 10}}, {{"Y", 11}}}, .Budget = {.Deaths = 1, .Crashes = 1}, .MayDie = {true, false, false}});
        configs.emplace_back(SimConfig {.Name = "M1", .Directories = {{{"X"}, {"X"}}, {{"X"}}}, .PartsCount = 1, .Budget = {.Deaths = 1}, .MayDie = {true, false, false}});
        configs.emplace_back(SimConfig {.Name = "R1", .Directories = {{{"X"}, {"Z"}, {"X"}}, {{"Y"}}}, .Budget = {.Deaths = 1}});
        configs.emplace_back(MakePairConfig("W1", {{{"X"}}, {{"Y"}}}, SimBudget {.Changes = 1, .LostAnswers = 1, .Crashes = 1}));
        configs.emplace_back(MakePairConfig("W3", {{{"X"}, {"X"}}, {{"Y"}}}, SimBudget {.Changes = 1, .Deaths = 1}));
        configs.emplace_back(MakePairConfig("W10", {{{"X"}}, {{"Y"}}}, SimBudget {.LostAnswers = 1, .Crashes = 1}));
        configs.back().PartsCount = 0;
        configs.back().RolesCount = 1;
        configs.emplace_back(MakePairConfig("V1", {{{"X", 10}, {"X", 11}}, {{"Y", 10}}}, SimBudget {.Changes = 1, .Deaths = 1}));
        configs.emplace_back(SimConfig {.Name = "V2", .Directories = {{{"X"}}, {{"Y"}}}, .AdmittedNodes = 2, .PartsCount = 2, .Budget = {.Changes = 1, .LostAnswers = 1}, .WantedKeys = {2, 1, 0}, .MayStop = false});
        configs.emplace_back(MakePairConfig("N1", {{{"X"}}, {{"Y"}}}, SimBudget {.LostAnswers = 1, .Creations = 1, .Destructions = 1}));
        configs.emplace_back(MakePairConfig("N2", {{{"X"}, {"X"}}, {{"Y"}}}, SimBudget {.Deaths = 1, .Creations = 1, .Destructions = 1}));
        configs.emplace_back(MakePairConfig("N3", {{{"X"}}, {{"Y"}}}, SimBudget {.Crashes = 1, .Creations = 1, .Destructions = 1}));
        configs.back().ClaimsNeedVisibleRoot = true;
        configs.emplace_back(SimConfig {.Name = "O1", .Directories = {{{"X"}}, {{"Y"}}}, .AdmittedNodes = 1, .PartsCount = 1, .Budget = {.Changes = 1, .Deaths = 1, .Removals = 1}, .MayDie = {true, false, false}});
        configs.emplace_back(SimConfig {.Name = "O4", .Directories = {{{"X"}}, {{"Y"}}}, .AdmittedNodes = 1, .PartsCount = 1, .Budget = {.Changes = 1, .LostAnswers = 1, .Deaths = 1, .Removals = 1}, .MayDie = {true, false, false}});
        return configs;
    }

    auto GetWideConfigs() -> vector<SimConfig>
    {
        vector<SimConfig> configs {};

        // Starts without parts
        configs.emplace_back(SimConfig {.Name = "U2", .Directories = {{{"X", 10}}, {{"Y", 11}}, {{"Z", 12}}}});
        configs.emplace_back(SimConfig {.Name = "U3", .Directories = {{{"X", 10}, {"X", 12}}, {{"Y", 11}}, {{"Z", 12}}}, .Budget = {.Deaths = 1}, .MayDie = {true, false, false}});
        configs.emplace_back(SimConfig {.Name = "U4", .Directories = {{{"X", 10}, {"X", 11}}, {{"Y", 11}}}, .Budget = {.LostAnswers = 2, .Deaths = 1}});
        configs.emplace_back(SimConfig {.Name = "U5", .Directories = {{{"X", 10}, {"X", 11}, {"X", 11}}, {{"Y", 11}, {"Y", 11}}}, .Budget = {.Deaths = 2}});
        configs.emplace_back(SimConfig {.Name = "S2", .Directories = {{{"X", 10}, {"X", 11}}, {{"Y", 11}}}, .Budget = {.LostAnswers = 1, .Crashes = 1}});
        configs.emplace_back(SimConfig {.Name = "S3", .Directories = {{{"X", 10}, {"X", 10}}, {{"Y", 11}, {"Y", 11}}}, .Budget = {.Deaths = 1, .Crashes = 1}});
        configs.emplace_back(SimConfig {.Name = "M2", .Directories = {{{"X"}, {"X"}}, {{"X"}, {"X"}}}, .Budget = {.LostAnswers = 1, .Deaths = 1}});
        configs.emplace_back(SimConfig {.Name = "M3", .Directories = {{{"X"}}, {{"X"}}, {{"X"}}}, .PartsCount = 1, .Budget = {.Deaths = 1}});
        configs.emplace_back(SimConfig {.Name = "R2", .Directories = {{{"X"}, {"Z"}, {"X"}}, {{"Y"}}}, .Budget = {.LostAnswers = 1, .Deaths = 1}});

        // One part or role that both nodes want
        configs.emplace_back(MakePairConfig("W2", {{{"X"}}, {{"Y"}}}, SimBudget {.Changes = 2, .LostAnswers = 1, .Crashes = 1}));
        configs.emplace_back(MakePairConfig("W4", {{{"X"}}, {{"Y"}}}, SimBudget {.Changes = 1, .LostAnswers = 2}));
        configs.emplace_back(MakePairConfig("W5", {{{"X"}, {"X"}}, {{"Y"}}}, SimBudget {.Changes = 1, .LostAnswers = 1, .Deaths = 1}));
        configs.emplace_back(MakePairConfig("W6", {{{"X"}, {"X"}}, {{"Y"}}}, SimBudget {.Changes = 1, .Deaths = 1, .Crashes = 1}));
        configs.emplace_back(MakePairConfig("W7", {{{"X"}, {"X"}, {"X"}}, {{"Y"}}}, SimBudget {.Changes = 1, .Deaths = 2}));
        configs.emplace_back(MakePairConfig("W8", {{{"X"}}, {{"Y"}}, {{"Z"}}}, SimBudget {.Changes = 1}));
        configs.back().AdmittedNodes = 3;
        configs.emplace_back(MakePairConfig("W9", {{{"X"}, {"X"}}, {{"Y"}}}, SimBudget {.LostAnswers = 1, .Deaths = 1}));
        configs.back().PartsCount = 0;
        configs.back().RolesCount = 1;
        configs.emplace_back(MakePairConfig("W11", {{{"X"}, {"X"}}, {{"Y"}}, {{"Z"}}}, SimBudget {.Changes = 1, .Deaths = 1}));
        configs.back().AdmittedNodes = 3;
        configs.back().MayDie = {true, false, false};
        configs.emplace_back(MakePairConfig("V3", {{{"X", 10}, {"X", 11}}, {{"Y", 10}}}, SimBudget {.Changes = 1, .LostAnswers = 1, .Deaths = 1}));
        configs.emplace_back(MakePairConfig("V4", {{{"X", 10}, {"X", 11}}, {{"Y", 10}, {"Y", 11}}}, SimBudget {.Changes = 1, .Deaths = 2}));

        // Two parts
        configs.emplace_back(SimConfig {.Name = "P1", .Directories = {{{"X"}}, {{"Y"}}}, .AdmittedNodes = 2, .PartsCount = 2, .Budget = {.Changes = 1, .LostAnswers = 1}, .MayStop = false});
        configs.emplace_back(SimConfig {.Name = "P2", .Directories = {{{"X"}}, {{"Y"}}}, .AdmittedNodes = 2, .PartsCount = 2, .Budget = {.Changes = 1, .Crashes = 1}, .WantedKeys = {2, 1, 0}, .MayStop = false});
        configs.emplace_back(SimConfig {.Name = "P3", .Directories = {{{"X"}}, {{"Y"}}}, .AdmittedNodes = 2, .PartsCount = 1, .RolesCount = 1, .Budget = {.Changes = 1, .LostAnswers = 1}, .WantedKeys = {2, 2, 0}, .MayStop = false});
        configs.emplace_back(SimConfig {.Name = "P4", .Directories = {{{"X"}, {"X"}}, {{"Y"}}}, .AdmittedNodes = 2, .PartsCount = 2, .Budget = {.Changes = 1, .Deaths = 1}, .MayDie = {true, false, false}, .WantedKeys = {2, 1, 0}, .MayStop = false});

        // New parts
        configs.emplace_back(MakePairConfig("N4", {{{"X"}}, {{"Y"}}}, SimBudget {.LostAnswers = 2, .Creations = 1, .Destructions = 1}));
        configs.emplace_back(MakePairConfig("N5", {{{"X"}, {"X"}}, {{"Y"}}}, SimBudget {.LostAnswers = 1, .Deaths = 1, .Creations = 1, .Destructions = 1}));
        configs.emplace_back(MakePairConfig("N6", {{{"X"}}, {{"Y"}}}, SimBudget {.LostAnswers = 1, .Crashes = 1, .Creations = 1, .Destructions = 1}));
        configs.back().ClaimsNeedVisibleRoot = true;
        configs.emplace_back(MakePairConfig("N7", {{{"X"}, {"X"}}, {{"Y"}}}, SimBudget {.Deaths = 1, .Crashes = 1, .Creations = 1, .Destructions = 1}));
        configs.back().ClaimsNeedVisibleRoot = true;

        // An operator removes the network record, a directory changes its node
        configs.emplace_back(SimConfig {.Name = "O2", .Directories = {{{"X"}, {"X"}}, {{"Y"}}}, .AdmittedNodes = 1, .PartsCount = 1, .Budget = {.Changes = 1, .LostAnswers = 1, .Deaths = 1, .Removals = 1}, .MayDie = {true, false, false}});
        configs.emplace_back(SimConfig {.Name = "O3", .Directories = {{{"X"}, {"X"}}, {{"Y"}}}, .AdmittedNodes = 1, .PartsCount = 1, .Budget = {.Changes = 1, .Deaths = 1, .Crashes = 1, .Removals = 1}, .MayDie = {true, false, false}});
        configs.emplace_back(MakePairConfig("R3", {{{"X"}, {"Z"}, {"X"}}, {{"Y"}}}, SimBudget {.Changes = 1, .LostAnswers = 1, .Deaths = 1}));

        return configs;
    }

    auto DescribeViolation(const SimResult& result) -> string
    {
        return result.Violation ? strex("{}: {}\n{}", result.Violation->Rule, result.Violation->Text, result.Path).str() : string {"No violation"};
    }

    void CheckConfig(const SimConfig& config)
    {
        nanotime start {nanotime::now()};
        SimResult result {SearchOrders(config, BrokenRule::None, true)};
        logging::write("{}: {} states, {} contents, {} steps, {}", config.Name, result.States, result.Contents, result.Steps, nanotime::now() - start);

        INFO(config.Name);
        INFO(DescribeViolation(result));
        CHECK_FALSE(result.Violation);
    }

    // A broken rule with the configuration that needs the fewest steps to show it, and the check that finds it
    struct SimMutation
    {
        BrokenRule Rule {};
        string_view Name {};
        string_view Config {};
        string_view CaughtBy {};
        int32_t MoreLostAnswers {};
        bool ChecksRest {}; // Without it another check comes first, or none
    };

    auto GetMutations() -> vector<SimMutation>
    {
        vector<SimMutation> mutations {};
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::NetworkWrittenWithoutCondition, .Name = "network record written without its condition", .Config = "U0", .CaughtBy = "I3"});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::RunsOfOtherBuildNotSeen, .Name = "open runs of another build are not seen", .Config = "U0", .CaughtBy = "I4"});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::LostAnswerTakenForApplied, .Name = "lost answer taken for applied", .Config = "U1", .CaughtBy = "I3"});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::TokensSavedAfterRecord, .Name = "tokens saved after the record", .Config = "U1", .CaughtBy = "I8"});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::TokenFileReplaced, .Name = "token file replaced instead of extended", .Config = "U1", .CaughtBy = "I8"});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::OneTokenFileForAllNames, .Name = "one token file for all names", .Config = "R1", .CaughtBy = "I8"});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::TokensSavedOnlyWithNewNumber, .Name = "tokens saved only together with a new number", .Config = "V1", .CaughtBy = "I8"});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::OldWritesNotWaitedFor, .Name = "old writes not waited for", .Config = "W3", .CaughtBy = "I6"});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::UnknownTokenAccepted, .Name = "unknown token accepted", .Config = "M1", .CaughtBy = "I3"});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::ClaimWithoutCondition, .Name = "claim without its condition", .Config = "W1", .CaughtBy = "I2"});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::ReleaseWithoutCondition, .Name = "release without its condition", .Config = "W1", .CaughtBy = "I2"});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::ReleaseDoesNotWaitForQueue, .Name = "release does not wait for the queue", .Config = "W1", .CaughtBy = "I7"});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::CloseDoesNotWaitForQueue, .Name = "close does not wait for the queue", .Config = "W1", .CaughtBy = "I7"});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::ReleaseIsQueued, .Name = "release is a queued change", .Config = "W1", .CaughtBy = "I6", .ChecksRest = true});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::UnsureKeyTakenBack, .Name = "unsure key taken back without a request", .Config = "W1", .CaughtBy = "I2"});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::ReconnectionConfirmsNothing, .Name = "reconnection does not confirm the earlier writes", .Config = "W1", .CaughtBy = "I2"});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::OldClaimsDroppedAtAdmission, .Name = "old claims dropped at the admission", .Config = "W3", .CaughtBy = "I10", .MoreLostAnswers = 1});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::OlderClaimTakenForCurrent, .Name = "own claim of an older run taken for the current one", .Config = "W3", .CaughtBy = "I2"});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::RootQueuedBeforeClaim, .Name = "root record queued before the claim", .Config = "N1", .CaughtBy = "I10"});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::ClaimWithoutLook, .Name = "claim without the look for the root record", .Config = "N1", .CaughtBy = "I10"});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::LookBeforeRead, .Name = "look for the root record before the read of the claim", .Config = "N3", .CaughtBy = "I10"});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::RunClosedInSpiteOfLog, .Name = "run closed in spite of a recovery log", .Config = "V1", .CaughtBy = "I9", .MoreLostAnswers = 1});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::EndedRunLeftOpen, .Name = "refused start leaves the own ended run open", .Config = "V1", .CaughtBy = "I11", .ChecksRest = true});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::NumberKeptAfterLostRace, .Name = "number kept after a lost race", .Config = "U1", .CaughtBy = "I5"});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::VersionWithoutCounter, .Name = "version without the counter", .Config = "S1", .CaughtBy = "I4"});
        mutations.emplace_back(SimMutation {.Rule = BrokenRule::NetworkRemovedDuringOldWrites, .Name = "network record removed during old writes", .Config = "O1", .CaughtBy = "I10"});
        return mutations;
    }
}

TEST_CASE("NodeProtocolOrdersOfEvents")
{
    for (const SimConfig& config : GetDefaultConfigs()) {
        CheckConfig(config);
    }
}

TEST_CASE("NodeProtocolOrdersOfEventsWide", "[.]")
{
    for (const SimConfig& config : GetWideConfigs()) {
        CheckConfig(config);
    }
}

TEST_CASE("NodeProtocolBrokenRulesAreFound")
{
    vector<SimConfig> configs {GetDefaultConfigs()};

    for (const SimMutation& mutation : GetMutations()) {
        SimConfig config {*std::ranges::find(configs, mutation.Config, &SimConfig::Name)};
        config.Budget.LostAnswers += mutation.MoreLostAnswers;

        SimResult result {SearchOrders(config, mutation.Rule, mutation.ChecksRest)};

        INFO(mutation.Name);
        INFO(DescribeViolation(result));
        CHECK((result.Violation && result.Violation->Rule == mutation.CaughtBy));
    }
}

FO_END_NAMESPACE
