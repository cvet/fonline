// FOnline Engine
// SPDX-License-Identifier: MIT

#include "NetworkUdp.h"

FO_BEGIN_NAMESPACE

constexpr uint32_t UDP_PACKET_MAGIC {0x31445055};
constexpr uint16_t UDP_PACKET_VERSION {2};
constexpr size_t UDP_PACKET_HEADER_SIZE {sizeof(uint32_t) + sizeof(uint16_t) + sizeof(uint8_t) + sizeof(uint8_t) + sizeof(uint32_t) + sizeof(uint32_t) + sizeof(uint32_t) + sizeof(uint32_t) + sizeof(uint32_t) + sizeof(uint16_t) + sizeof(uint16_t)};

// Before the first round-trip sample a packet waits as long as RFC 6298 advises
constexpr timespan UDP_INITIAL_RESEND_TIMEOUT {std::chrono::seconds {1}};

static auto MakeRawPacket(UdpPacketType type, uint32_t session_id, uint32_t sequence, uint32_t ack_sequence, uint32_t ack_bits, uint32_t value, const_span<uint8_t> payload) -> vector<uint8_t>
{
    vector<uint8_t> data {};
    data.reserve(UDP_PACKET_HEADER_SIZE + payload.size());

    auto append_scalar {[&data](auto scalar) {
        static_assert(std::is_trivially_copyable_v<decltype(scalar)>);
        array<uint8_t, sizeof(scalar)> scalar_bytes {};
        auto source {make_ptr(&scalar).template reinterpret_as<const uint8_t>()};
        memory::copy(scalar_bytes.data(), source, sizeof(scalar));
        data.insert(data.end(), scalar_bytes.begin(), scalar_bytes.end());
    }};

    append_scalar(UDP_PACKET_MAGIC);
    append_scalar(UDP_PACKET_VERSION);
    append_scalar(static_cast<uint8_t>(type));
    append_scalar(static_cast<uint8_t>(payload.empty() ? 0U : 1U));
    append_scalar(session_id);
    append_scalar(sequence);
    append_scalar(ack_sequence);
    append_scalar(ack_bits);
    append_scalar(value);
    append_scalar(numeric_cast<uint16_t>(payload.size()));
    append_scalar(static_cast<uint16_t>(0U));
    data.insert(data.end(), payload.begin(), payload.end());

    return data;
}

UdpOrderedChannel::UdpOrderedChannel(UdpTransportOptions options) :
    _options {options}
{
    ValidateUdpTransportOptions(_options);

    _resendTimeout = GetInitialResendTimeout();
}

void UdpOrderedChannel::Reset() noexcept
{
    _sessionId = 0;
    _nextOutgoingSequence = 1;
    _nextIncomingSequence = 1;
    _ackBits = 0;
    _ackPending = false;
    _pendingBytes = 0;
    _pendingPackets.clear();
    _hasRoundTripSample = false;
    _smoothedRoundTrip = timespan::zero;
    _roundTripVariation = timespan::zero;
    _resendTimeout = GetInitialResendTimeout();
    _receivedPackets.clear();
    _readyData.clear();
}

void UdpOrderedChannel::SetSessionId(uint32_t session_id) noexcept
{
    _sessionId = session_id;
}

auto UdpOrderedChannel::GetSessionId() const noexcept -> uint32_t
{
    return _sessionId;
}

auto UdpOrderedChannel::HasSession() const noexcept -> bool
{
    return _sessionId != 0;
}

auto UdpOrderedChannel::HasReadyData() const noexcept -> bool
{
    return !_readyData.empty();
}

auto UdpOrderedChannel::CanAcceptPayload() const noexcept -> bool
{
    return _pendingBytes < _options.MaxPendingBytes;
}

auto UdpOrderedChannel::GetPendingBytes() const noexcept -> size_t
{
    return _pendingBytes;
}

auto UdpOrderedChannel::NeedSend(nanotime now) const noexcept -> bool
{
    if (_ackPending) {
        return true;
    }

    for (const auto& packet : _pendingPackets) {
        if (IsPacketResendDue(packet, now)) {
            return true;
        }
    }

    return false;
}

