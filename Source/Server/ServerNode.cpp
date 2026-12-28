// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ServerNode.h"

#include "NodeDirectory.h"

FO_BEGIN_NAMESPACE

ServerNode::ServerNode(ptr<DataBase> db, const NodeCollections& collections, string_view name, timespan retry_period, function<bool(timespan)> wait, function<void(string_view)> run_lost) :
    _db {db},
    _collections {collections},
    _name {name},
    _retryPeriod {retry_period},
    _wait {std::move(wait)},
    _runLost {std::move(run_lost)},
    _protocol {name}
{
    if (IsNetwork()) {
        _service.emplace("ServerNode");
    }
}

ServerNode::~ServerNode()
{
    if (!_service) {
        return;
    }

    {
        scoped_lock locker {_locker};

        _stopped = true;
    }

    // The thread would otherwise wait for the time of its next job
    safe_call([this]() { _service->clear(); });
}

auto ServerNode::IsHeld(const DataBaseKey& key) const -> bool
{
    scoped_lock locker {_locker};

    return _protocol.IsHeld(key);
}

auto ServerNode::GetOwner(const DataBaseKey& key) const -> string
{
    FO_TRACE_ZONE(Database);

    if (!IsNetwork()) {
        return {};
    }
    if (IsHeld(key)) {
        return _name;
    }

    hstring collection {GetCollection(key)};
    AnyData::Document claim_doc {_db->Get(collection, key)};

    if (claim_doc.Empty()) {
        return {};
    }

    optional<NodeClaim> claim {ParseNodeClaim(claim_doc)};

    if (!claim) {
        throw ServerNodeException("Record of an owned part or role is broken", collection, key);
    }

    AnyData::Document network_doc {_db->Get(_collections.Network, string(NETWORK_RECORD_KEY))};
    optional<NetworkRecord> network {ParseNetworkRecord(network_doc)};

    // Without the record of the network no run is open, so no claim counts
    if (network_doc.Empty()) {
        return {};
    }
    if (!network) {
        throw ServerNodeException("Network record is broken or has an unknown format", _collections.Network, NETWORK_RECORD_KEY);
    }

    if (IsClaimValid(*network, *claim)) {
        return std::move(claim->Node);
    }

    // The owner can have started again and claimed the key anew between the two reads
    return _db->Get(collection, key) != claim_doc ? GetOwner(key) : string {};
}

auto ServerNode::GetStatus() const -> ServerNodeStatus
{
    scoped_lock locker {_locker};

    return ServerNodeStatus {
        .Name = _name,
        .NetworkId = _networkId,
        .Run = _protocol.GetRun(),
        .Build = _build,
        .Fingerprint = _fingerprint,
        .Keys = _protocol.GetKeyStats(),
    };
}

auto ServerNode::OpenRun(ptr<NodeDirectory> directory, int64_t build, string_view fingerprint, bool log_has_changes) -> NodeStartResult
{
    FO_TRACE_ZONE(Database);

    FO_VERIFY_AND_THROW(IsNetwork(), "Single server has no run to open");

    random_generator random {};
    string token {strex("{:016x}{:016x}", random.next(), random.next()).str()};
    NodeStartRequest request {.Build = build, .Fingerprint = string(fingerprint), .Token = std::move(token), .KnownTokens = directory->GetTokens(), .HasRecoveryLog = log_has_changes};

    unique_lock locker {_locker};

    NodeOperation operation {_protocol.BeginStart(std::move(request))};
    _directory = directory;

    locker.unlock();
    RunOperation(operation, {});
    locker.lock();

    NodeStartResult result {_protocol.FinishStart(operation)};

    if (result.Status == NodeStartStatus::Admitted) {
        _networkId = result.NetworkId;
        _build = build;
        _fingerprint = fingerprint;
        _db->RaiseWriterNumber(result.Run);
    }

    locker.unlock();

    if (result.Status == NodeStartStatus::Admitted) {
        logging::write("Node {} opened run {} in network {}, build {}", _name, result.Run, result.NetworkId, build);

        if (result.Continued) {
            logging::write("Node {} goes on after run {}, which has not ended cleanly", _name, result.EarlierRun);
        }
    }
    else if (result.EarlierRunClosed) {
        logging::write("Node {} closed its ended run {} for another build", _name, result.EarlierRun);
    }
    else if (result.Status == NodeStartStatus::OtherBuild && result.EarlierRun != 0) {
        logging::write(logging::type::error, "Node {} leaves its ended run {} open for the changes in its recovery log, start it once more with the earlier build to save them", _name, result.EarlierRun);
    }

    return result;
}

void ServerNode::ReleaseUnused()
{
    {
        scoped_lock locker {_locker};

        _releasesAllowed = true;
    }

    PlanReleases();
}

