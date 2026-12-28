// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "DataBase.h"

FO_BEGIN_NAMESPACE

// Another format of the network record refuses the start
inline constexpr int64_t NETWORK_FORMAT {1};
inline constexpr string_view NETWORK_COLLECTION {"NetworkState"};
inline constexpr string_view PARTS_COLLECTION {"NetworkParts"};
inline constexpr string_view ROLES_COLLECTION {"NetworkRoles"};
inline constexpr string_view NETWORK_RECORD_KEY {"Network"};
inline constexpr string_view NETWORK_NUMBERS_KEY {"NetworkNumbers"};

enum class NodeRunState : uint8_t
{
    Open,
    Closed,
};

enum class NodeCallType : uint8_t
{
    WaitOldWrites, // Until the storage has ended the writes of the earlier processes
    SaveTokens, // Replaces the content of the token file
    TakeNumber, // The next number of the network above `MinNumber`
    Read,
    LookForRoot, // Whether the part has its root record
    Insert,
    Update,
    Delete,
};

enum class NodeStartStatus : uint8_t
{
    Failed, // The operation was dropped, and the run may be open
    Admitted,
    RunsElsewhere, // Nothing proves that the open run of this node is over
    OlderBuild,
    OtherBuild, // Nodes of another build still have open runs
    ForeignLog, // The recovery log belongs to a run that is over, or to a single server when nobody has opened a run yet
    BrokenRecord,
};

enum class NodeClaimStatus : uint8_t
{
    Failed, // The operation was dropped, and the claim may be in the storage
    Owned,
    AlreadyHeld,
    Busy, // Another operation on the same key goes on
    OtherOwner,
    NotFound, // Nobody owns the part, and it has no root record
    BrokenRecord,
    RunLost, // The network record does not name this process any more
    NoRun, // The run is not open yet, or it is ending
};

// The last run of a node as the network record keeps it. Claims with a run below `ClaimsFrom` are void
struct NodeRun
{
    NodeRunState State {};
    int64_t Run {};
    int64_t ClaimsFrom {};
    string Token {};
};

struct NetworkRecord
{
    string Id {};
    int64_t Version {}; // No number in the record is above it
    int64_t Build {};
    string Fingerprint {};
    map<string, NodeRun> Nodes {};
};

// The record of an owned part or role
struct NodeClaim
{
    string Node {};
    int64_t Run {};
};

// What an operation asks from the storage or from the files of the node
struct NodeCall
{
    NodeCallType Type {};
    optional<DataBaseKey> Owned {}; // A part by its id or a role by its name, nothing for the network record
    AnyData::Document Expected {};
    AnyData::Document Doc {}; // The whole record of an insert, the changed fields of an update
    DataBaseChangeOrder Order {DataBaseChangeOrder::PastQueue};
    int64_t MinNumber {};
    vector<string> Tokens {};
};

struct NodeAnswer
{
    bool Applied {}; // Answers a write and a look
    int64_t Number {};
    AnyData::Document Doc {}; // Answers a read, empty without a record
};

struct NodeStartRequest
{
    int64_t Build {};
    string Fingerprint {};
    string Token {}; // Random and new for every start
    vector<string> KnownTokens {}; // What the token file holds
    bool HasRecoveryLog {};
};

struct NodeStartResult
{
    NodeStartStatus Status {};
    int64_t Run {}; // Of an admitted node, the writer number too
    bool Continued {}; // Claims of the earlier run still count
    int64_t EarlierRun {}; // The own run that the start has found open: continued, closed for another build or left alone
    bool EarlierRunClosed {};
    string NetworkId {};
    int64_t NetworkBuild {};
    string NetworkFingerprint {};
    vector<string> OpenNodes {}; // Other nodes with open runs
};

struct NodeClaimResult
{
    NodeClaimStatus Status {};
    string Owner {}; // Of OtherOwner
    int64_t WriterNumber {}; // Of Owned: raise to it before anything of the part is read, zero needs no raise
};

// For the status of the server, cheap enough to ask several times a second
struct NodeKeyStats
{
    int32_t HeldParts {};
    vector<string> HeldRoles {}; // Sorted
    int32_t WaitingReleases {};
};

// One operation on the records of the network. The caller runs its calls one after another and returns every answer.
// After a failed call it drops the operation, and the next one reads the records again
class NodeOperation final
{
    friend class NodeProtocol;

public:
    [[nodiscard]] auto IsFinished() const noexcept -> bool;
    [[nodiscard]] auto GetCall() const -> NodeCall;
    // Prints every field: equal texts mean equal states
    [[nodiscard]] auto Describe() const -> string;

    void SetAnswer(const NodeAnswer& answer);

private:
    enum class Kind : uint8_t
    {
        Start,
        Claim,
        Release,
        DropOldClaims,
        Close,
    };

    enum class Step : uint8_t
    {
        WaitOldWrites,
        ReadNetwork,
        TakeNumber,
        SaveTokens,
        WriteNetwork,
        CloseEndedRun,
        ReadClaim,
        LookForRoot,
        ReadOwner,
        WriteClaim,
        CheckRun,
        DeleteClaim,
        ClearTokens,
        Finished,
    };

    explicit NodeOperation(Kind kind, string_view node, int64_t run, string_view token);