auto UdpOrderedChannel::PrepareOutput(const_span<uint8_t> new_data, vector<vector<uint8_t>>& packets, nanotime now) -> size_t
{
    FO_TRACE_ZONE(Network);

    size_t consumed {0};

    for (auto& packet : _pendingPackets) {
        if (IsPacketResendDue(packet, now)) {
            packet.LastSend = now;
            packet.SendCount++;
            EmitPendingPacket(packet, packets);
        }
    }

    uint32_t first_new_sequence {_nextOutgoingSequence};

    while (consumed < new_data.size() && _pendingBytes < _options.MaxPendingBytes) {
        size_t free_window {_options.MaxPendingBytes - _pendingBytes};
        auto chunk_size {std::min({new_data.size() - consumed, _options.MaxPayload, free_window})};

        if (chunk_size == 0) {
            break;
        }

        PendingPacket packet {};
        packet.Sequence = _nextOutgoingSequence;
        packet.Payload.assign(new_data.begin() + numeric_cast<ptrdiff_t>(consumed), new_data.begin() + numeric_cast<ptrdiff_t>(consumed) + numeric_cast<ptrdiff_t>(chunk_size));
        packet.LastSend = now;
        packet.SendCount = 1;
        EmitPendingPacket(packet, packets);
        _nextOutgoingSequence++;
        _pendingBytes += chunk_size;
        _pendingPackets.emplace_back(std::move(packet));
        consumed += chunk_size;
    }

    if (consumed != 0 && _options.Redundancy != 0) {
        QueueTailRedundancy(packets, first_new_sequence);
    }

    if (_ackPending && packets.empty()) {
        EmitAckPacket(packets);
    }

    if (!packets.empty()) {
        _ackPending = false;
    }

    return consumed;
}

void UdpOrderedChannel::HandleIncomingPayload(const UdpPacketInfo& packet, nanotime now)
{
    ApplyAcknowledgements(packet.AckSequence, packet.AckBits, now);

    if (packet.Type != UdpPacketType::Payload || packet.Payload.empty()) {
        return;
    }

    // Duplicate payloads still need acknowledgements so the sender can retire them.
    // KeepAlive acknowledgements must not arm another acknowledgement or peers will ping-pong forever
    _ackPending = true;

    if (packet.Sequence < _nextIncomingSequence) {
        return;
    }

    if (packet.Sequence == _nextIncomingSequence) {
        _readyData.insert(_readyData.end(), packet.Payload.begin(), packet.Payload.end());
        _nextIncomingSequence++;

        while (true) {
            auto it {_receivedPackets.find(_nextIncomingSequence)};

            if (it == _receivedPackets.end()) {
                break;
            }

            _readyData.insert(_readyData.end(), it->second.begin(), it->second.end());
            _receivedPackets.erase(it);
            _nextIncomingSequence++;
        }

        RebuildAckBits();
        return;
    }

    // Bound the reorder window so a missing in-order packet cannot grow _receivedPackets indefinitely.
    // The sender retransmits dropped payloads, preserving in-window reassembly
    if (_options.MaxReorderAhead != 0 && packet.Sequence - _nextIncomingSequence > _options.MaxReorderAhead) {
        return;
    }

    if (_receivedPackets.count(packet.Sequence) == 0) {
        _receivedPackets.emplace(packet.Sequence, vector<uint8_t>(packet.Payload.begin(), packet.Payload.end()));
        RebuildAckBits();
    }
}

auto UdpOrderedChannel::ExtractReadyData(vector<uint8_t>& data) -> size_t
{
    data.swap(_readyData);
    _readyData.clear();
    return data.size();
}

auto UdpOrderedChannel::MakeDisconnectPacket() const -> vector<uint8_t>
{
    return MakePacket(UdpPacketType::Disconnect, 0, {});
}

void UdpOrderedChannel::ApplyAcknowledgements(uint32_t ack_sequence, uint32_t ack_bits, nanotime now)
{
    optional<timespan> round_trip {};

    for (auto it {_pendingPackets.begin()}; it != _pendingPackets.end();) {
        if (IsPacketAcknowledged(it->Sequence, ack_sequence, ack_bits)) {
            FO_VERIFY_AND_THROW(_pendingBytes >= it->Payload.size(), "UDP ordered channel pending byte counter is smaller than an acknowledged packet payload", _pendingBytes, it->Payload.size(), it->Sequence, ack_sequence, ack_bits);

            // An acknowledged resent packet cannot tell which copy arrived (Karn's rule).
            // The newest packet sent once waited least for this cumulative acknowledgement
            if (it->SendCount == 1) {
                round_trip = now - it->LastSend;
            }

            _pendingBytes -= it->Payload.size();
            it = _pendingPackets.erase(it);
        }
        else {
            ++it;
        }
    }

    if (round_trip) {
        SampleRoundTrip(*round_trip);
    }
}