void ServerNode::Stop(bool all_saved) noexcept
{
    FO_TRACE_ZONE(Database);

    safe_call([this, all_saved]() {
        {
            scoped_lock locker {_locker};

            if (_stopped) {
                return;
            }

            _stopped = true;
        }

        // The release that is on its way ends first
        if (_service) {
            _service->clear();
        }

        unique_lock locker {_locker};

        int64_t run {_protocol.GetRun()};
        NodeOperation operation {_protocol.BeginClose()};
        bool has_open_run {!operation.IsFinished()};

        locker.unlock();

        if (all_saved) {
            RunOperation(operation, {});
        }

        locker.lock();

        bool is_closed {_protocol.FinishClose(operation)};
        bool is_lost {_protocol.IsRunLost()};

        locker.unlock();
        ReportLostRun();

        if (!has_open_run || is_lost) {
            return;
        }

        if (is_closed) {
            logging::write("Node {} closed run {}", _name, run);
        }
        else {
            logging::write(logging::type::error, "Node {} leaves run {} open, its next start goes on from here", _name, run);
        }
    });
}

auto ServerNode::ClaimPart(hstring root_collection, ident_t id) -> NodeClaimResult
{
    return Claim(DataBaseKey {id}, root_collection);
}

void ServerNode::RegisterPart(ident_t id)
{
    FO_TRACE_ZONE(Database);

    unique_lock locker {_locker};

    // The claim that this id had earlier is on its way back, which needs nothing but the database
    while (_protocol.IsInProgress(DataBaseKey {id})) {
        _keySignal.wait(locker);
    }

    optional<AnyData::Document> claim {_protocol.RegisterPart(id)};

    locker.unlock();

    if (!claim) {
        return;
    }

    auto drop_part {scope_fail([this, id]() noexcept { safe_call([this, id]() { DropNewPart(id); }); })};

    _db->Insert(_collections.Parts, id, *claim);
}

void ServerNode::ReleasePart(ident_t id)
{
    Release(DataBaseKey {id});
}

auto ServerNode::ClaimRole(string_view role) -> NodeClaimResult
{
    return Claim(DataBaseKey {string(role)}, {});
}

void ServerNode::ReleaseRole(string_view role)
{
    Release(DataBaseKey {string(role)});
}

auto ServerNode::GetCollection(const DataBaseKey& key) const -> hstring
{
    return std::holds_alternative<ident_t>(key) ? _collections.Parts : _collections.Roles;
}

auto ServerNode::Claim(const DataBaseKey& key, hstring root_collection) -> NodeClaimResult
{
    FO_TRACE_ZONE(Database);

    unique_lock locker {_locker};

    NodeOperation operation {_protocol.BeginClaim(key)};

    while (operation.IsFinished()) {
        NodeClaimResult result {_protocol.FinishClaim(operation)};

        if (result.Status != NodeClaimStatus::Busy) {
            return result;
        }

        // Another thread claims or gives back this key right now, and it needs nothing but the database for that
        _keySignal.wait(locker);
        operation = _protocol.BeginClaim(key);
    }

    locker.unlock();
    RunOperation(operation, root_collection);
    locker.lock();

    NodeClaimResult result {_protocol.FinishClaim(operation)};

    // Before anybody sees the key as held and reads its records
    if (result.Status == NodeClaimStatus::Owned) {
        _db->RaiseWriterNumber(result.WriterNumber);
    }

    locker.unlock();
    _keySignal.notify_all();
    ReportLostRun();

    if (result.Status == NodeClaimStatus::BrokenRecord) {
        logging::write(logging::type::error, "Node {} can't tell who owns {} {}, its record or the network record is broken", _name, GetCollection(key), key);
    }

    // The storage may have a claim that nobody has got
    if (result.Status == NodeClaimStatus::Failed || result.Status == NodeClaimStatus::BrokenRecord) {
        PlanReleases();
    }

    return result;
}

void ServerNode::Release(const DataBaseKey& key)
{
    {
        scoped_lock locker {_locker};

        if (!_protocol.IsHeld(key)) {
            return;
        }

        _protocol.Release(key);
    }

    PlanReleases();
}

void ServerNode::DropNewPart(ident_t id)
{
    {
        scoped_lock locker {_locker};

        _protocol.DropNewPart(id);
    }

    PlanReleases();
}

void ServerNode::PlanReleases()
{
    {
        scoped_lock locker {_locker};

        if (!_service || !_releasesAllowed || _releasePlanned || _stopped) {
            return;
        }

        _releasePlanned = true;
    }

    // The service forgets a job that throws, and nothing would be given back any more
    _service->add_job([this]() -> optional<timespan> {
        try {
            return ReleaseJob();
        }
        catch (const std::exception& ex) {
            exceptions::report_and_continue(ex);
            return _retryPeriod;
        }
    });
}

