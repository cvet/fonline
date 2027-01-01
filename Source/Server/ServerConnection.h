// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "ContentUpdater.h"
#include "LinkDelay.h"
#include "NetBuffer.h"
#include "NetworkServer.h"
#include "RpcRuntimeTracker.h"
#include "SecureChannel.h"

FO_BEGIN_NAMESPACE

// Why a connection was closed. Recorded on the connection itself so the reason outlives the code path
// that ended it and is still readable while scripts run their logout handlers
///@ ExportEnum
enum class DisconnectReason : uint8_t
{
    None = 0, // Indicates that the connection has not recorded a close cause
    ClientClosed = 1, // Indicates that the transport reported the peer disappearing; voluntary quit and network loss are indistinguishable
    InactivityTimeout = 2, // Indicates that no inbound message arrived before the configured inactivity deadline
    PingTimeout = 3, // Indicates that the peer did not answer the previous server ping
    LoginTimeout = 4, // Indicates that a pre-login connection exceeded its handshake or login deadline
    ProtocolError = 5, // Indicates malformed or unexpected protocol data, output that the server could not build or hand over, or failed connection publication
    UpdaterError = 6, // Indicates that the client requested an invalid updater file or range
    ServerShutdown = 7, // Indicates an orderly server shutdown
    ScriptRequest = 8, // Indicates that server script called Player.HardDisconnect()
    LoginFailed = 9, // Indicates that login was rolled back after a server-side failure
    ReplacedByReconnect = 10, // Indicates that a new login for the same account replaced this session
    RpcRuntimeLimit = 11, // Indicates that an inbound RPC or ready input queue exceeded its configured runtime limit
};

auto GetDisconnectReasonName(DisconnectReason reason) noexcept -> string_view;

class ScriptCallCompletion;

class ServerConnection final
{
public:
    // Pings and time syncs share the pre-login queue with updater responses, so the ceiling leaves them room
    static constexpr size_t UPDATE_OUTPUT_CONTROL_RESERVE {1024};
    // The first updater response of a connection probes the link; the size limit never drops below it
    static constexpr uint64_t UPDATE_PORTION_PROBE_SIZE {16 * 1024};

    class RuntimeState;

    struct InboundCall
    {
        bool Accepted {true};
        shared_ptr<ScriptCallCompletion> Completion {};
    };

    using DataArrivedCallback = copyable_function<void()>;

    class FO_TSA_SCOPED_CAPABILITY OutBufAccessor
    {
    public:
        explicit OutBufAccessor(ptr<ServerConnection> owner, optional<NetMessage> msg) FO_TSA_ACQUIRE(owner->_outBufLocker);
        OutBufAccessor() = delete;
        OutBufAccessor(const OutBufAccessor&) = delete;
        OutBufAccessor(OutBufAccessor&&) noexcept FO_TSA_NO_ANALYSIS = default;
        auto operator=(const OutBufAccessor&) = delete;
        auto operator=(OutBufAccessor&&) noexcept = delete;
        ~OutBufAccessor() noexcept(false) FO_TSA_RELEASE();
        auto operator->() noexcept -> ptr<NetOutBuffer> { return _outBuf; }
        auto operator*() noexcept -> NetOutBuffer& { return *_outBuf; }

    private:
        ptr<ServerConnection> _owner;
        nptr<NetOutBuffer> _outBuf {};
        optional<NetMessage> _msg {};
        stack_unwind_detector _isStackUnwinding {};
    };

    class FO_TSA_SCOPED_CAPABILITY InBufAccessor
    {
    public:
        explicit InBufAccessor(ptr<ServerConnection> owner) FO_TSA_ACQUIRE(owner->_inBufLocker);
        InBufAccessor() = delete;
        InBufAccessor(const InBufAccessor&) = delete;
        InBufAccessor(InBufAccessor&&) noexcept FO_TSA_NO_ANALYSIS = default;
        auto operator=(const InBufAccessor&) = delete;
        auto operator=(InBufAccessor&&) noexcept = delete;
        ~InBufAccessor() FO_TSA_RELEASE();
        auto operator->() noexcept -> ptr<NetInBuffer> { return _inBuf; }
        auto operator*() noexcept -> NetInBuffer& { return *_inBuf; }
        void Lock() FO_TSA_ACQUIRE();
        void Unlock() noexcept FO_TSA_RELEASE();

    private:
        ptr<ServerConnection> _owner;
        nptr<NetInBuffer> _inBuf {};
    };

    struct Diagnostics
    {
        bool HandshakeComplete {};
        nanotime LastActivityTime {};
        nanotime LastLoginProgressTime {};
        bool PingAnswerReceived {true};
        timespan RoundTrip {};
        int32_t PendingUpdateFileIndex {-1};
        int32_t PendingUpdateFilePortion {};
        size_t PendingRemoteCalls {};
        size_t BufferedInputBytes {};
        size_t InputArrivalSegments {};
        uint64_t RuntimeWarnings {};
        uint64_t RuntimeDisconnects {};
        size_t AbandonedRemoteCalls {};
    };

