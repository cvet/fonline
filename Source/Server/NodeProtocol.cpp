// FOnline Engine
// SPDX-License-Identifier: MIT

#include "NodeProtocol.h"

FO_BEGIN_NAMESPACE

static constexpr size_t MAX_NODE_NAME_LENGTH {64};

static constexpr string_view FORMAT_FIELD {"Format"};
static constexpr string_view ID_FIELD {"Id"};
static constexpr string_view VERSION_FIELD {"Version"};
static constexpr string_view BUILD_FIELD {"Build"};
static constexpr string_view FINGERPRINT_FIELD {"Fingerprint"};

// Each field of a node has the node name and the separator before it
static constexpr string_view NODE_FIELD_SEPARATOR {"/"};
static constexpr string_view STATE_FIELD {"State"};
static constexpr string_view RUN_FIELD {"Run"};
static constexpr string_view CLAIMS_FROM_FIELD {"ClaimsFrom"};
static constexpr string_view TOKEN_FIELD {"Token"};
static constexpr string_view OPEN_STATE {"Open"};
static constexpr string_view CLOSED_STATE {"Closed"};

static constexpr string_view CLAIM_NODE_FIELD {"Node"};
static constexpr string_view CLAIM_RUN_FIELD {"Run"};

static auto DecideStart(const optional<NetworkRecord>& network, bool broken_record, string_view node, const NodeStartRequest& request) -> NodeStartResult;
static auto IsValidKey(const DataBaseKey& key) -> bool;
static auto MakeClaimRecord(string_view node, int64_t run) -> AnyData::Document;
static auto MakeNodeField(string_view node, string_view field) -> string;
static auto ParseNodeRun(const AnyData::Document& doc, string_view node) -> optional<NodeRun>;
static auto GetNumberField(const AnyData::Document& doc, string_view field) -> optional<int64_t>;
static auto GetTextField(const AnyData::Document& doc, string_view field) -> optional<string>;
static auto DescribeNetwork(const optional<NetworkRecord>& network) -> string;
static auto DescribeClaim(const optional<NodeClaim>& claim) -> string;
static auto DescribeKey(const DataBaseKey& key) -> string;
static auto DescribeTexts(const vector<string>& texts) -> string;
static auto DescribeText(string_view text) -> string;

NodeOperation::NodeOperation(Kind kind, string_view node, int64_t run, string_view token) :
    _kind {kind},
    _node {node},
    _run {run},
    _token {token}
{
}

auto NodeOperation::IsFinished() const noexcept -> bool
{
    return _step == Step::Finished;
}

auto NodeOperation::GetCall() const -> NodeCall
{
    FO_VERIFY_AND_THROW(_step != Step::Finished, "Finished network operation has no call", GetKindName(_kind), _node);

    NodeCall call {};

    switch (_step) {
    case Step::WaitOldWrites:
        call.Type = NodeCallType::WaitOldWrites;
        break;
    case Step::ReadNetwork:
    case Step::ReadOwner:
    case Step::CheckRun:
        call.Type = NodeCallType::Read;
        break;
    case Step::TakeNumber:
        call.Type = NodeCallType::TakeNumber;
        call.MinNumber = GetNetworkVersion();
        break;
    case Step::SaveTokens:
        call.Type = NodeCallType::SaveTokens;
        call.Tokens = _request.KnownTokens;
        call.Tokens.emplace_back(_token);
        break;
    case Step::WriteNetwork:
    case Step::CloseEndedRun:
        call.Type = _network ? NodeCallType::Update : NodeCallType::Insert;
        call.Doc = MakeNetworkFields();

        if (_network) {
            call.Expected.Emplace(string(VERSION_FIELD), _network->Version);
        }
        // The close ends the claims, so everything that this node has changed has to be there before it
        if (_kind == Kind::Close) {
            call.Order = DataBaseChangeOrder::AfterQueue;
        }

        break;
    case Step::ReadClaim:
        call.Type = NodeCallType::Read;
        call.Owned = _key;
        break;
    case Step::LookForRoot:
        call.Type = NodeCallType::LookForRoot;
        call.Owned = _key;
        break;
    case Step::WriteClaim:
        call.Type = _claim ? NodeCallType::Update : NodeCallType::Insert;
        call.Owned = _key;
        call.Doc = MakeClaimRecord(_node, _run);

        if (_claim) {
            call.Expected = MakeClaimRecord(_claim->Node, _claim->Run);
        }

        break;
    case Step::DeleteClaim:
        call.Type = NodeCallType::Delete;
        call.Owned = _key;
        call.Expected = MakeClaimRecord(_node, _run);
        call.Order = DataBaseChangeOrder::AfterQueue;
        break;
    case Step::ClearTokens:
        call.Type = NodeCallType::SaveTokens;
        break;
    case Step::Finished:
        break;
    }

    return call;
}

