// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(NetworkUdpException);

enum class UdpPacketType : uint8_t
{
    Connect = 1,
    Accept = 2,
    Payload = 3,
    KeepAlive = 4,
    Disconnect = 5,
    Challenge = 6,
};

constexpr size_t UDP_CONNECT_COOKIE_SIZE {16};

struct UdpTransportOptions
{
    size_t MaxPayload {};
    size_t MaxPendingBytes {}; // Ceiling of the unacknowledged bytes, under which the send window adapts to the link
    timespan ResendMargin {}; // Least wait beyond the smoothed round trip before a packet is resent
    timespan MaxResendTimeout {}; // Longest wait before a resend, also bounding the doubled waits of a packet resent again
    timespan ConnectRetry {};
    uint32_t Redundancy {};
    uint32_t MaxReorderAhead {}; // Max packets buffered ahead of the next expected sequence (0 = unlimited)
};

struct UdpPacketInfo
{
    UdpPacketType Type {};
    uint32_t SessionId {};
    uint32_t Sequence {};
    uint32_t AckSequence {};
    uint32_t AckBits {};
    uint32_t Value {};
    const_span<uint8_t> Payload {}; // Stream bytes, or in a KeepAlive the acknowledgement bits past the header ones
};

// Bounds the bytes in flight by the loss and the queueing delay observed over whole round trips
class UdpSendWindow final
{
public:
    explicit UdpSendWindow(size_t max_bytes) noexcept;
    UdpSendWindow(const UdpSendWindow&) = delete;
    UdpSendWindow(UdpSendWindow&&) noexcept = delete;
    auto operator=(const UdpSendWindow&) = delete;
    auto operator=(UdpSendWindow&&) noexcept = delete;
    ~UdpSendWindow() = default;

    [[nodiscard]] auto GetBytes() const noexcept -> size_t { return _bytes; }
    [[nodiscard]] auto IsProbing() const noexcept -> bool { return _probing; }

    void Reset() noexcept;
    void RegisterDelivery(size_t bytes) noexcept;
    void RegisterLoss(size_t bytes) noexcept;
    void RegisterRoundTrip(timespan round_trip, nanotime now) noexcept;
    void RegisterLimit() noexcept;
    void FinishRound() noexcept;
    void HandleStall() noexcept;

private:
    void Shrink(size_t numerator, size_t denominator) noexcept;

    size_t _maxBytes {};
    size_t _bytes {};
    bool _probing {true};
    bool _limited {};
    bool _settling {};
    size_t _deliveredBytes {};
    size_t _lostBytes {};
    size_t _lostPackets {};
    optional<timespan> _roundTripFloor {};
    optional<timespan> _baseRoundTrip {};
    optional<timespan> _previousBaseRoundTrip {};
    nanotime _baseRoundTripTime {};
};

class UdpOrderedChannel final
{
public:
    explicit UdpOrderedChannel(UdpTransportOptions options);
    UdpOrderedChannel(const UdpOrderedChannel&) = delete;
    UdpOrderedChannel(UdpOrderedChannel&&) noexcept = delete;
    auto operator=(const UdpOrderedChannel&) = delete;
    auto operator=(UdpOrderedChannel&&) noexcept = delete;
    ~UdpOrderedChannel() = default;

    [[nodiscard]] auto GetSessionId() const noexcept -> uint32_t;
    [[nodiscard]] auto HasSession() const noexcept -> bool;
    [[nodiscard]] auto HasReadyData() const noexcept -> bool;
    [[nodiscard]] auto CanAcceptPayload(nanotime now) const noexcept -> bool;
    [[nodiscard]] auto GetPendingBytes() const noexcept -> size_t;
    [[nodiscard]] auto NeedSend(nanotime now) const noexcept -> bool;