    struct UpdateFilePortion
    {
        size_t Offset {};
        size_t Size {};
    };

    ServerConnection() = delete;
    explicit ServerConnection(ptr<ServerNetworkSettings> settings, shared_ptr<NetworkServerConnection> net_connection, const SecureChannelIdentity& channel_identity);
    ServerConnection(const ServerConnection&) = delete;
    ServerConnection(ServerConnection&&) noexcept = delete;
    auto operator=(const ServerConnection&) = delete;
    auto operator=(ServerConnection&&) noexcept = delete;
    ~ServerConnection();

    [[nodiscard]] auto GetHost() const noexcept -> string_view;
    [[nodiscard]] auto GetPort() const noexcept -> uint16_t;
    [[nodiscard]] auto IsHardDisconnected() const noexcept -> bool;
    [[nodiscard]] auto IsGracefulDisconnected() const noexcept -> bool;
    [[nodiscard]] auto IsInputRejected() const noexcept -> bool;
    [[nodiscard]] auto GetDisconnectReason() const noexcept -> DisconnectReason;
    [[nodiscard]] auto GetDiagnostics() const -> Diagnostics;
    [[nodiscard]] auto GetRuntimeState() const -> shared_ptr<RuntimeState>;
    [[nodiscard]] auto IsHandshakeComplete() const noexcept -> bool;
    [[nodiscard]] auto IsHandshakeTimedOut(nanotime time) const noexcept -> bool;
    [[nodiscard]] auto IsInactive(nanotime time) const noexcept -> bool;
    [[nodiscard]] auto IsLoginTimedOut(nanotime time) const noexcept -> bool;
    [[nodiscard]] auto NeedPing(nanotime time) const noexcept -> bool;
    [[nodiscard]] auto NeedsPingWatchdog() const noexcept -> bool;
    [[nodiscard]] auto HasPendingPing() const noexcept -> bool;
    [[nodiscard]] auto IsUpdateDelivering(nanotime time) const noexcept -> bool;
    [[nodiscard]] auto GetRoundTrip() const noexcept -> timespan;
    [[nodiscard]] auto GetUpdateFileTransferIndex() const noexcept -> optional<size_t>;
    [[nodiscard]] auto GetContentUpdateFeedbackSessionId() const noexcept -> uint64_t { return _contentUpdateSourceReportReplayGuard.GetSessionId(); }
    [[nodiscard]] auto IsHashKnownByPeer(hstring::hash_t hash) -> bool;

    auto BeginRemoteCall(hstring name, ident_t caller_id) -> InboundCall;
    static auto GetRuntimeDisconnectReason(ptr<const RuntimeState> state) -> DisconnectReason;
    static auto GetRuntimeDiagnostics(ptr<const RuntimeState> state) -> Diagnostics;
    static auto IsRuntimeStateActive(ptr<const RuntimeState> state) -> bool;
    static void CheckRuntimeState(ptr<RuntimeState> state, nanotime now);

    void SetDataArrivedCallback(FO_LTA_NO_SCRIPTS DataArrivedCallback callback);
    void SetHashDelivery(unique_ptr<NetHashDelivery> hash_delivery);
    void SetTextDelivery(unique_ptr<NetTextDelivery> text_delivery);
    void MarkHandshakeComplete() noexcept;
    void EnsureActivityTime(nanotime time) noexcept;
    void RegisterActivity(nanotime time) noexcept;
    void RegisterLoginProgress(nanotime time) noexcept;
    void RegisterPingRequest(nanotime time) noexcept;
    void RegisterPingAnswer(nanotime time) noexcept;
    // Every applied language change sends the client all texts it was delivered again, so a few apply a minute;
    // a request over that waits for the next window, and a later request replaces the waiting one
    void RequestLanguage(string_view lang_name);
    auto TakeLanguageChange(nanotime time) -> optional<string>;
    auto TryRegisterHashReportLog() noexcept -> bool;
    // Called for every message before it is handled
    void RegisterMessage(nanotime time);
    // A client message stamped with the client's clock: how much later than the link usually takes it arrived, as far as
    // a recent silence of the connection accounts for it
    auto RegisterSenderTime(int64_t sender_ms, nanotime receive_time) -> timespan;
    // One recent silence accounts for a few messages that tell the given time anew, see LinkSilenceTracker
    auto TakeBurstPart(timespan late_time) noexcept -> bool;
    void RegisterUpdateFileProgress(uint32_t file_index, uint64_t offset, uint64_t size, nanotime time);
    // A ping queued behind an updater response must still be answered in time, so the response is sized to the link
    auto TakeUpdatePortionSize(uint64_t requested_size, uint64_t max_portion_size, nanotime time) -> uint64_t;
    void BeginUpdateFileTransfer(size_t file_index) noexcept;
    void SetContentUpdateFeedbackSessionId(uint64_t session_id);
    auto ConsumeContentUpdateSourceReportToken(const ContentUpdateSourceReportToken& token) -> bool;
    auto PullUpdateFilePortion(size_t file_size, size_t max_portion_size) -> UpdateFilePortion;
    auto QueueUpdateFileData(const_span<uint8_t> update_data, size_t max_portion_size) -> bool;
    void ClearUpdateOutputLimit();

