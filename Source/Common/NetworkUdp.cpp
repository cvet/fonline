// FOnline Engine
// SPDX-License-Identifier: MIT

#include "NetworkUdp.h"

FO_BEGIN_NAMESPACE

constexpr uint32_t UDP_PACKET_MAGIC {0x31445055};
constexpr uint16_t UDP_PACKET_VERSION {2};
constexpr size_t UDP_PACKET_HEADER_SIZE {sizeof(uint32_t) + sizeof(uint16_t) + sizeof(uint8_t) + sizeof(uint8_t) + sizeof(uint32_t) + sizeof(uint32_t) + sizeof(uint32_t) + sizeof(uint32_t) + sizeof(uint32_t) + sizeof(uint16_t) + sizeof(uint16_t)};

// Before the first round-trip sample a packet waits as long as RFC 6298 advises
constexpr timespan UDP_INITIAL_RESEND_TIMEOUT {std::chrono::seconds {1}};

constexpr uint32_t UDP_HEADER_ACK_BITS {32};
constexpr size_t UDP_MORE_ACK_BYTES {256}; // Covers 2048 packets past the header bits

// A packet counts as lost once this many later sends have arrived, which leaves room for reordering on the way
constexpr uint64_t UDP_REORDER_TOLERANCE {3};

constexpr size_t UDP_WINDOW_INITIAL_BYTES {64 * 1024};
constexpr size_t UDP_WINDOW_MIN_BYTES {16 * 1024};

// Random loss of a radio link stays under this share, while an overfilled queue drops more of the excess
constexpr size_t UDP_LOSS_SHARE_DIVISOR {10};
constexpr size_t UDP_LOSS_MIN_PACKETS {3};

// The window stops growing at the first delay and shrinks at the second one, which also keeps the ping playable
constexpr timespan UDP_QUEUE_DELAY_TARGET {std::chrono::milliseconds {40}};
constexpr timespan UDP_QUEUE_DELAY_LIMIT {std::chrono::milliseconds {80}};
constexpr timespan UDP_BASE_ROUND_TRIP_LIFETIME {std::chrono::seconds {10}};

// Sends spread over the round trip, so a window does not arrive as one burst that overflows the receiver's socket
constexpr float64_t UDP_SEND_BURST_BYTES {32.0 * 1024.0};
constexpr float64_t UDP_SEND_BURST_SECONDS {0.02};
constexpr float64_t UDP_PROBING_SEND_GAIN {2.0};
constexpr float64_t UDP_STEADY_SEND_GAIN {1.25};
constexpr float64_t UDP_ASSUMED_ROUND_TRIP_SECONDS {0.1};
constexpr float64_t UDP_MIN_ROUND_TRIP_SECONDS {0.001};

// A peer that reports only the header bits also reads through a default 64 KiB socket buffer once per frame
constexpr float64_t UDP_SHORT_REPORT_BURST_BYTES {32.0 * 1024.0};
constexpr float64_t UDP_SHORT_REPORT_SEND_RATE {2.5 * 1024.0 * 1024.0};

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

UdpSendWindow::UdpSendWindow(size_t max_bytes) noexcept :
    _maxBytes {max_bytes}
{
    Reset();
}

void UdpSendWindow::Reset() noexcept
{
    _bytes = std::min(UDP_WINDOW_INITIAL_BYTES, _maxBytes);
    _probing = true;
    _limited = false;
    _settling = false;
    _deliveredBytes = 0;
    _lostBytes = 0;
    _lostPackets = 0;
    _roundTripFloor.reset();
    _baseRoundTrip.reset();
    _previousBaseRoundTrip.reset();
    _baseRoundTripTime = nanotime::zero;
}

void UdpSendWindow::RegisterDelivery(size_t bytes) noexcept
{
    _deliveredBytes += bytes;
}

void UdpSendWindow::RegisterLoss(size_t bytes) noexcept
{
    _lostBytes += bytes;
    _lostPackets++;
}