auto ServerNode::ReleaseJob() -> optional<timespan>
{
    FO_TRACE_ZONE(Database);

    // Until its deletion is sent, a key can be claimed again without a request. So the wait for the queue comes first
    if (!_db->WaitCommitChanges() || !DropOldClaims()) {
        return _retryPeriod;
    }

    vector<DataBaseKey> keys {};

    {
        scoped_lock locker {_locker};

        if (!_stopped) {
            keys = _protocol.GetKeysToRelease();
        }

        if (keys.empty()) {
            _releasePlanned = false;
            return std::nullopt;
        }
    }

    bool is_complete {true};

    for (const auto& key : keys) {
        if (ReleaseKey(key)) {
            continue;
        }

        is_complete = false;

        // One key that can't be given back holds up no other, while a storage that is gone would refuse them all
        if (!_db->WaitCommitChanges()) {
            break;
        }
    }

    return is_complete ? timespan::zero : _retryPeriod;
}

// Returns false when it has to be repeated
auto ServerNode::DropOldClaims() -> bool
{
    unique_lock locker {_locker};

    NodeOperation operation {_protocol.BeginDropOldClaims()};

    if (operation.IsFinished()) {
        return true;
    }

    locker.unlock();
    RunOperation(operation, {});
    locker.lock();

    bool is_dropped {_protocol.FinishDropOldClaims(operation)};
    // A stop at the same time ends the run in the middle of this operation, and closes it with everything in it
    bool is_broken {!is_dropped && operation.IsFinished() && !_stopped && !_protocol.IsRunLost()};
    bool report_broken {is_broken && !std::exchange(_oldClaimsReported, true)};

    locker.unlock();
    ReportLostRun();

    if (is_dropped) {
        logging::write("Node {} gave back what it has not loaded again", _name);
    }
    else if (report_broken) {
        logging::write(logging::type::error, "Node {} can't give back what it has not loaded again, the network record is broken", _name);
    }

    return operation.IsFinished();
}

// Returns false when it has to be repeated
auto ServerNode::ReleaseKey(const DataBaseKey& key) -> bool
{
    unique_lock locker {_locker};

    if (_stopped) {
        return true;
    }

    NodeOperation operation {_protocol.BeginRelease(key)};

    locker.unlock();
    RunOperation(operation, {});
    locker.lock();

    _protocol.FinishRelease(operation);

    locker.unlock();
    _keySignal.notify_all();
    return operation.IsFinished();
}

void ServerNode::RunOperation(NodeOperation& operation, hstring root_collection)
{
    try {
        while (!operation.IsFinished()) {
            optional<NodeAnswer> answer {ExecuteCall(operation.GetCall(), root_collection)};

            if (!answer) {
                break;
            }

            operation.SetAnswer(*answer);
        }
    }
    catch (const std::exception& ex) {
        exceptions::report_and_continue(ex);
    }
}

// Returns nothing when the server has to stop
auto ServerNode::ExecuteCall(const NodeCall& call, hstring root_collection) -> optional<NodeAnswer>
{
    hstring collection {call.Owned ? GetCollection(*call.Owned) : _collections.Network};
    DataBaseKey key {call.Owned ? *call.Owned : DataBaseKey {string(NETWORK_RECORD_KEY)}};

    switch (call.Type) {
    case NodeCallType::WaitOldWrites: {
        timespan wait_time {_db->GetOldWritesTime()};

        if (wait_time > timespan::zero) {
            logging::write("Node {} waits {} for the last writes of its earlier process", _name, wait_time);
        }

        if (!_wait(wait_time)) {
            return std::nullopt;
        }

        return NodeAnswer {.Applied = true};
    }
    case NodeCallType::SaveTokens:
        FO_VERIFY_AND_THROW(_directory, "Tokens of the node have no directory", _name);
        _directory->SaveTokens(call.Tokens);
        return NodeAnswer {.Applied = true};
    case NodeCallType::TakeNumber:
        return NodeAnswer {.Number = checked_add(_db->AdvanceCounter(_collections.Counters, string(NETWORK_NUMBERS_KEY), 1, call.MinNumber), int64_t {1})};
    case NodeCallType::Read:
        return NodeAnswer {.Doc = _db->Get(collection, key)};
    case NodeCallType::LookForRoot:
        return NodeAnswer {.Applied = !root_collection || _db->Valid(root_collection, key)};
    case NodeCallType::Insert:
        return NodeAnswer {.Applied = _db->TryInsert(collection, key, call.Doc, call.Order)};
    case NodeCallType::Update:
        return NodeAnswer {.Applied = _db->TryUpdate(collection, key, call.Expected, call.Doc, call.Order)};
    case NodeCallType::Delete:
        return NodeAnswer {.Applied = _db->TryDelete(collection, key, call.Expected, call.Order)};
    }

    FO_UNREACHABLE_PLACE();
}

void ServerNode::ReportLostRun()
{
    int64_t run {0};

    {
        scoped_lock locker {_locker};

        if (!_protocol.IsRunLost() || _lostRunReported) {
            return;
        }

        _lostRunReported = true;
        run = _protocol.GetRun();
    }

    _runLost(strex("Run {} of node {} is over, the network record does not name this process any more", run, _name));
}

FO_END_NAMESPACE