auto NodeOperation::Describe() const -> string
{
    string text {strex("{} of node {}, run {}, token {}, step {}, calls {}", GetKindName(_kind), DescribeText(_node), _run, DescribeText(_token), GetStepName(_step), _hasCalls).str()};

    if (_kind == Kind::Start) {
        text += strex(", build {}, fingerprint {}, known tokens {}, recovery log {}, tokens saved {}", _request.Build, DescribeText(_request.Fingerprint), DescribeTexts(_request.KnownTokens), _request.HasRecoveryLog, _tokensSaved).str();
        text += strex(", status {}, new run {}, continued {}, earlier run {}, closed {}", static_cast<int32_t>(_startResult.Status), _startResult.Run, _startResult.Continued, _startResult.EarlierRun, _startResult.EarlierRunClosed).str();
        text += strex(", network id {}, network build {}, network fingerprint {}, open nodes {}", DescribeText(_startResult.NetworkId), _startResult.NetworkBuild, DescribeText(_startResult.NetworkFingerprint), DescribeTexts(_startResult.OpenNodes)).str();
    }

    if (_kind == Kind::Claim || _kind == Kind::Release) {
        text += strex(", key {}, claim {}", DescribeKey(_key), DescribeClaim(_claim)).str();
        text += strex(", status {}, owner {}, writer number {}", static_cast<int32_t>(_claimResult.Status), DescribeText(_claimResult.Owner), _claimResult.WriterNumber).str();
    }

    text += strex(", number {}, network {}, run lost {}, done {}", _number, DescribeNetwork(_network), _runLost, _done).str();
    return text;
}

void NodeOperation::SetAnswer(const NodeAnswer& answer)
{
    FO_VERIFY_AND_THROW(_step != Step::Finished, "Finished network operation takes no answer", GetKindName(_kind), _node);

    switch (_step) {
    case Step::WaitOldWrites:
        _step = Step::ReadNetwork;
        break;
    case Step::ReadNetwork:
    case Step::ReadOwner:
    case Step::CheckRun:
        TakeNetworkRecord(answer.Doc);
        break;
    case Step::TakeNumber:
        FO_VERIFY_AND_THROW(answer.Number > GetNetworkVersion(), "Network number is not above the version of the network record", answer.Number, GetNetworkVersion());
        _number = answer.Number;
        WriteNetworkNext();
        break;
    case Step::SaveTokens:
        _tokensSaved = true;
        WriteNetworkNext();
        break;
    case Step::WriteNetwork:
    case Step::CloseEndedRun:
        if (answer.Applied) {
            FinishNetworkWrite();
        }
        else {
            _step = Step::ReadNetwork;
        }

        break;
    case Step::ReadClaim:
        TakeClaimRecord(answer.Doc);
        break;
    case Step::LookForRoot:
        if (answer.Applied) {
            _step = Step::WriteClaim;
        }
        else {
            FinishClaim(NodeClaimStatus::NotFound);
        }

        break;
    case Step::WriteClaim:
        if (answer.Applied) {
            _claim = NodeClaim {.Node = _node, .Run = _run};
            _step = Step::CheckRun;
        }
        else {
            _step = Step::ReadClaim;
        }

        break;
    case Step::DeleteClaim:
        // Without a match the claim was deleted before, and the record belongs to somebody else
        _step = Step::Finished;
        break;
    case Step::ClearTokens:
        _step = Step::Finished;
        break;
    case Step::Finished:
        break;
    }
}

auto NodeOperation::GetKindName(Kind kind) noexcept -> string_view
{
    switch (kind) {
    case Kind::Start:
        return "Start";
    case Kind::Claim:
        return "Claim";
    case Kind::Release:
        return "Release";
    case Kind::DropOldClaims:
        return "DropOldClaims";
    case Kind::Close:
        return "Close";
    }

    return "?";
}

auto NodeOperation::GetStepName(Step step) noexcept -> string_view
{
    switch (step) {
    case Step::WaitOldWrites:
        return "WaitOldWrites";
    case Step::ReadNetwork:
        return "ReadNetwork";
    case Step::TakeNumber:
        return "TakeNumber";
    case Step::SaveTokens:
        return "SaveTokens";
    case Step::WriteNetwork:
        return "WriteNetwork";
    case Step::CloseEndedRun:
        return "CloseEndedRun";
    case Step::ReadClaim:
        return "ReadClaim";
    case Step::LookForRoot:
        return "LookForRoot";
    case Step::ReadOwner:
        return "ReadOwner";
    case Step::WriteClaim:
        return "WriteClaim";
    case Step::CheckRun:
        return "CheckRun";
    case Step::DeleteClaim:
        return "DeleteClaim";
    case Step::ClearTokens:
        return "ClearTokens";
    case Step::Finished:
        return "Finished";
    }

    return "?";
}

