// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "OnDemandResources.h"
#include "ResourcePack.h"
#include "ServerConnection.h"
#include "Settings.h"

FO_BEGIN_NAMESPACE

// How a wait for resources of one player ended. Every wait ends exactly once
///@ ExportEnum
enum class ResourceWaitResult : uint8_t
{
    Received = 0, // Indicates that the client has everything the wait asked for
    Failed = 1, // Indicates that a resource could not be read by the server, was refused by the client or does not fit into its memory
    Stalled = 2, // Indicates that the client received nothing for ServerNetwork.ResourceDeliveryStallTime
    PlayerLeft = 3, // Indicates that the player disconnected or was not let in
};

// Sends clients the resources their installation lacks, over the game connection of each player. Knows players by ids and
// takes no entity locks: packs are read and portions are written on a thread of its own
class ResourceDelivery final
{
public:
    // Called once, from any thread and outside of the lock of the delivery
    using WaitCallback = function<void(ResourceWaitResult)>;

    // Game messages wait behind every portion of the same connection, so a transfer nobody waits for keeps the queue short
    static constexpr uint64_t MAX_PORTION_SIZE {32 * 1024};
    static constexpr uint64_t MIN_WINDOW_SIZE {4 * 1024};
    static constexpr uint64_t INITIAL_WINDOW_SIZE {16 * 1024};
    static constexpr uint64_t MAX_PRELOAD_WINDOW_SIZE {64 * 1024};
    static constexpr uint64_t MAX_AWAITED_WINDOW_SIZE {256 * 1024};
    // The peer cannot talk its way past this one: it counts what the transport itself still holds
    static constexpr size_t MAX_UNSENT_OUTPUT_SIZE {256 * 1024};

    struct Diagnostics
    {
        size_t Resources {};
        size_t Players {};
        size_t Waits {};
        size_t QueuedResources {};
        uint64_t SentBytes {};
        uint64_t SentResources {};
    };

    explicit ResourceDelivery(ptr<const ServerNetworkSettings> settings, string_view resources_dir);
    ResourceDelivery(const ResourceDelivery&) = delete;
    ResourceDelivery(ResourceDelivery&&) noexcept = delete;
    auto operator=(const ResourceDelivery&) = delete;
    auto operator=(ResourceDelivery&&) noexcept = delete;
    // Drops the waits that are still open without a call
    ~ResourceDelivery();

    // After it nothing is sent and no wait ends by itself
    void Stop();

    [[nodiscard]] static auto HasResources(string_view resources_dir) -> bool;
    [[nodiscard]] auto GetDiagnostics() const -> Diagnostics;
    // Bytes the player still has to receive for these owners, or nothing until its client has told what it holds
    [[nodiscard]] auto GetMissingSize(ident_t player_id, const shared_ptr<ServerConnection>& connection, string_view owner_type, const vector<string>& owner_ids) -> optional<uint64_t>;

    void Preload(ident_t player_id, const shared_ptr<ServerConnection>& connection, string_view owner_type, const vector<string>& owner_ids);
    void Require(ident_t player_id, const shared_ptr<ServerConnection>& connection, string_view owner_type, const vector<string>& owner_ids, WaitCallback callback);
    // What the player sees from now on and its client draws as stubs until it arrives. A new place replaces the former one.
    // A resource that is not delivered on demand is ignored, and so is a viewer that has no id before its login
    void ShowPlace(ident_t player_id, const shared_ptr<ServerConnection>& connection, string_view owner_type, string_view owner_id);
    void ShowResource(ident_t player_id, const shared_ptr<ServerConnection>& connection, string_view path);
    // The player goes on over another connection, and its waits with it
    void ReplaceConnection(ident_t player_id, const shared_ptr<ServerConnection>& connection);
    void RemovePlayer(ident_t player_id);

    // What clients report. Numbers that no honest client sends throw ClientDataValidationException
    void ProcessHeldResources(ident_t player_id, const shared_ptr<ServerConnection>& connection, uint64_t fingerprint, const vector<uint8_t>& bitmap);
    void ProcessResourceState(ident_t player_id, const shared_ptr<ServerConnection>& connection, uint32_t resource_index, OnDemandResourceState state);
    void ProcessBytesReceived(ident_t player_id, const shared_ptr<ServerConnection>& connection, uint64_t received_bytes);

private:
    // A client that cannot keep what it needs would otherwise receive it over and over
    static constexpr int32_t MAX_REFUSALS {3};

    // What is less urgent is sent only while nothing more urgent is left
    enum class Urgency : uint8_t
    {
        Awaited,
        Shown,
        Preloaded,
    };

    enum class ResourceState : uint8_t
    {
        Missing,
        Sent, // Entirely, but the client has not said yet that it is good
        Held,
        Failed,
    };

    struct Resource
    {
        ResourcePackEntryRef Entry {};
        nptr<const ResourcePackSource> Pack {};
        vector<uint32_t> Closure {}; // Everything it needs and itself as the last one
    };

    struct SentPortion
    {
        uint64_t EndPosition {}; // In the count of bytes sent over the connection
        nanotime Time {};
    };