void UdpOrderedChannel::SampleRoundTrip(timespan round_trip) noexcept
{
    // A stall beyond the cap tells nothing finer about the link and must not overflow the smoothing
    int64_t sample {std::clamp(round_trip, timespan::zero, _options.MaxResendTimeout).nanoseconds()};

    // RFC 6298 smoothing with gains 1/8 for the round trip and 1/4 for its variation
    if (!_hasRoundTripSample) {
        _smoothedRoundTrip = timespan {sample};
        _roundTripVariation = timespan {sample / 2};
        _hasRoundTripSample = true;
    }
    else {
        int64_t deviation {std::abs(_smoothedRoundTrip.nanoseconds() - sample)};
        _roundTripVariation = timespan {(_roundTripVariation.nanoseconds() * 3 + deviation) / 4};
        _smoothedRoundTrip = timespan {(_smoothedRoundTrip.nanoseconds() * 7 + sample) / 8};
    }

    // The margin floor keeps a steady queue, whose variation decays, from timing out its own packets
    timespan margin {std::max(timespan {_roundTripVariation.nanoseconds() * 4}, _options.ResendMargin)};
    _resendTimeout = std::min(_smoothedRoundTrip + margin, _options.MaxResendTimeout);
}

void UdpOrderedChannel::EmitPendingPacket(const PendingPacket& packet, vector<vector<uint8_t>>& packets) const
{
    packets.emplace_back(MakePacket(UdpPacketType::Payload, packet.Sequence, packet.Payload));
}

void UdpOrderedChannel::EmitAckPacket(vector<vector<uint8_t>>& packets) const
{
    packets.emplace_back(MakePacket(UdpPacketType::KeepAlive, 0, {}));
}

void UdpOrderedChannel::RebuildAckBits() noexcept
{
    _ackBits = 0;

    for (const auto& [sequence, _] : _receivedPackets) {
        if (sequence <= _nextIncomingSequence) {
            continue;
        }

        auto diff {sequence - _nextIncomingSequence};

        if (diff < 32U) {
            _ackBits |= 1U << diff;
        }
    }
}

void UdpOrderedChannel::QueueTailRedundancy(vector<vector<uint8_t>>& packets, uint32_t first_new_sequence) const
{
    uint32_t resent {0};

    for (auto it {_pendingPackets.rbegin()}; it != _pendingPackets.rend() && resent < _options.Redundancy; ++it) {
        if (it->Sequence >= first_new_sequence) {
            continue;
        }

        EmitPendingPacket(*it, packets);
        resent++;
    }
}

auto UdpOrderedChannel::IsPacketAcknowledged(uint32_t sequence, uint32_t ack_sequence, uint32_t ack_bits) const noexcept -> bool
{
    if (sequence == 0) {
        return true;
    }

    if (sequence <= ack_sequence) {
        return true;
    }

    uint32_t diff {sequence - ack_sequence - 1};
    return diff < 32U && (ack_bits & (1U << diff)) != 0;
}

auto UdpOrderedChannel::IsPacketResendDue(const PendingPacket& packet, nanotime now) const noexcept -> bool
{
    if (packet.SendCount == 0) {
        return true;
    }

    timespan timeout {_resendTimeout};

    // Every resend of the same packet doubles its wait, so a stalled link is not flooded with its copies
    for (uint32_t resends {1}; resends < packet.SendCount && timeout < _options.MaxResendTimeout; resends++) {
        timeout = timeout + timeout;
    }

    return now - packet.LastSend >= std::min(timeout, _options.MaxResendTimeout);
}

auto UdpOrderedChannel::GetInitialResendTimeout() const noexcept -> timespan
{
    return std::clamp(UDP_INITIAL_RESEND_TIMEOUT, _options.ResendMargin, _options.MaxResendTimeout);
}

auto UdpOrderedChannel::MakePacket(UdpPacketType type, uint32_t sequence, const_span<uint8_t> payload, uint32_t value) const -> vector<uint8_t>
{
    return MakeRawPacket(type, _sessionId, sequence, _nextIncomingSequence != 0 ? _nextIncomingSequence - 1 : 0U, _ackBits, value, payload);
}

void ValidateUdpTransportOptions(const UdpTransportOptions& options)
{
    if (options.ResendMargin <= timespan::zero || options.MaxResendTimeout < options.ResendMargin) {
        throw NetworkUdpException("UDP resend margin must be positive and not exceed the maximum resend timeout", options.ResendMargin, options.MaxResendTimeout);
    }
}

