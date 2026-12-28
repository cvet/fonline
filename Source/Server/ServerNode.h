// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "DataBase.h"
#include "NodeProtocol.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(ServerNodeException);

class NodeDirectory;

// The collections that all nodes of a network share
struct NodeCollections
{
    hstring Network {};
    hstring Parts {};
    hstring Roles {};
    hstring Counters {};
};

struct ServerNodeStatus
{
    string Name {};
    string NetworkId {};
    int64_t Run {}; // Zero until the run is open
    int64_t Build {};
    string Fingerprint {};
    NodeKeyStats Keys {};
};

// The run of this server in its network and the parts of the world and the roles that it owns: takes the operations of the
// protocol to the database. Without a name it is a single server, which owns whatever it asks for and makes no request
class ServerNode final
{
public:
    // `wait` sleeps and returns false when the server has to stop. `run_lost` hears once that this process owns nothing any
    // more, although it still has everything in memory, so it has to end the process
    explicit ServerNode(ptr<DataBase> db, const NodeCollections& collections, string_view name, timespan retry_period, function<bool(timespan)> wait, function<void(string_view)> run_lost);
    ServerNode(const ServerNode&) = delete;
    ServerNode(ServerNode&&) noexcept = delete;
    auto operator=(const ServerNode&) = delete;
    auto operator=(ServerNode&&) noexcept = delete;
    ~ServerNode();

    [[nodiscard]] auto IsNetwork() const noexcept -> bool { return !_name.empty(); }
    [[nodiscard]] auto IsHeld(const DataBaseKey& key) const -> bool;
    // Name of the node whose claim counts, empty for a free key and on a single server. Asks the database about every key
    // that is not held here, and may name this node for a key that it gives back or has not claimed again after a crash
    [[nodiscard]] auto GetOwner(const DataBaseKey& key) const -> string;
    [[nodiscard]] auto GetStatus() const -> ServerNodeStatus;

    // Before anything of the world is read or written, the recovery log included
    auto OpenRun(ptr<NodeDirectory> directory, int64_t build, string_view fingerprint, bool log_has_changes) -> NodeStartResult;
    // After the changes of the start are saved: gives back what an earlier run has left and this one has not claimed. From
    // now on every release reaches the database
    void ReleaseUnused();
    // Closes the run and so gives back everything. When something is not saved the run stays open for the next start of this
    // node. Nothing is held after it, and a second call does nothing
    void Stop(bool all_saved) noexcept;

    // For an id that was found in a record. Nothing of the part may be read before the answer, and the root record in
    // `root_collection` may be gone after it. Without a collection nobody looks for the record
    auto ClaimPart(hstring root_collection, ident_t id) -> NodeClaimResult;
    // Directly before the first record of a new part, whose id no other node has ever seen. A held part stays as it is
    void RegisterPart(ident_t id);
    // Nothing of the part is in memory any more, and all its changes are queued. A part that is not held stays as it is
    void ReleasePart(ident_t id);
    auto ClaimRole(string_view role) -> NodeClaimResult;
    void ReleaseRole(string_view role);

private:
    auto GetCollection(const DataBaseKey& key) const -> hstring;
    auto Claim(const DataBaseKey& key, hstring root_collection) -> NodeClaimResult;
    void Release(const DataBaseKey& key);
    void DropNewPart(ident_t id);
    void PlanReleases();
    auto ReleaseJob() -> optional<timespan>;
    auto DropOldClaims() -> bool;
    auto ReleaseKey(const DataBaseKey& key) -> bool;
    // The operation stays unfinished when a call gets no answer
    void RunOperation(NodeOperation& operation, hstring root_collection);
    auto ExecuteCall(const NodeCall& call, hstring root_collection) -> optional<NodeAnswer>;
    void ReportLostRun();

    ptr<DataBase> _db;
    NodeCollections _collections;
    string _name;
    timespan _retryPeriod;
    function<bool(timespan)> _wait;
    function<void(string_view)> _runLost;
    nptr<NodeDirectory> _directory {}; // Used by the start and by the stop only
    mutable mutex _locker {}; // Never held during a request, a wait for the database or a callback
    std::condition_variable_any _keySignal {}; // An operation on a key has ended
    NodeProtocol _protocol FO_TSA_GUARDED_BY(_locker);
    string _networkId FO_TSA_GUARDED_BY(_locker) {};
    int64_t _build FO_TSA_GUARDED_BY(_locker) {};
    string _fingerprint FO_TSA_GUARDED_BY(_locker) {};
    bool _releasesAllowed FO_TSA_GUARDED_BY(_locker) {};
    bool _releasePlanned FO_TSA_GUARDED_BY(_locker) {};
    bool _lostRunReported FO_TSA_GUARDED_BY(_locker) {};
    bool _oldClaimsReported FO_TSA_GUARDED_BY(_locker) {};
    bool _stopped FO_TSA_GUARDED_BY(_locker) {};
    optional<work_thread> _service {}; // The releases wait for the queue here. The last member, its jobs use the others
};

FO_END_NAMESPACE