    static auto GetKindName(Kind kind) noexcept -> string_view;
    static auto GetStepName(Step step) noexcept -> string_view;
    auto GetNetworkVersion() const noexcept -> int64_t;
    auto IsOwnRunOpen() const -> bool;
    auto MakeNetworkFields() const -> AnyData::Document;
    void TakeNetworkRecord(const AnyData::Document& doc);
    void TakeClaimRecord(const AnyData::Document& doc);
    void WriteNetworkNext();
    void FinishNetworkWrite();
    void FinishClaim(NodeClaimStatus status);

    Kind _kind;
    Step _step {Step::Finished};
    bool _hasCalls {}; // Unlike an operation that was finished at its creation
    string _node;
    int64_t _run;
    string _token;
    NodeStartRequest _request {};
    DataBaseKey _key {};
    int64_t _number {};
    bool _tokensSaved {};
    optional<NetworkRecord> _network {}; // As read last, nothing without a record
    optional<NodeClaim> _claim {};
    NodeStartResult _startResult {};
    NodeClaimResult _claimResult {};
    bool _runLost {}; // The network record does not show the run as open
    bool _done {};
};

// What one process knows about its run and about the parts and roles that it owns. Its owner guards it by a lock.
// Without a node name it is a single server, which owns whatever it asks for
class NodeProtocol final
{
public:
    explicit NodeProtocol(string_view node_name);

    [[nodiscard]] auto IsNetwork() const noexcept -> bool;
    [[nodiscard]] auto IsRunLost() const noexcept -> bool;
    [[nodiscard]] auto GetRun() const noexcept -> int64_t;
    [[nodiscard]] auto IsHeld(const DataBaseKey& key) const -> bool;
    // True while an operation claims or releases the key
    [[nodiscard]] auto IsInProgress(const DataBaseKey& key) const -> bool;
    [[nodiscard]] auto GetKeyStats() const -> NodeKeyStats;
    // In the order of their releases, and a release that has failed goes to the end
    [[nodiscard]] auto GetKeysToRelease() const -> vector<DataBaseKey>;
    // Prints every field: equal texts mean equal states
    [[nodiscard]] auto Describe() const -> string;

    // Every operation goes back to its end call, a dropped one too. One that has nothing to do is finished at once
    auto BeginStart(NodeStartRequest request) const -> NodeOperation;
    auto FinishStart(const NodeOperation& operation) -> NodeStartResult;
    // Ends the claims of the runs before a crash, after everything the node still wants is claimed again. Nothing to do
    // after a fresh start
    auto BeginDropOldClaims() const -> NodeOperation;
    // True when no such claim is left
    auto FinishDropOldClaims(const NodeOperation& operation) -> bool;
    // Throws for a key that no database takes: the id zero, a role name that is empty or not UTF-8
    auto BeginClaim(const DataBaseKey& key) -> NodeOperation;
    auto FinishClaim(const NodeOperation& operation) -> NodeClaimResult;
    // Returns the record to queue directly before the first record of a new part, nothing when none is needed. A part that
    // has lost its records may get them again under the same id
    auto RegisterPart(ident_t id) -> optional<AnyData::Document>;
    // The record of a new part may have missed the queue, so its claim is released like one that nobody is sure of
    void DropNewPart(ident_t id);
    // The last change of the part is queued. Its claim goes away later, by an operation for each of the keys to release
    void Release(const DataBaseKey& key);
    auto BeginRelease(const DataBaseKey& key) -> NodeOperation;
    void FinishRelease(const NodeOperation& operation);
    // Gives back everything at once. From here on nothing is held, whatever becomes of the operation
    auto BeginClose() -> NodeOperation;
    // True when the run is closed, even if its tokens are still in the file
    auto FinishClose(const NodeOperation& operation) -> bool;

private:
    enum class Phase : uint8_t
    {
        NotStarted,
        Running,
        Closing,
        Closed,
        Lost,
    };

    enum class KeyState : uint8_t
    {
        Claiming,
        Held,
        Unused, // Released by the game, nothing is sent yet
        Unsure, // A call about the key has failed, nobody knows what the storage has
        Releasing,
    };

    struct KeyInfo
    {
        KeyState State {};
        int64_t ReleaseOrder {}; // Of an unused and of an unsure key
    };

    static auto GetPhaseName(Phase phase) noexcept -> string_view;
    static auto GetKeyStateName(KeyState state) noexcept -> string_view;
    auto MakeOperation(NodeOperation::Kind kind) const -> NodeOperation;
    void CheckOperation(const NodeOperation& operation, NodeOperation::Kind kind) const;
    auto FindKeyInProgress(const DataBaseKey& key, KeyState state) -> KeyInfo&;
    void GiveBack(const DataBaseKey& key, KeyState state);
    void PutToRelease(KeyInfo& info, KeyState state);
    void EndRun(Phase phase);

    string _node;
    Phase _phase {};
    int64_t _run {};
    string _token {};
    bool _hasOldClaims {};
    unordered_map<DataBaseKey, KeyInfo> _keys {};
    int64_t _lastReleaseOrder {};
};

auto IsValidNodeName(string_view name) noexcept -> bool;
// Nothing for a broken record and for one with an unknown format or state
auto ParseNetworkRecord(const AnyData::Document& doc) -> optional<NetworkRecord>;
auto ParseNodeClaim(const AnyData::Document& doc) -> optional<NodeClaim>;
// An older copy of the network record can only err towards a valid claim
auto IsClaimValid(const NetworkRecord& network, const NodeClaim& claim) -> bool;

FO_END_NAMESPACE