auto MakeUdpConnectPacket(uint32_t client_salt, const_span<uint8_t> cookie) -> vector<uint8_t>
{
    FO_VERIFY_AND_THROW(cookie.empty() || cookie.size() == UDP_CONNECT_COOKIE_SIZE, "UDP connect cookie has an invalid size", cookie.size());

    return MakeRawPacket(UdpPacketType::Connect, 0, 0, 0, 0, client_salt, cookie);
}

auto MakeUdpChallengePacket(uint32_t client_salt, const_span<uint8_t> cookie) -> vector<uint8_t>
{
    FO_VERIFY_AND_THROW(cookie.size() == UDP_CONNECT_COOKIE_SIZE, "UDP challenge cookie has an invalid size", cookie.size());

    return MakeRawPacket(UdpPacketType::Challenge, 0, 0, 0, 0, client_salt, cookie);
}

auto MakeUdpAcceptPacket(uint32_t session_id, uint32_t client_salt) -> vector<uint8_t>
{
    return MakeRawPacket(UdpPacketType::Accept, session_id, 0, 0, 0, client_salt, {});
}

auto TryParseUdpPacket(const_span<uint8_t> data, UdpPacketInfo& packet) -> bool
{
    size_t pos {0};
    uint32_t magic {0};
    uint16_t version {0};
    uint8_t type {0};
    uint8_t flags {0};
    uint16_t payload_size {0};
    uint16_t reserved {0};

    auto read_scalar {[&data, &pos](auto& scalar) {
        using ScalarType = std::remove_reference_t<decltype(scalar)>;
        static_assert(std::is_trivially_copyable_v<ScalarType>);

        if (pos + sizeof(ScalarType) > data.size()) {
            return false;
        }

        auto scalar_ptr {make_ptr(&scalar)};
        auto target {scalar_ptr.template reinterpret_as<uint8_t>()};
        auto source {make_ptr(data.data() + pos)};
        memory::copy(target, source, sizeof(ScalarType));
        pos += sizeof(ScalarType);
        return true;
    }};

    if (!read_scalar(magic) || magic != UDP_PACKET_MAGIC) {
        return false;
    }

    if (!read_scalar(version) || version != UDP_PACKET_VERSION) {
        return false;
    }

    if (!read_scalar(type) || !read_scalar(flags)) {
        return false;
    }

    switch (type) {
    case static_cast<uint8_t>(UdpPacketType::Connect):
    case static_cast<uint8_t>(UdpPacketType::Accept):
    case static_cast<uint8_t>(UdpPacketType::Payload):
    case static_cast<uint8_t>(UdpPacketType::KeepAlive):
    case static_cast<uint8_t>(UdpPacketType::Disconnect):
    case static_cast<uint8_t>(UdpPacketType::Challenge):
        break;
    default:
        return false;
    }

    if (!read_scalar(packet.SessionId) || !read_scalar(packet.Sequence) || //
        !read_scalar(packet.AckSequence) || !read_scalar(packet.AckBits) || //
        !read_scalar(packet.Value) || !read_scalar(payload_size) || !read_scalar(reserved)) {
        return false;
    }

    if (pos + payload_size != data.size()) {
        return false;
    }

    if ((flags & uint8_t {0xFE}) != 0 || reserved != 0) {
        return false;
    }

    bool payload_flag_set {(flags & 0x01) != 0};

    if (payload_flag_set != (payload_size != 0)) {
        return false;
    }

    packet.Type = static_cast<UdpPacketType>(type);

    if (payload_size == 0) {
        packet.Payload = {};
    }
    else {
        FO_STRONG_ASSERT(pos < data.size(), "UDP buffer offset is past the end of the data");
        auto payload_begin {make_ptr(data.data() + pos)};
        packet.Payload = {payload_begin.get(), payload_size};
    }

    if (packet.Type == UdpPacketType::Connect) {
        return packet.SessionId == 0 && packet.Sequence == 0 && packet.AckSequence == 0 && packet.AckBits == 0 && (packet.Payload.empty() || packet.Payload.size() == UDP_CONNECT_COOKIE_SIZE);
    }

    if (packet.Type == UdpPacketType::Challenge) {
        return packet.SessionId == 0 && packet.Sequence == 0 && packet.AckSequence == 0 && packet.AckBits == 0 && packet.Payload.size() == UDP_CONNECT_COOKIE_SIZE;
    }

    if (packet.Type == UdpPacketType::Accept) {
        return packet.SessionId != 0 && packet.Sequence == 0 && packet.AckSequence == 0 && packet.AckBits == 0 && packet.Payload.empty();
    }

    return true;
}

FO_END_NAMESPACE