void UdpSendWindow::RegisterRoundTrip(timespan round_trip, nanotime now) noexcept
{
    _roundTripFloor = _roundTripFloor ? std::min(*_roundTripFloor, round_trip) : round_trip;

    // The base expires in two halves, so a link whose path grew longer is not taken for a queued one forever
    if (!_baseRoundTrip || now - _baseRoundTripTime >= UDP_BASE_ROUND_TRIP_LIFETIME) {
        _previousBaseRoundTrip = _baseRoundTrip;
        _baseRoundTrip = round_trip;
        _baseRoundTripTime = now;
    }
    else {
        _baseRoundTrip = std::min(*_baseRoundTrip, round_trip);
    }
}

void UdpSendWindow::RegisterLimit() noexcept
{
    _limited = true;
}

void UdpSendWindow::FinishRound() noexcept
{
    bool settling {std::exchange(_settling, false)};
    bool limited {std::exchange(_limited, false)};
    size_t delivered_bytes {std::exchange(_deliveredBytes, 0)};
    size_t lost_bytes {std::exchange(_lostBytes, 0)};
    size_t lost_packets {std::exchange(_lostPackets, 0)};
    optional<timespan> round_trip_floor {std::exchange(_roundTripFloor, std::nullopt)};

    // The round after a cut still reports packets of the wider window
    if (settling) {
        return;
    }

    if (lost_packets >= UDP_LOSS_MIN_PACKETS && lost_bytes > (lost_bytes + delivered_bytes) / UDP_LOSS_SHARE_DIVISOR) {
        Shrink(7, 10);
        return;
    }

    if (round_trip_floor && _baseRoundTrip) {
        timespan base {_previousBaseRoundTrip ? std::min(*_baseRoundTrip, *_previousBaseRoundTrip) : *_baseRoundTrip};
        timespan queue_delay {*round_trip_floor - base};

        if (queue_delay > UDP_QUEUE_DELAY_LIMIT) {
            Shrink(17, 20);
            return;
        }
        if (queue_delay > UDP_QUEUE_DELAY_TARGET) {
            _probing = false;
            return;
        }
    }

    if (limited) {
        _bytes = std::min(_probing ? _bytes * 2 : _bytes + _bytes / 4, _maxBytes);
    }
}

void UdpSendWindow::HandleStall() noexcept
{
    // Packets of one stall time out in several passes, and no round ends until something arrives
    if (!_settling) {
        Shrink(1, 2);
    }
}

void UdpSendWindow::Shrink(size_t numerator, size_t denominator) noexcept
{
    _bytes = std::max(_bytes / denominator * numerator, std::min(UDP_WINDOW_MIN_BYTES, _maxBytes));
    _probing = false;
    _settling = true;
}

UdpOrderedChannel::UdpOrderedChannel(UdpTransportOptions options) :
    _options {options},
    _sendWindow {options.MaxPendingBytes}
{
    ValidateUdpTransportOptions(_options);

    _resendTimeout = GetInitialResendTimeout();
    _sendCredit = UDP_SEND_BURST_BYTES;
}