auto NodeOperation::GetNetworkVersion() const noexcept -> int64_t
{
    return _network ? _network->Version : 0;
}

auto NodeOperation::IsOwnRunOpen() const -> bool
{
    if (!_network) {
        return false;
    }

    auto it {_network->Nodes.find(_node)};

    return it != _network->Nodes.end() && it->second.State == NodeRunState::Open && it->second.Token == _token;
}

auto NodeOperation::MakeNetworkFields() const -> AnyData::Document
{
    AnyData::Document doc {};
    doc.Emplace(string(VERSION_FIELD), _number);

    if (!_network) {
        doc.Emplace(string(FORMAT_FIELD), NETWORK_FORMAT);
        doc.Emplace(string(ID_FIELD), _startResult.NetworkId);
    }

    if (_kind == Kind::Start && _step == Step::WriteNetwork) {
        if (!_network || _network->Build != _request.Build) {
            doc.Emplace(string(BUILD_FIELD), _request.Build);
        }
        if (!_network || _network->Fingerprint != _request.Fingerprint) {
            doc.Emplace(string(FINGERPRINT_FIELD), _request.Fingerprint);
        }

        doc.Emplace(MakeNodeField(_node, STATE_FIELD), string(OPEN_STATE));
        doc.Emplace(MakeNodeField(_node, RUN_FIELD), _number);
        doc.Emplace(MakeNodeField(_node, TOKEN_FIELD), _token);

        // A continued run keeps the claims from before the crash until they are dropped
        if (!_startResult.Continued) {
            doc.Emplace(MakeNodeField(_node, CLAIMS_FROM_FIELD), _number);
        }
    }
    else if (_kind == Kind::DropOldClaims) {
        doc.Emplace(MakeNodeField(_node, CLAIMS_FROM_FIELD), _run);
    }
    else {
        doc.Emplace(MakeNodeField(_node, STATE_FIELD), string(CLOSED_STATE));
        doc.Emplace(MakeNodeField(_node, CLAIMS_FROM_FIELD), _number);
    }

    return doc;
}

void NodeOperation::TakeNetworkRecord(const AnyData::Document& doc)
{
    _network = ParseNetworkRecord(doc);

    bool broken_record {!_network && !doc.Empty()};

    if (_kind == Kind::Start) {
        _startResult = DecideStart(_network, broken_record, _node, _request);

        // A run of this node that is over and has nothing left in a log must not keep the nodes of the new build waiting
        bool close_ended_run {_startResult.Status == NodeStartStatus::OtherBuild && _startResult.EarlierRun != 0 && !_request.HasRecoveryLog};

        if (_startResult.Status == NodeStartStatus::Admitted || close_ended_run) {
            WriteNetworkNext();
        }
        else {
            _step = Step::Finished;
        }
    }
    else if (_kind == Kind::Claim) {
        if (broken_record) {
            FinishClaim(NodeClaimStatus::BrokenRecord);
        }
        else if (_step == Step::CheckRun && IsOwnRunOpen()) {
            _claimResult.WriterNumber = _network->Version;
            FinishClaim(NodeClaimStatus::Owned);
        }
        else if (_step == Step::CheckRun) {
            FinishClaim(NodeClaimStatus::RunLost);
        }
        else if (_network && IsClaimValid(*_network, *_claim)) {
            _claimResult.Owner = _claim->Node;
            FinishClaim(NodeClaimStatus::OtherOwner);
        }
        else {
            // Only the read after an applied claim tells for sure whether the own run is over
            _step = Step::WriteClaim;
        }
    }
    else if (IsOwnRunOpen()) {
        WriteNetworkNext();
    }
    else {
        _runLost = !broken_record;
        _step = Step::Finished;
    }
}

void NodeOperation::TakeClaimRecord(const AnyData::Document& doc)
{
    _claim = ParseNodeClaim(doc);

    if (doc.Empty()) {
        bool is_part {std::holds_alternative<ident_t>(_key)};
        _step = is_part ? Step::LookForRoot : Step::WriteClaim;
    }
    else if (!_claim) {
        FinishClaim(NodeClaimStatus::BrokenRecord);
    }
    else if (_claim->Node != _node) {
        _step = Step::ReadOwner;
    }
    else if (_claim->Run > _run) {
        FinishClaim(NodeClaimStatus::RunLost);
    }
    else {
        // The record of this run comes from an operation that was dropped
        _step = _claim->Run == _run ? Step::CheckRun : Step::WriteClaim;
    }
}

void NodeOperation::WriteNetworkNext()
{
    if (_number <= GetNetworkVersion()) {
        _step = Step::TakeNumber;
    }
    else if (_kind == Kind::Start && _startResult.Status != NodeStartStatus::Admitted) {
        _step = Step::CloseEndedRun;
    }
    else if (_kind == Kind::Start && !_tokensSaved) {
        _step = Step::SaveTokens;
    }
    else {
        _step = Step::WriteNetwork;
    }
}