    // These factories deliberately return a guard that still holds the buffer lock (released when the caller's
    // accessor leaves scope); TSA cannot express "returns holding a lock", so the trivial bodies are exempt
    OutBufAccessor WriteMsg(NetMessage msg) FO_TSA_NO_ANALYSIS { return OutBufAccessor(make_ptr(this), msg); }
    OutBufAccessor WriteBuf() FO_TSA_NO_ANALYSIS { return OutBufAccessor(make_ptr(this), std::nullopt); }
    InBufAccessor ReadBuf() FO_TSA_NO_ANALYSIS { return InBufAccessor(make_ptr(this)); }

    void HardDisconnect(DisconnectReason reason);
    void GracefulDisconnect();

private:
    struct ActivityState
    {
        bool HandshakeComplete {};
        nanotime ConnectionStartTime {};
        nanotime NextPingTime {};
        bool PingAnswerReceived {true};
        nanotime PingRequestTime {};
        timespan RoundTrip {};
        nanotime LastActivityTime {};
        nanotime LastLoginProgressTime {};
        string Language {};
        optional<string> RequestedLanguage {};
        nanotime LanguageChangeWindowStart {};
        int32_t LanguageChanges {};
    };

    struct UpdateFileTransferState
    {
        optional<size_t> PendingFileIndex {};
        size_t PortionIndex {};
        // Disjoint served byte ranges per update file, keyed by begin offset with the end as value
        map<uint32_t, map<uint64_t, uint64_t>> ServedRanges {};
        int32_t ServedRangeCount {};
        uint64_t PortionSizeLimit {};
        // The latest response; the client asks for more only after it has arrived
        uint64_t SentPortionSize {};
        nanotime SentPortionTime {};
    };

    void StartAsyncSend();
    auto AsyncSendData() -> vector<uint8_t>;
    vector<uint8_t> MakeOutputBatch() FO_TSA_REQUIRES(_outBufLocker, _channelLocker);
    void AsyncReceiveData(const_span<uint8_t> buf);
    // Only latches the failure, also that of an output: the job that owns the connection disconnects
    void RejectInput(const std::exception& ex, bool report) noexcept;
    void RecordDisconnectReason(DisconnectReason reason) noexcept;
    void UpdateInputDiagnostics(size_t added_bytes = 0) FO_TSA_REQUIRES(_inBufLocker);

    const ptr<const ServerNetworkSettings> _settings;
    FO_LTA_ANY_THREAD shared_ptr<NetworkServerConnection> _netConnection;
    mutex _inBufLocker {};
    NetInBuffer _inBuf FO_TSA_GUARDED_BY(_inBufLocker);
    mutex _outBufLocker {};
    NetOutBuffer _outBuf FO_TSA_GUARDED_BY(_outBufLocker);
    optional<size_t> _updateOutputLimit FO_TSA_GUARDED_BY(_outBufLocker) {};
    stream_compressor _compressor FO_TSA_GUARDED_BY(_outBufLocker) {};
    vector<uint8_t> _compressedBuf FO_TSA_GUARDED_BY(_outBufLocker) {};
    bool _outputBroken FO_TSA_GUARDED_BY(_outBufLocker) {};
    // Taken inside either buffer lock and never around another, since the receive side decrypts under the input
    // lock while the send side seals under the output lock
    mutex _channelLocker {};
    SecureChannel _channel FO_TSA_GUARDED_BY(_channelLocker);
    vector<uint8_t> _channelPlaintext FO_TSA_GUARDED_BY(_inBufLocker) {};
    // A leaf lock: whoever holds the connection may ask, also without the lock of its player
    mutable mutex _activityLocker {};
    ActivityState _activity FO_TSA_GUARDED_BY(_activityLocker) {};
    LinkDelayEstimator _uplinkDelay FO_TSA_GUARDED_BY(_activityLocker);
    LinkSilenceTracker _uplinkSilence FO_TSA_GUARDED_BY(_activityLocker);
    UpdateFileTransferState _updateFileTransfer FO_TSA_GUARDED_BY(_activityLocker) {};
    ContentUpdateSourceReportReplayGuard _contentUpdateSourceReportReplayGuard {};
    FO_LTA_NO_SCRIPTS DataArrivedCallback _dataArrivedCallback FO_TSA_GUARDED_BY(_inBufLocker) {};
    std::atomic_bool _gracefulDisconnected {};
    std::atomic<bool> _inputRejected {};
    std::atomic<int32_t> _hashReportLogs {};
    FO_LTA_ANY_THREAD shared_ptr<RuntimeState> _runtimeState;
    size_t _accountedInputBytes FO_TSA_GUARDED_BY(_inBufLocker) {};
};

FO_END_NAMESPACE