    // Keeps as many bytes on the way as the link carries without a noticeable queue: the window grows while portions arrive
    // as fast as they ever did, and halves once they keep coming later than that by more than the transfer may cost others
    struct FlowControl
    {
        uint64_t SentBytes {};
        uint64_t ReceivedBytes {};
        deque<SentPortion> Portions {};
        uint64_t Window {INITIAL_WINDOW_SIZE};
        bool WindowFound {}; // The first growth is fast, as nothing is known about the link
        uint64_t HalvedUntil {}; // The window is not halved again until the bytes sent before that have arrived
        vector<timespan> RecentDelays {};
        timespan UsualDelay {};
        nanotime UsualDelayTime {};
        nanotime PauseUntil {};
    };

    struct Transfer
    {
        shared_ptr<ServerConnection> Connection {};
        bool HeldKnown {}; // Nothing is sent before the client tells what it has
        bool ForeignBuild {};
        vector<ResourceState> States {};
        unordered_map<uint32_t, uint64_t> Offsets {}; // Of the resources sent in part
        unordered_map<uint32_t, int32_t> Refusals {};
        deque<uint32_t> Awaited {};
        deque<uint32_t> Shown {};
        deque<uint32_t> Preloaded {};
        unordered_set<uint32_t> Visible {}; // All that is shown now, received or not
        unordered_set<uint32_t> SeenBefore {}; // Shown resources the client had got before they came in sight
        FlowControl Flow {};
    };

    struct Wait
    {
        vector<uint32_t> Resources {};
        unordered_set<uint32_t> Missing {};
        unordered_set<uint32_t> Returned {}; // Dropped by the client before the wait ended
        bool TooLarge {}; // The client drops for the second time what the wait needs
        nanotime ProgressTime {};
        WaitCallback Callback {};
    };

    struct PlayerDelivery
    {
        Transfer Link {};
        vector<Wait> Waits {};
    };

    struct FinishedWait
    {
        WaitCallback Callback {};
        ResourceWaitResult Result {};
    };

    struct Portion
    {
        ident_t PlayerId {};
        shared_ptr<ServerConnection> Connection {};
        uint32_t ResourceIndex {};
        uint64_t Offset {};
        uint64_t Size {};
    };

    static auto MakeOwnerKey(string_view owner_type, string_view owner_id) -> string;
    static void FinishWaits(vector<FinishedWait>& finished);

    static auto GetQueue(Transfer& transfer, Urgency urgency) -> deque<uint32_t>&;

    void LoadResources(string_view resources_dir);
    auto CollectResources(string_view owner_type, const vector<string>& owner_ids) const -> vector<uint32_t>;
    void AppendClosure(uint32_t resource_index, unordered_set<uint32_t>& collected, vector<uint32_t>& resources) const;
    void RequestPump();
    void SchedulePump(timespan delay);
    void Pump();
    void SendPortion(Portion& portion);
    void FailResource(const Portion& portion, const std::exception& ex);

    // Clang resolves the lock named by an annotation only without a trailing return type
    PlayerDelivery& GetPlayer(ident_t player_id, const shared_ptr<ServerConnection>& connection) FO_TSA_REQUIRES(_locker);
    nptr<PlayerDelivery> FindTransfer(ident_t player_id, const shared_ptr<ServerConnection>& connection) FO_TSA_REQUIRES(_locker);
    void StartWait(PlayerDelivery& player, Wait& wait) FO_TSA_REQUIRES(_locker);
    void TakeFinishedWaits(PlayerDelivery& player, optional<uint32_t> failed_resource, vector<FinishedWait>& finished) FO_TSA_REQUIRES(_locker);
    void TakeStalledWaits(nanotime now, vector<FinishedWait>& finished) FO_TSA_REQUIRES(_locker);
    void RemoveGonePlayers(vector<FinishedWait>& finished) FO_TSA_REQUIRES(_locker);
    void LimitAwaited(PlayerDelivery& player) FO_TSA_REQUIRES(_locker);
    optional<Portion> TakeNextPortion(nanotime now, optional<timespan>& retry_delay) FO_TSA_REQUIRES(_locker);
    optional<Portion> TakePortion(ident_t player_id, Transfer& transfer, Urgency urgency, nanotime now, optional<timespan>& retry_delay) FO_TSA_REQUIRES(_locker);
    timespan GetRateDelay(nanotime now) FO_TSA_REQUIRES(_locker);
    void AdjustWindow(Transfer& transfer, uint64_t received_bytes, nanotime now) const FO_TSA_REQUIRES(_locker);

    ptr<const ServerNetworkSettings> _settings;
    vector<unique_ptr<ResourcePackSource>> _packs {};
    vector<Resource> _resources {}; // In the order of their digests, which is how clients number them
    uint64_t _fingerprint {};
    unordered_map<string, uint32_t> _paths {};
    unordered_map<string, vector<uint32_t>> _owners {};

    mutable mutex _locker {};
    map<ident_t, PlayerDelivery> _players FO_TSA_GUARDED_BY(_locker) {};
    ident_t _lastServedPlayer FO_TSA_GUARDED_BY(_locker) {};
    nanotime _rateTime FO_TSA_GUARDED_BY(_locker) {};
    int64_t _rateBudget FO_TSA_GUARDED_BY(_locker) {};
    uint64_t _sentBytes FO_TSA_GUARDED_BY(_locker) {};
    uint64_t _sentResources FO_TSA_GUARDED_BY(_locker) {};

    std::atomic_bool _stopped {};
    std::atomic_bool _pumpRequested {};
    nanotime _scheduledPumpTime {}; // Touched by the thread below alone
    work_thread _thread {"ResourceDelivery"}; // The last member: it ends before anything it uses
};

FO_END_NAMESPACE