    void Reset() noexcept;
    void SetSessionId(uint32_t session_id) noexcept;
    auto PrepareOutput(const_span<uint8_t> new_data, vector<vector<uint8_t>>& packets, nanotime now) -> size_t;
    void HandleIncomingPayload(const UdpPacketInfo& packet, nanotime now);
    auto ExtractReadyData(vector<uint8_t>& data) -> size_t;
    auto MakeDisconnectPacket() const -> vector<uint8_t>;

private:
    struct PendingPacket
    {
        uint32_t Sequence {};
        vector<uint8_t> Payload {};
        nanotime LastSend {};
        uint64_t SendOrder {}; // Position of the last send among all sends of the channel
        uint32_t SendCount {};
        uint32_t TimeoutCount {};
        bool InFlight {};
        bool Lost {};
    };

    auto IsPacketAcknowledged(uint32_t sequence, uint32_t ack_sequence, uint32_t ack_bits, const_span<uint8_t> more_ack_bits) const noexcept -> bool;
    auto IsPacketReported(const PendingPacket& packet) const noexcept -> bool;
    auto IsPacketExpired(const PendingPacket& packet, nanotime now) const noexcept -> bool;
    auto IsPacketTimedOut(const PendingPacket& packet, nanotime now) const noexcept -> bool;
    auto CanSend(nanotime now) const noexcept -> bool;
    auto GetSendRate() const noexcept -> float64_t;
    auto GetSendCreditLimit() const noexcept -> float64_t;
    auto GetSendCredit(nanotime now) const noexcept -> float64_t;
    auto GetInitialResendTimeout() const noexcept -> timespan;
    auto MakePacket(UdpPacketType type, uint32_t sequence, const_span<uint8_t> payload, uint32_t value = 0) const -> vector<uint8_t>;

    void ApplyAcknowledgements(const UdpPacketInfo& packet, nanotime now);
    void SampleRoundTrip(timespan round_trip) noexcept;
    void DetectLosses();
    void ExpirePackets(nanotime now);
    void MarkLost(PendingPacket& packet);
    void LeaveFlight(PendingPacket& packet);
    void SendPacket(PendingPacket& packet, vector<vector<uint8_t>>& packets, nanotime now);
    void EmitPendingPacket(const PendingPacket& packet, vector<vector<uint8_t>>& packets) const;
    auto MakeMoreAckBits() const -> vector<uint8_t>;
    void RebuildAckBits() noexcept;
    void QueueTailRedundancy(vector<vector<uint8_t>>& packets, uint32_t first_new_sequence) const;

    UdpTransportOptions _options {};
    uint32_t _sessionId {};
    uint32_t _nextOutgoingSequence {1};
    uint32_t _nextIncomingSequence {1};
    uint32_t _ackBits {};
    bool _ackPending {};
    size_t _pendingBytes {};
    size_t _inFlightBytes {};
    size_t _lostPacketCount {};
    deque<PendingPacket> _pendingPackets {};
    uint64_t _nextSendOrder {1};
    uint64_t _newestDeliveredOrder {};
    uint64_t _roundEndOrder {1};
    uint64_t _reportedSequenceEnd {};
    bool _reportedGap {};
    bool _peerReportsFully {}; // The peer describes the whole window, not only the packets of the header bits
    nanotime _lastDeliveryTime {};
    UdpSendWindow _sendWindow;
    float64_t _sendCredit {};
    nanotime _sendCreditTime {};
    bool _hasRoundTripSample {};
    timespan _smoothedRoundTrip {};
    timespan _roundTripVariation {};
    timespan _resendTimeout {};
    map<uint32_t, vector<uint8_t>> _receivedPackets {};
    vector<uint8_t> _readyData {};
};

void ValidateUdpTransportOptions(const UdpTransportOptions& options);
auto MakeUdpConnectPacket(uint32_t client_salt, const_span<uint8_t> cookie = {}) -> vector<uint8_t>;
auto MakeUdpChallengePacket(uint32_t client_salt, const_span<uint8_t> cookie) -> vector<uint8_t>;
auto MakeUdpAcceptPacket(uint32_t session_id, uint32_t client_salt) -> vector<uint8_t>;
auto TryParseUdpPacket(const_span<uint8_t> data, UdpPacketInfo& packet) -> bool;

FO_END_NAMESPACE