void UdpOrderedChannel::Reset() noexcept
{
    _sessionId = 0;
    _nextOutgoingSequence = 1;
    _nextIncomingSequence = 1;
    _ackBits = 0;
    _ackPending = false;
    _pendingBytes = 0;
    _inFlightBytes = 0;
    _lostPacketCount = 0;
    _pendingPackets.clear();
    _nextSendOrder = 1;
    _newestDeliveredOrder = 0;
    _roundEndOrder = 1;
    _reportedSequenceEnd = 0;
    _reportedGap = false;
    _peerReportsFully = false;
    _lastDeliveryTime = nanotime::zero;
    _sendWindow.Reset();
    _sendCredit = UDP_SEND_BURST_BYTES;
    _sendCreditTime = nanotime::zero;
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

auto UdpOrderedChannel::CanAcceptPayload(nanotime now) const noexcept -> bool
{
    return _pendingBytes < _options.MaxPendingBytes && CanSend(now);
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

    if (_lostPacketCount != 0 && CanSend(now)) {
        return true;
    }

    for (const auto& packet : _pendingPackets) {
        if (IsPacketExpired(packet, now)) {
            return true;
        }
    }

    return false;
}

auto UdpOrderedChannel::PrepareOutput(const_span<uint8_t> new_data, vector<vector<uint8_t>>& packets, nanotime now) -> size_t
{
    FO_TRACE_ZONE(Network);

    size_t consumed {0};

    _sendCredit = GetSendCredit(now);
    _sendCreditTime = now;

    ExpirePackets(now);

    if (_lostPacketCount != 0) {
        for (auto& packet : _pendingPackets) {
            if (!CanSend(now)) {
                break;
            }

            if (packet.Lost) {
                SendPacket(packet, packets, now);
            }
        }
    }

    uint32_t first_new_sequence {_nextOutgoingSequence};

    while (consumed < new_data.size() && CanAcceptPayload(now)) {
        size_t free_window {_options.MaxPendingBytes - _pendingBytes};
        auto chunk_size {std::min({new_data.size() - consumed, _options.MaxPayload, free_window})};

        if (chunk_size == 0) {
            break;
        }

        PendingPacket packet {};
        packet.Sequence = _nextOutgoingSequence;
        packet.Payload.assign(new_data.begin() + numeric_cast<ptrdiff_t>(consumed), new_data.begin() + numeric_cast<ptrdiff_t>(consumed) + numeric_cast<ptrdiff_t>(chunk_size));
        SendPacket(packet, packets, now);
        _nextOutgoingSequence++;
        _pendingBytes += chunk_size;
        _pendingPackets.emplace_back(std::move(packet));
        consumed += chunk_size;
    }

    if ((consumed < new_data.size() || _lostPacketCount != 0) && _inFlightBytes >= _sendWindow.GetBytes()) {
        _sendWindow.RegisterLimit();
    }

    // Copies spare a short message the resend timeout, while a stream held by the window reveals its losses itself
    if (consumed != 0 && consumed == new_data.size() && _options.Redundancy != 0) {
        QueueTailRedundancy(packets, first_new_sequence);
    }

    if (_ackPending) {
        vector<uint8_t> more_ack_bits {MakeMoreAckBits()};

        // An empty range still tells the peer that this side reports past the header bits
        if (packets.empty() || more_ack_bits.size() > 1 || more_ack_bits.front() != 0) {
            packets.emplace_back(MakePacket(UdpPacketType::KeepAlive, 0, more_ack_bits));
        }
    }

    if (!packets.empty()) {
        _ackPending = false;
    }

    return consumed;
}

void UdpOrderedChannel::HandleIncomingPayload(const UdpPacketInfo& packet, nanotime now)
{
    ApplyAcknowledgements(packet, now);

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

void UdpOrderedChannel::ApplyAcknowledgements(const UdpPacketInfo& packet, nanotime now)
{
    const_span<uint8_t> more_ack_bits {};

    if (packet.Type == UdpPacketType::KeepAlive) {
        more_ack_bits = packet.Payload;
        _peerReportsFully = _peerReportsFully || !more_ack_bits.empty();
    }

    optional<timespan> round_trip {};
    bool delivered {false};

    for (auto it {_pendingPackets.begin()}; it != _pendingPackets.end();) {
        if (IsPacketAcknowledged(it->Sequence, packet.AckSequence, packet.AckBits, more_ack_bits)) {
            FO_VERIFY_AND_THROW(_pendingBytes >= it->Payload.size(), "UDP ordered channel pending byte counter is smaller than an acknowledged packet payload", _pendingBytes, it->Payload.size(), it->Sequence, packet.AckSequence, packet.AckBits);

            // An acknowledged resent packet cannot tell which copy arrived (Karn's rule).
            // The newest packet sent once waited least for this cumulative acknowledgement
            if (it->SendCount == 1) {
                // A packet past the reported range may have arrived long before the gap ahead of it closed
                if (!_reportedGap || it->Sequence < _reportedSequenceEnd) {
                    round_trip = now - it->LastSend;
                }

                _newestDeliveredOrder = std::max(_newestDeliveredOrder, it->SendOrder);
            }
            else if (_hasRoundTripSample && now - it->LastSend >= timespan {_smoothedRoundTrip.nanoseconds() / 2}) {
                // The earlier copy would have been acknowledged long ago, so this one is the last copy sent
                _newestDeliveredOrder = std::max(_newestDeliveredOrder, it->SendOrder);
            }

            _sendWindow.RegisterDelivery(it->Payload.size());
            LeaveFlight(*it);

            if (it->Lost) {
                _lostPacketCount--;
            }

            _pendingBytes -= it->Payload.size();
            it = _pendingPackets.erase(it);
            delivered = true;
        }
        else {
            ++it;
        }
    }

    uint64_t reported_bits {uint64_t {UDP_HEADER_ACK_BITS} + more_ack_bits.size() * 8};
    _reportedSequenceEnd = std::max(_reportedSequenceEnd, uint64_t {packet.AckSequence} + reported_bits + 1);
    _reportedGap = packet.AckBits != 0;

    if (round_trip) {
        SampleRoundTrip(*round_trip);
        _sendWindow.RegisterRoundTrip(*round_trip, now);
    }

    if (delivered) {
        _lastDeliveryTime = now;
        DetectLosses();
    }

    if (_newestDeliveredOrder >= _roundEndOrder) {
        _roundEndOrder = _nextSendOrder;
        _sendWindow.FinishRound();
    }
}

void UdpOrderedChannel::DetectLosses()
{
    for (auto& packet : _pendingPackets) {
        if (!packet.Lost && IsPacketReported(packet) && packet.SendOrder + UDP_REORDER_TOLERANCE <= _newestDeliveredOrder) {
            MarkLost(packet);
        }
    }
}

void UdpOrderedChannel::ExpirePackets(nanotime now)
{
    size_t stalled_packets {0};

    for (auto& packet : _pendingPackets) {
        if (!IsPacketExpired(packet, now)) {
            continue;
        }

        // Nobody said yet that a packet past the reported range is missing, so its resend waits for the gap ahead to close
        if (!IsPacketReported(packet)) {
            LeaveFlight(packet);
            continue;
        }

        if (packet.LastSend >= _lastDeliveryTime) {
            stalled_packets++;
        }

        MarkLost(packet);
        packet.TimeoutCount++;
    }

    if (stalled_packets >= UDP_LOSS_MIN_PACKETS) {
        _sendWindow.HandleStall();
    }
}

void UdpOrderedChannel::MarkLost(PendingPacket& packet)
{
    LeaveFlight(packet);
    packet.Lost = true;
    _lostPacketCount++;
    _sendWindow.RegisterLoss(packet.Payload.size());
}

void UdpOrderedChannel::LeaveFlight(PendingPacket& packet)
{
    if (packet.InFlight) {
        FO_VERIFY_AND_THROW(_inFlightBytes >= packet.Payload.size(), "UDP ordered channel in-flight byte counter is smaller than a packet in flight", _inFlightBytes, packet.Payload.size(), packet.Sequence);

        _inFlightBytes -= packet.Payload.size();
        packet.InFlight = false;
    }
}

void UdpOrderedChannel::SendPacket(PendingPacket& packet, vector<vector<uint8_t>>& packets, nanotime now)
{
    EmitPendingPacket(packet, packets);

    if (packet.Lost) {
        packet.Lost = false;
        _lostPacketCount--;
    }

    packet.LastSend = now;
    packet.SendOrder = _nextSendOrder++;
    packet.SendCount++;
    packet.InFlight = true;
    _inFlightBytes += packet.Payload.size();
    _sendCredit -= numeric_cast<float64_t>(packet.Payload.size());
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

auto UdpOrderedChannel::MakeMoreAckBits() const -> vector<uint8_t>
{
    vector<uint8_t> bits {vector<uint8_t>(1, uint8_t {0})};
    size_t max_bytes {std::min(UDP_MORE_ACK_BYTES, _options.MaxPayload)};

    for (auto it {_receivedPackets.lower_bound(_nextIncomingSequence + UDP_HEADER_ACK_BITS)}; it != _receivedPackets.end(); ++it) {
        size_t bit {it->first - _nextIncomingSequence - UDP_HEADER_ACK_BITS};
        size_t byte_index {bit / 8};

        if (byte_index >= max_bytes) {
            break;
        }

        bits.resize(std::max(bits.size(), byte_index + 1));
        bits[byte_index] = numeric_cast<uint8_t>(bits[byte_index] | (1U << (bit % 8)));
    }

    return bits;
}

void UdpOrderedChannel::RebuildAckBits() noexcept
{
    _ackBits = 0;

    for (const auto& [sequence, _] : _receivedPackets) {
        if (sequence <= _nextIncomingSequence) {
            continue;
        }

        auto diff {sequence - _nextIncomingSequence};

        if (diff < UDP_HEADER_ACK_BITS) {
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

auto UdpOrderedChannel::IsPacketAcknowledged(uint32_t sequence, uint32_t ack_sequence, uint32_t ack_bits, const_span<uint8_t> more_ack_bits) const noexcept -> bool
{
    if (sequence == 0) {
        return true;
    }

    if (sequence <= ack_sequence) {
        return true;
    }

    uint32_t diff {sequence - ack_sequence - 1};

    if (diff < UDP_HEADER_ACK_BITS) {
        return (ack_bits & (1U << diff)) != 0;
    }

    size_t more_bit {diff - UDP_HEADER_ACK_BITS};
    size_t byte_index {more_bit / 8};
    return byte_index < more_ack_bits.size() && (more_ack_bits[byte_index] & (1U << (more_bit % 8))) != 0;
}

auto UdpOrderedChannel::IsPacketReported(const PendingPacket& packet) const noexcept -> bool
{
    // Before the first acknowledgement the header bits of a silent peer describe the start of the stream
    return packet.Sequence < std::max(_reportedSequenceEnd, uint64_t {UDP_HEADER_ACK_BITS} + 1);
}

auto UdpOrderedChannel::CanSend(nanotime now) const noexcept -> bool
{
    return _inFlightBytes < _sendWindow.GetBytes() && GetSendCredit(now) > 0.0;
}

auto UdpOrderedChannel::GetSendRate() const noexcept -> float64_t
{
    float64_t round_trip {_hasRoundTripSample ? std::max(_smoothedRoundTrip.to_ms<float64_t>() / 1000.0, UDP_MIN_ROUND_TRIP_SECONDS) : UDP_ASSUMED_ROUND_TRIP_SECONDS};
    float64_t gain {_sendWindow.IsProbing() ? UDP_PROBING_SEND_GAIN : UDP_STEADY_SEND_GAIN};
    float64_t rate {numeric_cast<float64_t>(_sendWindow.GetBytes()) * gain / round_trip};
    return _peerReportsFully ? rate : std::min(rate, UDP_SHORT_REPORT_SEND_RATE);
}

auto UdpOrderedChannel::GetSendCreditLimit() const noexcept -> float64_t
{
    return _peerReportsFully ? std::max(UDP_SEND_BURST_BYTES, GetSendRate() * UDP_SEND_BURST_SECONDS) : UDP_SHORT_REPORT_BURST_BYTES;
}

auto UdpOrderedChannel::GetSendCredit(nanotime now) const noexcept -> float64_t
{
    float64_t max_credit {GetSendCreditLimit()};

    if (_sendCreditTime == nanotime::zero || now <= _sendCreditTime) {
        return std::min(_sendCredit, max_credit);
    }

    return std::min(_sendCredit + GetSendRate() * (now - _sendCreditTime).to_ms<float64_t>() / 1000.0, max_credit);
}

auto UdpOrderedChannel::IsPacketExpired(const PendingPacket& packet, nanotime now) const noexcept -> bool
{
    if (IsPacketReported(packet)) {
        return !packet.Lost && IsPacketTimedOut(packet, now);
    }

    // After a round trip a packet no longer fills the link, whether it arrived or not
    return packet.InFlight && _hasRoundTripSample && now - packet.LastSend > _smoothedRoundTrip;
}

auto UdpOrderedChannel::IsPacketTimedOut(const PendingPacket& packet, nanotime now) const noexcept -> bool
{
    timespan timeout {_resendTimeout};

    // Every timeout of the same packet doubles its wait, so a stalled link is not flooded with its copies
    for (uint32_t timeouts {0}; timeouts < packet.TimeoutCount && timeout < _options.MaxResendTimeout; timeouts++) {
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