void NodeOperation::FinishNetworkWrite()
{
    if (_kind == Kind::Start && _step == Step::WriteNetwork) {
        _startResult.Run = _number;
    }
    else if (_kind == Kind::Start) {
        _startResult.EarlierRunClosed = true;
    }

    _done = true;
    _step = _kind == Kind::Close ? Step::ClearTokens : Step::Finished;
}

void NodeOperation::FinishClaim(NodeClaimStatus status)
{
    _claimResult.Status = status;
    _runLost = status == NodeClaimStatus::RunLost;
    _step = Step::Finished;
}

NodeProtocol::NodeProtocol(string_view node_name) :
    _node {node_name},
    _phase {node_name.empty() ? Phase::Running : Phase::NotStarted}
{
}

auto NodeProtocol::IsNetwork() const noexcept -> bool
{
    return !_node.empty();
}

auto NodeProtocol::IsRunLost() const noexcept -> bool
{
    return _phase == Phase::Lost;
}

auto NodeProtocol::GetRun() const noexcept -> int64_t
{
    return _run;
}

auto NodeProtocol::IsHeld(const DataBaseKey& key) const -> bool
{
    auto it {_keys.find(key)};

    return it != _keys.end() && it->second.State == KeyState::Held;
}

auto NodeProtocol::IsInProgress(const DataBaseKey& key) const -> bool
{
    auto it {_keys.find(key)};

    return it != _keys.end() && (it->second.State == KeyState::Claiming || it->second.State == KeyState::Releasing);
}

auto NodeProtocol::GetKeyStats() const -> NodeKeyStats
{
    NodeKeyStats stats {};

    for (const auto& [key, info] : _keys) {
        if (info.State == KeyState::Unused || info.State == KeyState::Unsure || info.State == KeyState::Releasing) {
            stats.WaitingReleases++;
        }
        else if (info.State == KeyState::Held && std::holds_alternative<string>(key)) {
            stats.HeldRoles.emplace_back(std::get<string>(key));
        }
        else if (info.State == KeyState::Held) {
            stats.HeldParts++;
        }
    }

    std::ranges::sort(stats.HeldRoles);
    return stats;
}

auto NodeProtocol::GetKeysToRelease() const -> vector<DataBaseKey>
{
    vector<pair<int64_t, DataBaseKey>> ordered_keys {};

    for (const auto& [key, info] : _keys) {
        if (info.State == KeyState::Unused || info.State == KeyState::Unsure) {
            ordered_keys.emplace_back(info.ReleaseOrder, key);
        }
    }

    std::ranges::sort(ordered_keys, std::less<>(), [](const auto& ordered_key) { return ordered_key.first; });

    vector<DataBaseKey> keys {};
    keys.reserve(ordered_keys.size());

    for (auto& ordered_key : ordered_keys) {
        keys.emplace_back(std::move(ordered_key.second));
    }

    return keys;
}

auto NodeProtocol::Describe() const -> string
{
    string text {strex("Node {}, phase {}, run {}, token {}, old claims {}", DescribeText(_node), GetPhaseName(_phase), _run, DescribeText(_token), _hasOldClaims).str()};
    vector<DataBaseKey> keys {};
    keys.reserve(_keys.size());

    for (const auto& key : _keys | std::views::keys) {
        keys.emplace_back(key);
    }

    std::ranges::sort(keys, std::less<>());

    for (const auto& key : keys) {
        text += strex(", {} {}", DescribeKey(key), GetKeyStateName(_keys.at(key).State)).str();
    }

    // The numbers of the releases grow for ever, and only their order counts
    vector<DataBaseKey> keys_to_release {GetKeysToRelease()};

    if (!keys_to_release.empty()) {
        text += ", to release";
    }

    for (const auto& key : keys_to_release) {
        text += strex(" {}", DescribeKey(key)).str();
    }

    return text;
}

auto NodeProtocol::BeginStart(NodeStartRequest request) const -> NodeOperation
{
    if (!IsNetwork()) {
        NodeOperation operation {MakeOperation(NodeOperation::Kind::Start)};
        operation._startResult.Status = NodeStartStatus::Admitted;
        return operation;
    }

    FO_VERIFY_AND_THROW(_phase == Phase::NotStarted, "Node has opened its run before", _node, _run);
    FO_VERIFY_AND_THROW(IsValidNodeName(_node), "Node name is too long or has characters that are not allowed", _node, MAX_NODE_NAME_LENGTH);
    FO_VERIFY_AND_THROW(!request.Token.empty(), "Start of a node needs a token", _node);

    NodeOperation operation {NodeOperation::Kind::Start, _node, 0, request.Token};
    operation._step = request.KnownTokens.empty() ? NodeOperation::Step::ReadNetwork : NodeOperation::Step::WaitOldWrites;
    operation._hasCalls = true;
    operation._request = std::move(request);
    return operation;
}

auto NodeProtocol::FinishStart(const NodeOperation& operation) -> NodeStartResult
{
    CheckOperation(operation, NodeOperation::Kind::Start);

    if (!operation.IsFinished()) {
        return NodeStartResult {.Status = NodeStartStatus::Failed};
    }

    if (operation._hasCalls && operation._startResult.Status == NodeStartStatus::Admitted) {
        FO_VERIFY_AND_THROW(_phase == Phase::NotStarted, "Node has opened its run before", _node, _run);
        _phase = Phase::Running;
        _run = operation._startResult.Run;
        _token = operation._token;
        _hasOldClaims = operation._startResult.Continued;
    }

    return operation._startResult;
}

auto NodeProtocol::BeginDropOldClaims() const -> NodeOperation
{
    NodeOperation operation {MakeOperation(NodeOperation::Kind::DropOldClaims)};

    if (_phase == Phase::Running && _hasOldClaims) {
        operation._step = NodeOperation::Step::ReadNetwork;
        operation._hasCalls = true;
    }

    return operation;
}

auto NodeProtocol::FinishDropOldClaims(const NodeOperation& operation) -> bool
{
    CheckOperation(operation, NodeOperation::Kind::DropOldClaims);

    if (_phase == Phase::Running && operation._runLost) {
        EndRun(Phase::Lost);
    }
    if (_phase == Phase::Running && operation._done) {
        _hasOldClaims = false;
    }

    return !_hasOldClaims;
}

auto NodeProtocol::BeginClaim(const DataBaseKey& key) -> NodeOperation
{
    FO_VERIFY_AND_THROW(IsValidKey(key), "Claimed part or role has a key that no database takes", _node, key);

    NodeOperation operation {MakeOperation(NodeOperation::Kind::Claim)};
    operation._key = key;

    if (_phase != Phase::Running) {
        operation._claimResult.Status = NodeClaimStatus::NoRun;
        return operation;
    }

    auto it {_keys.find(key)};

    if (it != _keys.end() && it->second.State == KeyState::Held) {
        operation._claimResult.Status = NodeClaimStatus::AlreadyHeld;
    }
    else if (it != _keys.end() && (it->second.State == KeyState::Claiming || it->second.State == KeyState::Releasing)) {
        operation._claimResult.Status = NodeClaimStatus::Busy;
    }
    else if (!IsNetwork() || (it != _keys.end() && it->second.State == KeyState::Unused)) {
        // The storage still has the claim of this run
        _keys[key] = KeyInfo {.State = KeyState::Held};
        operation._claimResult.Status = NodeClaimStatus::Owned;
    }
    else {
        _keys[key] = KeyInfo {.State = KeyState::Claiming};
        operation._step = NodeOperation::Step::ReadClaim;
        operation._hasCalls = true;
    }

    return operation;
}

auto NodeProtocol::FinishClaim(const NodeOperation& operation) -> NodeClaimResult
{
    CheckOperation(operation, NodeOperation::Kind::Claim);

    if (!operation._hasCalls) {
        return operation._claimResult;
    }

    if (_phase == Phase::Running && operation._runLost) {
        EndRun(Phase::Lost);
    }

    if (_phase != Phase::Running) {
        return NodeClaimResult {.Status = _phase == Phase::Lost ? NodeClaimStatus::RunLost : NodeClaimStatus::NoRun};
    }

    KeyInfo& info {FindKeyInProgress(operation._key, KeyState::Claiming)};

    if (!operation.IsFinished()) {
        PutToRelease(info, KeyState::Unsure);
        return NodeClaimResult {.Status = NodeClaimStatus::Failed};
    }

    bool is_recorded {operation._claim && operation._claim->Node == _node && operation._claim->Run == _run};

    if (operation._claimResult.Status == NodeClaimStatus::Owned) {
        info.State = KeyState::Held;
    }
    else if (is_recorded) {
        PutToRelease(info, KeyState::Unsure);
    }
    else {
        _keys.erase(operation._key);
    }

    return operation._claimResult;
}

auto NodeProtocol::RegisterPart(ident_t id) -> optional<AnyData::Document>
{
    FO_VERIFY_AND_THROW(_phase == Phase::Running, "New part needs an open run", _node, id);
    FO_VERIFY_AND_THROW(id, "New part has no id", _node);

    auto it {_keys.find(DataBaseKey {id})};

    if (it != _keys.end()) {
        FO_VERIFY_AND_THROW(it->second.State == KeyState::Held || it->second.State == KeyState::Unused, "New part has the id of a part that is claimed or released", _node, id, GetKeyStateName(it->second.State));

        // The storage still has the claim of this run
        it->second = KeyInfo {.State = KeyState::Held};
        return std::nullopt;
    }

    _keys.emplace(DataBaseKey {id}, KeyInfo {.State = KeyState::Held});

    if (!IsNetwork()) {
        return std::nullopt;
    }

    return MakeClaimRecord(_node, _run);
}

void NodeProtocol::DropNewPart(ident_t id)
{
    GiveBack(DataBaseKey {id}, KeyState::Unsure);
}

void NodeProtocol::Release(const DataBaseKey& key)
{
    GiveBack(key, KeyState::Unused);
}

auto NodeProtocol::BeginRelease(const DataBaseKey& key) -> NodeOperation
{
    NodeOperation operation {MakeOperation(NodeOperation::Kind::Release)};
    operation._key = key;

    auto it {_keys.find(key)};

    // The key may be in use again since the caller has seen it among the keys to release
    if (it == _keys.end() || it->second.State == KeyState::Held || it->second.State == KeyState::Claiming) {
        return operation;
    }

    FO_VERIFY_AND_THROW(it->second.State != KeyState::Releasing, "Part or role is already being released", _node, key);

    it->second = KeyInfo {.State = KeyState::Releasing};
    operation._step = NodeOperation::Step::DeleteClaim;
    operation._hasCalls = true;
    return operation;
}

void NodeProtocol::FinishRelease(const NodeOperation& operation)
{
    CheckOperation(operation, NodeOperation::Kind::Release);

    if (!operation._hasCalls || _phase != Phase::Running) {
        return;
    }

    KeyInfo& info {FindKeyInProgress(operation._key, KeyState::Releasing)};

    if (operation.IsFinished()) {
        _keys.erase(operation._key);
    }
    else {
        PutToRelease(info, KeyState::Unsure);
    }
}

auto NodeProtocol::BeginClose() -> NodeOperation
{
    FO_VERIFY_AND_THROW(_phase != Phase::Closing && _phase != Phase::Closed, "Run of the node is closed only once", _node, _run);

    NodeOperation operation {MakeOperation(NodeOperation::Kind::Close)};

    if (_phase == Phase::Running) {
        EndRun(Phase::Closing);

        if (IsNetwork()) {
            operation._step = NodeOperation::Step::ReadNetwork;
            operation._hasCalls = true;
        }
        else {
            operation._done = true;
        }
    }

    return operation;
}

auto NodeProtocol::FinishClose(const NodeOperation& operation) -> bool
{
    CheckOperation(operation, NodeOperation::Kind::Close);

    if (operation._runLost) {
        EndRun(Phase::Lost);
    }
    else if (operation._done) {
        EndRun(Phase::Closed);
    }

    return operation._done;
}

auto NodeProtocol::GetPhaseName(Phase phase) noexcept -> string_view
{
    switch (phase) {
    case Phase::NotStarted:
        return "NotStarted";
    case Phase::Running:
        return "Running";
    case Phase::Closing:
        return "Closing";
    case Phase::Closed:
        return "Closed";
    case Phase::Lost:
        return "Lost";
    }

    return "?";
}

auto NodeProtocol::GetKeyStateName(KeyState state) noexcept -> string_view
{
    switch (state) {
    case KeyState::Claiming:
        return "Claiming";
    case KeyState::Held:
        return "Held";
    case KeyState::Unused:
        return "Unused";
    case KeyState::Unsure:
        return "Unsure";
    case KeyState::Releasing:
        return "Releasing";
    }

    return "?";
}

auto NodeProtocol::MakeOperation(NodeOperation::Kind kind) const -> NodeOperation
{
    return NodeOperation {kind, _node, _run, _token};
}

void NodeProtocol::CheckOperation(const NodeOperation& operation, NodeOperation::Kind kind) const
{
    FO_VERIFY_AND_THROW(operation._kind == kind, "Network operation ends with the call of another kind", NodeOperation::GetKindName(operation._kind), NodeOperation::GetKindName(kind));
    FO_VERIFY_AND_THROW(operation._node == _node, "Network operation belongs to another node", operation._node, _node);
    FO_VERIFY_AND_THROW(kind == NodeOperation::Kind::Start || operation._run == _run, "Network operation belongs to another run", operation._run, _run);
}

auto NodeProtocol::FindKeyInProgress(const DataBaseKey& key, KeyState state) -> KeyInfo&
{
    auto it {_keys.find(key)};

    FO_VERIFY_AND_THROW(it != _keys.end() && it->second.State == state, "Network operation has ended before", _node, key, GetKeyStateName(state));
    return it->second;
}

void NodeProtocol::GiveBack(const DataBaseKey& key, KeyState state)
{
    if (_phase != Phase::Running) {
        return;
    }

    auto it {_keys.find(key)};

    FO_VERIFY_AND_THROW(it != _keys.end(), "Part or role to give back is not held", _node, key);
    FO_VERIFY_AND_THROW(it->second.State == KeyState::Held, "Part or role to give back is not held", _node, key, GetKeyStateName(it->second.State));

    if (IsNetwork()) {
        PutToRelease(it->second, state);
    }
    else {
        _keys.erase(it);
    }
}

void NodeProtocol::PutToRelease(KeyInfo& info, KeyState state)
{
    info = KeyInfo {.State = state, .ReleaseOrder = ++_lastReleaseOrder};
}

void NodeProtocol::EndRun(Phase phase)
{
    _phase = phase;
    _keys.clear();
}

auto IsValidNodeName(string_view name) noexcept -> bool
{
    if (name.empty() || name.length() > MAX_NODE_NAME_LENGTH) {
        return false;
    }

    return std::ranges::all_of(name, [](char ch) noexcept -> bool { return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_'; });
}

auto ParseNetworkRecord(const AnyData::Document& doc) -> optional<NetworkRecord>
{
    optional<int64_t> format {GetNumberField(doc, FORMAT_FIELD)};
    optional<string> id {GetTextField(doc, ID_FIELD)};
    optional<int64_t> version {GetNumberField(doc, VERSION_FIELD)};
    optional<int64_t> build {GetNumberField(doc, BUILD_FIELD)};
    optional<string> fingerprint {GetTextField(doc, FINGERPRINT_FIELD)};

    if (!format || !id || !version || !build || !fingerprint || *format != NETWORK_FORMAT || id->empty() || *version <= 0) {
        return std::nullopt;
    }

    NetworkRecord network {.Id = std::move(*id), .Version = *version, .Build = *build, .Fingerprint = std::move(*fingerprint)};

    for (const auto& field : doc | std::views::keys) {
        size_t name_length {field.find(NODE_FIELD_SEPARATOR)};

        if (name_length == string::npos) {
            continue;
        }

        string_view node {string_view {field}.substr(0, name_length)};
        string_view node_field {string_view {field}.substr(name_length + NODE_FIELD_SEPARATOR.length())};
        bool is_known {node_field == STATE_FIELD || node_field == RUN_FIELD || node_field == CLAIMS_FROM_FIELD || node_field == TOKEN_FIELD};

        // The fields of a later stage mean nothing here, and they survive every change of this record
        if (!is_known || network.Nodes.contains(string(node))) {
            continue;
        }

        optional<NodeRun> run {ParseNodeRun(doc, node)};

        if (!run || !IsValidNodeName(node) || run->Run > network.Version || run->ClaimsFrom > network.Version) {
            return std::nullopt;
        }

        network.Nodes.emplace(string(node), std::move(*run));
    }

    return network;
}

auto ParseNodeClaim(const AnyData::Document& doc) -> optional<NodeClaim>
{
    optional<string> node {GetTextField(doc, CLAIM_NODE_FIELD)};
    optional<int64_t> run {GetNumberField(doc, CLAIM_RUN_FIELD)};

    if (!node || !run || !IsValidNodeName(*node) || *run < 0) {
        return std::nullopt;
    }

    return NodeClaim {.Node = std::move(*node), .Run = *run};
}

auto IsClaimValid(const NetworkRecord& network, const NodeClaim& claim) -> bool
{
    auto it {network.Nodes.find(claim.Node)};

    return it != network.Nodes.end() && claim.Run >= it->second.ClaimsFrom;
}

// What a node with this name may do with the network record that it has found, or with none
static auto DecideStart(const optional<NetworkRecord>& network, bool broken_record, string_view node, const NodeStartRequest& request) -> NodeStartResult
{
    if (broken_record) {
        return NodeStartResult {.Status = NodeStartStatus::BrokenRecord};
    }

    if (!network) {
        if (request.HasRecoveryLog) {
            return NodeStartResult {.Status = NodeStartStatus::ForeignLog};
        }

        return NodeStartResult {.Status = NodeStartStatus::Admitted, .NetworkId = request.Token, .NetworkBuild = request.Build, .NetworkFingerprint = request.Fingerprint};
    }

    NodeStartResult result {.NetworkId = network->Id, .NetworkBuild = network->Build, .NetworkFingerprint = network->Fingerprint};
    bool is_proven {};

    for (const auto& [name, run] : network->Nodes) {
        if (run.State != NodeRunState::Open) {
            continue;
        }

        if (name == node) {
            result.EarlierRun = run.Run;
            is_proven = std::ranges::find(request.KnownTokens, run.Token) != request.KnownTokens.end();
        }
        else {
            result.OpenNodes.emplace_back(name);
        }
    }

    bool has_own_run {result.EarlierRun != 0};
    bool is_same_build {request.Build == network->Build && request.Fingerprint == network->Fingerprint};

    if (has_own_run && !is_proven) {
        result.Status = NodeStartStatus::RunsElsewhere;
    }
    else if (request.Build < network->Build) {
        result.Status = NodeStartStatus::OlderBuild;
    }
    else if (!has_own_run && request.HasRecoveryLog) {
        result.Status = NodeStartStatus::ForeignLog;
    }
    else if (!is_same_build && !result.OpenNodes.empty()) {
        result.Status = NodeStartStatus::OtherBuild;
    }
    else {
        result.Status = NodeStartStatus::Admitted;
        result.Continued = has_own_run;
        result.NetworkBuild = request.Build;
        result.NetworkFingerprint = request.Fingerprint;
    }

    return result;
}

// The storage refuses every call with another key, so a claim that has failed on it could never be released
static auto IsValidKey(const DataBaseKey& key) -> bool
{
    if (std::holds_alternative<ident_t>(key)) {
        return !!std::get<ident_t>(key);
    }

    const string& role {std::get<string>(key)};

    return !role.empty() && strvex(role).is_valid_utf8();
}

static auto MakeClaimRecord(string_view node, int64_t run) -> AnyData::Document
{
    AnyData::Document doc {};
    doc.Emplace(string(CLAIM_NODE_FIELD), string(node));
    doc.Emplace(string(CLAIM_RUN_FIELD), run);
    return doc;
}

static auto MakeNodeField(string_view node, string_view field) -> string
{
    string name {node};
    name += NODE_FIELD_SEPARATOR;
    name += field;
    return name;
}

static auto ParseNodeRun(const AnyData::Document& doc, string_view node) -> optional<NodeRun>
{
    optional<string> state {GetTextField(doc, MakeNodeField(node, STATE_FIELD))};
    optional<int64_t> run {GetNumberField(doc, MakeNodeField(node, RUN_FIELD))};
    optional<int64_t> claims_from {GetNumberField(doc, MakeNodeField(node, CLAIMS_FROM_FIELD))};
    optional<string> token {GetTextField(doc, MakeNodeField(node, TOKEN_FIELD))};

    if (!state || !run || !claims_from || !token || (*state != OPEN_STATE && *state != CLOSED_STATE) || *run <= 0 || *claims_from <= 0 || token->empty()) {
        return std::nullopt;
    }

    NodeRunState run_state {*state == OPEN_STATE ? NodeRunState::Open : NodeRunState::Closed};
    return NodeRun {.State = run_state, .Run = *run, .ClaimsFrom = *claims_from, .Token = std::move(*token)};
}

static auto GetNumberField(const AnyData::Document& doc, string_view field) -> optional<int64_t>
{
    auto value {doc.Find(field, AnyData::ValueType::Int64)};
    return value ? optional<int64_t> {value->AsInt64()} : std::nullopt;
}

static auto GetTextField(const AnyData::Document& doc, string_view field) -> optional<string>
{
    auto value {doc.Find(field, AnyData::ValueType::String)};
    return value ? optional<string> {value->AsString()} : std::nullopt;
}

static auto DescribeNetwork(const optional<NetworkRecord>& network) -> string
{
    if (!network) {
        return "none";
    }

    string text {strex("[id {}, version {}, build {}, fingerprint {}", DescribeText(network->Id), network->Version, network->Build, DescribeText(network->Fingerprint)).str()};

    for (const auto& [name, run] : network->Nodes) {
        text += strex(", {} {} run {} claims from {} token {}", DescribeText(name), run.State == NodeRunState::Open ? OPEN_STATE : CLOSED_STATE, run.Run, run.ClaimsFrom, DescribeText(run.Token)).str();
    }

    text += "]";
    return text;
}

static auto DescribeClaim(const optional<NodeClaim>& claim) -> string
{
    if (!claim) {
        return "none";
    }

    return strex("[node {}, run {}]", DescribeText(claim->Node), claim->Run).str();
}

static auto DescribeKey(const DataBaseKey& key) -> string
{
    if (std::holds_alternative<ident_t>(key)) {
        return strex("part {}", std::get<ident_t>(key)).str();
    }

    return strex("role {}", DescribeText(std::get<string>(key))).str();
}

static auto DescribeTexts(const vector<string>& texts) -> string
{
    string result {"["};

    for (const string& text : texts) {
        result += result.length() == 1 ? "" : ", ";
        result += DescribeText(text);
    }

    result += "]";
    return result;
}

// Different texts stay different, whatever characters they have
static auto DescribeText(string_view text) -> string
{
    string result {"\""};

    for (char ch : text) {
        if (ch == '"' || ch == '\\') {
            result += '\\';
        }

        result += ch;
    }

    result += '"';
    return result;
}

FO_END_NAMESPACE
