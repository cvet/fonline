// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "NetworkUdp.h"

FO_BEGIN_NAMESPACE

namespace
{
    auto MakeOptions(size_t max_payload = 64, size_t max_pending = 1024, uint32_t resend_margin_ms = 100, uint32_t connect_retry_ms = 200, uint32_t redundancy = 0, uint32_t max_resend_ms = 2000) -> UdpTransportOptions
    {
        UdpTransportOptions options {};
        options.MaxPayload = max_payload;
        options.MaxPendingBytes = max_pending;
        options.ResendMargin = std::chrono::milliseconds {resend_margin_ms};
        options.MaxResendTimeout = std::chrono::milliseconds {max_resend_ms};
        options.ConnectRetry = std::chrono::milliseconds {connect_retry_ms};
        options.Redundancy = redundancy;
        return options;
    }

    auto Bytes(string_view s) -> vector<uint8_t>
    {
        return vector<uint8_t>(reinterpret_cast<const uint8_t*>(s.data()), reinterpret_cast<const uint8_t*>(s.data()) + s.size());
    }

    auto BytesEq(const vector<uint8_t>& data, string_view s) -> bool
    {
        return data.size() == s.size() && std::equal(data.begin(), data.end(), reinterpret_cast<const uint8_t*>(s.data()));
    }

    auto BytesTail(const vector<uint8_t>& data, size_t offset) -> const_span<uint8_t>
    {
        FO_VERIFY_AND_THROW(offset <= data.size(), "Tail offset past end of buffer");

        size_t size {data.size() - offset};

        if (size == 0) {
            return {};
        }

        return {&data[offset], size};
    }

    auto FeedAll(const vector<vector<uint8_t>>& wire, UdpOrderedChannel& receiver, nanotime now) -> int32_t
    {
        int32_t parsed {0};

        for (const auto& packet : wire) {
            UdpPacketInfo info {};

            if (TryParseUdpPacket(packet, info)) {
                receiver.HandleIncomingPayload(info, now);
                parsed++;
            }
        }

        return parsed;
    }

    auto BumpTime(nanotime base, int64_t ms) -> nanotime
    {
        return base + std::chrono::milliseconds {ms};
    }

    // Delivers one fresh payload and returns its acknowledgement to the sender after the given round trip
    void ExchangeOnce(UdpOrderedChannel& sender, UdpOrderedChannel& receiver, nanotime send_time, int64_t round_trip_ms)
    {
        auto payload {Bytes("ping")};
        vector<vector<uint8_t>> wire {};
        REQUIRE(sender.PrepareOutput(payload, wire, send_time) == payload.size());
        REQUIRE(FeedAll(wire, receiver, send_time) == 1);

        vector<vector<uint8_t>> ack_wire {};
        receiver.PrepareOutput({}, ack_wire, send_time);
        REQUIRE(FeedAll(ack_wire, sender, BumpTime(send_time, round_trip_ms)) == 1);

        vector<uint8_t> ready {};
        REQUIRE(receiver.ExtractReadyData(ready) == payload.size());
    }

    void SendLost(UdpOrderedChannel& sender, nanotime send_time)
    {
        auto payload {Bytes("lost")};
        vector<vector<uint8_t>> wire {};
        REQUIRE(sender.PrepareOutput(payload, wire, send_time) == payload.size());
        REQUIRE(wire.size() == 1);
    }

    void CheckResendDueAt(const UdpOrderedChannel& sender, nanotime send_time, int64_t timeout_ms)
    {
        CHECK_FALSE(sender.NeedSend(BumpTime(send_time, timeout_ms - 1)));
        CHECK(sender.NeedSend(BumpTime(send_time, timeout_ms)));
    }

    struct SimulatedLink
    {
        int64_t RoundTripMs {};
        int32_t LossPercent {};
        size_t BytesPerMs {}; // Bottleneck rate toward the receiver
        size_t QueueBytes {}; // Packets beyond this backlog at the bottleneck are dropped
        size_t ReceiverSocketBytes {}; // Packets beyond this backlog between receiver frames are dropped
        int64_t ReceiverFrameMs {};
        bool ShortAcks {}; // The receiver reports only the acknowledgements of the packet header, like an older build
    };

    struct TransferResult
    {
        int64_t TimeMs {};
        size_t SentPackets {};
        size_t NeededPackets {};
        int64_t KilobytesPerSecond {};
    };

    // Sends one bulk stream over a link with a bottleneck queue, random loss and a receiver that reads once per frame
    auto RunBulkTransfer(const UdpTransportOptions& options, const SimulatedLink& link, size_t data_size) -> TransferResult
    {
        constexpr int64_t sender_tick_ms {16};
        constexpr int64_t time_limit_ms {600000};
        constexpr size_t wire_overhead {60};

        nanotime base_time {nanotime(int64_t {1})};
        random_generator random {12345};
        UdpOrderedChannel sender {options};
        UdpOrderedChannel receiver {options};
        vector<uint8_t> data {};
        data.resize(data_size);

        for (size_t i {0}; i != data.size(); i++) {
            data[i] = numeric_cast<uint8_t>(i % 251);
        }

        deque<pair<int64_t, vector<uint8_t>>> forward_link {};
        deque<pair<int64_t, vector<uint8_t>>> backward_link {};
        deque<vector<uint8_t>> receiver_socket {};
        size_t receiver_socket_bytes {0};
        float64_t link_free_ms {0.0};
        size_t consumed {0};
        size_t received {0};
        bool intact {true};
        int64_t last_sender_tick {-sender_tick_ms};
        TransferResult result {};
        result.NeededPackets = (data_size + options.MaxPayload - 1) / options.MaxPayload;

        int64_t now_ms {0};

        for (; received != data_size && now_ms != time_limit_ms; now_ms++) {
            nanotime now {BumpTime(base_time, now_ms)};

            while (!forward_link.empty() && forward_link.front().first <= now_ms) {
                vector<uint8_t> packet {std::move(forward_link.front().second)};
                forward_link.pop_front();

                if (receiver_socket_bytes + packet.size() <= link.ReceiverSocketBytes) {
                    receiver_socket_bytes += packet.size();
                    receiver_socket.emplace_back(std::move(packet));
                }
            }

            if (now_ms % link.ReceiverFrameMs == 0) {
                for (const auto& packet : receiver_socket) {
                    UdpPacketInfo info {};
                    REQUIRE(TryParseUdpPacket(packet, info));
                    receiver.HandleIncomingPayload(info, now);
                }

                receiver_socket.clear();
                receiver_socket_bytes = 0;

                vector<vector<uint8_t>> acks {};
                receiver.PrepareOutput({}, acks, now);

                for (auto& ack : acks) {
                    if (random.next_between(0, 99) >= link.LossPercent) {
                        backward_link.emplace_back(now_ms + link.RoundTripMs / 2, std::move(ack));
                    }
                }

                vector<uint8_t> ready {};
                receiver.ExtractReadyData(ready);

                for (uint8_t value : ready) {
                    intact = intact && value == numeric_cast<uint8_t>(received % 251);
                    received++;
                }
            }

            bool sender_woken {false};

            while (!backward_link.empty() && backward_link.front().first <= now_ms) {
                UdpPacketInfo info {};
                REQUIRE(TryParseUdpPacket(backward_link.front().second, info));

                if (link.ShortAcks) {
                    info.Payload = {};
                }

                sender.HandleIncomingPayload(info, now);
                backward_link.pop_front();
                sender_woken = true;
            }

            if (sender_woken || now_ms - last_sender_tick >= sender_tick_ms) {
                last_sender_tick = now_ms;
                vector<vector<uint8_t>> packets {};

                if (consumed != data_size || sender.NeedSend(now)) {
                    consumed += sender.PrepareOutput(BytesTail(data, consumed), packets, now);
                }

                for (auto& packet : packets) {
                    result.SentPackets++;
                    float64_t backlog_ms {std::max(link_free_ms - numeric_cast<float64_t>(now_ms), 0.0)};

                    if (backlog_ms * numeric_cast<float64_t>(link.BytesPerMs) > numeric_cast<float64_t>(link.QueueBytes)) {
                        continue;
                    }

                    link_free_ms = std::max(link_free_ms, numeric_cast<float64_t>(now_ms)) + numeric_cast<float64_t>(packet.size() + wire_overhead) / numeric_cast<float64_t>(link.BytesPerMs);

                    if (random.next_between(0, 99) >= link.LossPercent) {
                        forward_link.emplace_back(iround<int64_t>(link_free_ms) + link.RoundTripMs / 2, std::move(packet));
                    }
                }
            }
        }

        CHECK(intact);
        CHECK(received == data_size);
        result.TimeMs = std::max(now_ms, int64_t {1});
        result.KilobytesPerSecond = numeric_cast<int64_t>(received) / result.TimeMs;
        return result;
    }
}

TEST_CASE("NetworkUdp::Packets")
{
    SECTION("ConnectAndAcceptRoundTrip")
    {
        auto connect {MakeUdpConnectPacket(0xDEADBEEFU)};
        UdpPacketInfo connect_info {};
        REQUIRE(TryParseUdpPacket(connect, connect_info));
        CHECK(connect_info.Type == UdpPacketType::Connect);
        CHECK(connect_info.SessionId == 0U);
        CHECK(connect_info.Value == 0xDEADBEEFU);
        CHECK(connect_info.Payload.empty());

        auto accept {MakeUdpAcceptPacket(0xCAFEBABEU, 0xDEADBEEFU)};
        UdpPacketInfo accept_info {};
        REQUIRE(TryParseUdpPacket(accept, accept_info));
        CHECK(accept_info.Type == UdpPacketType::Accept);
        CHECK(accept_info.SessionId == 0xCAFEBABEU);
        CHECK(accept_info.Value == 0xDEADBEEFU);
        CHECK(accept_info.Payload.empty());
    }

    SECTION("ChallengeAndCookieResponseRoundTrip")
    {
        array<uint8_t, UDP_CONNECT_COOKIE_SIZE> cookie {};

        for (size_t i {0}; i < cookie.size(); ++i) {
            cookie[i] = numeric_cast<uint8_t>(i + 1);
        }

        auto challenge {MakeUdpChallengePacket(0xDEADBEEFU, cookie)};
        UdpPacketInfo challenge_info {};
        REQUIRE(TryParseUdpPacket(challenge, challenge_info));
        CHECK(challenge_info.Type == UdpPacketType::Challenge);
        CHECK(challenge_info.SessionId == 0U);
        CHECK(challenge_info.Value == 0xDEADBEEFU);
        CHECK(std::equal(challenge_info.Payload.begin(), challenge_info.Payload.end(), cookie.begin(), cookie.end()));

        auto connect {MakeUdpConnectPacket(0xDEADBEEFU, challenge_info.Payload)};
        UdpPacketInfo connect_info {};
        REQUIRE(TryParseUdpPacket(connect, connect_info));
        CHECK(connect_info.Type == UdpPacketType::Connect);
        CHECK(connect_info.SessionId == 0U);
        CHECK(connect_info.Value == 0xDEADBEEFU);
        CHECK(std::equal(connect_info.Payload.begin(), connect_info.Payload.end(), cookie.begin(), cookie.end()));
    }

    SECTION("RejectsMalformedPackets")
    {
        UdpPacketInfo info {};

        // Empty
        CHECK_FALSE(TryParseUdpPacket({}, info));

        // Truncated header
        vector<uint8_t> tiny {vector<uint8_t>(4, 0xFF)};
        CHECK_FALSE(TryParseUdpPacket(tiny, info));

        // Bad magic
        auto pkt {MakeUdpConnectPacket(123)};
        pkt[0] ^= 0xFF;
        CHECK_FALSE(TryParseUdpPacket(pkt, info));

        // Trailing junk after declared payload
        auto good {MakeUdpAcceptPacket(7, 11)};
        good.push_back(0xAB);
        CHECK_FALSE(TryParseUdpPacket(good, info));

        // Unknown flag bit and non-zero reserved field
        auto unknown_flag {MakeUdpAcceptPacket(7, 11)};
        unknown_flag[7] |= 0x02;
        CHECK_FALSE(TryParseUdpPacket(unknown_flag, info));

        auto reserved_set {MakeUdpAcceptPacket(7, 11)};
        reserved_set[30] = 1;
        CHECK_FALSE(TryParseUdpPacket(reserved_set, info));

        // Connect carries no session id
        auto connect_with_session {MakeUdpConnectPacket(123)};
        connect_with_session[8] = 1;
        CHECK_FALSE(TryParseUdpPacket(connect_with_session, info));

        // Cookie must have its exact size
        vector<uint8_t> short_cookie(UDP_CONNECT_COOKIE_SIZE - 1, uint8_t {1});
        CHECK_THROWS(MakeUdpConnectPacket(123, short_cookie));
        CHECK_THROWS(MakeUdpChallengePacket(123, {}));
    }
}

TEST_CASE("NetworkUdp::OrderedChannel")
{
    nanotime base_time {nanotime(int64_t {1})};

    SECTION("DeliversInOrderAndChunksByMaxPayload")
    {
        UdpOrderedChannel sender {MakeOptions(/*max_payload*/ 4)};
        UdpOrderedChannel receiver {MakeOptions(/*max_payload*/ 4)};
        sender.SetSessionId(42);
        receiver.SetSessionId(42);

        auto data {Bytes("hello world!")};

        vector<vector<uint8_t>> wire {};
        size_t consumed {sender.PrepareOutput(data, wire, base_time)};

        CHECK(consumed == data.size());
        // 12 bytes / 4 per packet => 3 packets
        CHECK(wire.size() == 3);

        REQUIRE(FeedAll(wire, receiver, base_time) == 3);

        vector<uint8_t> ready {};
        CHECK(receiver.ExtractReadyData(ready) == data.size());
        CHECK(BytesEq(ready, "hello world!"));
        CHECK_FALSE(receiver.HasReadyData());
    }

    SECTION("OutOfOrderPacketsAreReorderedBeforeDelivery")
    {
        UdpOrderedChannel sender {MakeOptions(4)};
        UdpOrderedChannel receiver {MakeOptions(4)};

        auto data {Bytes("ABCDEFGH")};

        vector<vector<uint8_t>> wire {};
        REQUIRE(sender.PrepareOutput(data, wire, base_time) == data.size());
        REQUIRE(wire.size() == 2);

        // Deliver second packet first
        UdpPacketInfo info1 {};
        UdpPacketInfo info0 {};
        REQUIRE(TryParseUdpPacket(wire[1], info1));
        REQUIRE(TryParseUdpPacket(wire[0], info0));

        receiver.HandleIncomingPayload(info1, base_time);
        CHECK_FALSE(receiver.HasReadyData());

        receiver.HandleIncomingPayload(info0, base_time);
        REQUIRE(receiver.HasReadyData());

        vector<uint8_t> ready {};
        CHECK(receiver.ExtractReadyData(ready) == data.size());
        CHECK(BytesEq(ready, "ABCDEFGH"));
    }

    SECTION("DuplicatePayloadIsDeliveredOnce")
    {
        UdpOrderedChannel sender {MakeOptions(8)};
        UdpOrderedChannel receiver {MakeOptions(8)};

        auto data {Bytes("dupdupdu")};

        vector<vector<uint8_t>> wire {};
        REQUIRE(sender.PrepareOutput(data, wire, base_time) == data.size());
        REQUIRE(wire.size() == 1);

        UdpPacketInfo info {};
        REQUIRE(TryParseUdpPacket(wire[0], info));

        receiver.HandleIncomingPayload(info, base_time);
        receiver.HandleIncomingPayload(info, base_time);

        vector<uint8_t> ready {};
        CHECK(receiver.ExtractReadyData(ready) == data.size());
        CHECK(BytesEq(ready, "dupdupdu"));
    }

    SECTION("AcknowledgementsClearPendingPackets")
    {
        UdpOrderedChannel sender {MakeOptions(4, 1024, 100)};
        UdpOrderedChannel receiver {MakeOptions(4)};

        auto data {Bytes("packet1+packet2+packet3-")};
        vector<vector<uint8_t>> wire {};
        REQUIRE(sender.PrepareOutput(data, wire, base_time) == data.size());
        REQUIRE(wire.size() == 6); // 24 bytes / 4

        REQUIRE(FeedAll(wire, receiver, base_time) == 6);

        // Receiver flushes ack
        vector<vector<uint8_t>> ack_wire {};
        receiver.PrepareOutput({}, ack_wire, base_time);
        REQUIRE_FALSE(ack_wire.empty());

        REQUIRE(FeedAll(ack_wire, sender, base_time) > 0);

        // After ack, sender past the resend timeout should NOT resend any payload (everything acked)
        vector<vector<uint8_t>> after_ack {};
        nanotime t {BumpTime(base_time, 1000)};
        sender.PrepareOutput({}, after_ack, t);
        CHECK(after_ack.empty());
        CHECK_FALSE(sender.NeedSend(t));
    }

    SECTION("ResendsAfterInitialTimeoutWhenAckMissing")
    {
        UdpOrderedChannel sender {MakeOptions(8, 1024, /*resend margin*/ 50)};
        UdpOrderedChannel receiver {MakeOptions(8)};

        auto data {Bytes("resendme")};
        vector<vector<uint8_t>> first_wire {};
        REQUIRE(sender.PrepareOutput(data, first_wire, base_time) == data.size());
        REQUIRE(first_wire.size() == 1);

        // Pretend the wire packet was lost. Without a round-trip sample the resend waits the initial second
        CHECK_FALSE(sender.NeedSend(BumpTime(base_time, 999)));

        nanotime later {BumpTime(base_time, 1000)};
        REQUIRE(sender.NeedSend(later));

        vector<vector<uint8_t>> resend_wire {};
        sender.PrepareOutput({}, resend_wire, later);
        REQUIRE(resend_wire.size() == 1);

        // Receiver finally gets it
        REQUIRE(FeedAll(resend_wire, receiver, later) == 1);

        vector<uint8_t> ready {};
        CHECK(receiver.ExtractReadyData(ready) == data.size());
        CHECK(BytesEq(ready, "resendme"));
    }

    SECTION("WindowBlocksFurtherPayloadUntilAcknowledged")
    {
        // Window of 16 bytes, payload of 8 → only two packets fit
        UdpOrderedChannel sender {MakeOptions(/*max_payload*/ 8, /*window*/ 16)};
        UdpOrderedChannel receiver {MakeOptions(8)};

        auto data {Bytes("AAAAAAAA"
                         "BBBBBBBB"
                         "CCCCCCCC")};
        vector<vector<uint8_t>> wire {};
        size_t consumed_first {sender.PrepareOutput(data, wire, base_time)};
        CHECK(consumed_first == 16);
        CHECK(wire.size() == 2);
        CHECK_FALSE(sender.CanAcceptPayload(base_time));

        // Try sending more — nothing should fit until window opens
        auto leftover {BytesTail(data, consumed_first)};
        vector<vector<uint8_t>> wire_blocked {};
        size_t consumed_blocked {sender.PrepareOutput(leftover, wire_blocked, BumpTime(base_time, 5))};
        CHECK(consumed_blocked == 0);

        // Receiver acks both
        REQUIRE(FeedAll(wire, receiver, base_time) == 2);
        vector<vector<uint8_t>> ack_wire {};
        receiver.PrepareOutput({}, ack_wire, base_time);
        REQUIRE(FeedAll(ack_wire, sender, base_time) > 0);

        CHECK(sender.CanAcceptPayload(base_time));

        vector<vector<uint8_t>> wire_after {};
        size_t consumed_after {sender.PrepareOutput(leftover, wire_after, BumpTime(base_time, 10))};
        CHECK(consumed_after == leftover.size());
        CHECK(wire_after.size() == 1);
    }

    SECTION("AckOnlyKeepAliveDoesNotCascade")
    {
        // Regression: ack-only KeepAlive must not arm another ack on the receiver,
        // otherwise both peers would ping-pong KeepAlive packets forever
        UdpOrderedChannel sender {MakeOptions(8)};
        UdpOrderedChannel receiver {MakeOptions(8)};

        auto data {Bytes("oneshot!")};
        vector<vector<uint8_t>> wire {};
        REQUIRE(sender.PrepareOutput(data, wire, base_time) == data.size());
        REQUIRE(FeedAll(wire, receiver, base_time) == 1);

        // Receiver emits ack-only KeepAlive
        vector<vector<uint8_t>> ack_wire {};
        receiver.PrepareOutput({}, ack_wire, base_time);
        REQUIRE(ack_wire.size() == 1);
        UdpPacketInfo ack_info {};
        REQUIRE(TryParseUdpPacket(ack_wire[0], ack_info));
        CHECK(ack_info.Type == UdpPacketType::KeepAlive);

        // Sender consumes the ack — its pending list should clear
        FeedAll(ack_wire, sender, base_time);

        // Critical: sender must NOT now need to send anything in response to the ack-only KeepAlive
        CHECK_FALSE(sender.NeedSend(BumpTime(base_time, 1)));

        vector<vector<uint8_t>> nothing {};
        sender.PrepareOutput({}, nothing, BumpTime(base_time, 1));
        CHECK(nothing.empty());
    }

    SECTION("EmitsAckOnlyKeepAliveWhenNoPayloadPending")
    {
        UdpOrderedChannel sender {MakeOptions(8)};
        UdpOrderedChannel receiver {MakeOptions(8)};

        auto data {Bytes("ackonly!")};
        vector<vector<uint8_t>> wire {};
        REQUIRE(sender.PrepareOutput(data, wire, base_time) == data.size());
        REQUIRE(FeedAll(wire, receiver, base_time) == 1);

        CHECK(receiver.NeedSend(base_time));

        vector<vector<uint8_t>> ack_wire {};
        receiver.PrepareOutput({}, ack_wire, base_time);
        REQUIRE(ack_wire.size() == 1);

        UdpPacketInfo info {};
        REQUIRE(TryParseUdpPacket(ack_wire[0], info));
        CHECK(info.Type == UdpPacketType::KeepAlive);
        CHECK(info.Payload.size() == 1);
        CHECK(info.Payload.front() == 0);

        // Second call must not re-emit (ack already consumed)
        vector<vector<uint8_t>> ack_wire2 {};
        receiver.PrepareOutput({}, ack_wire2, base_time);
        CHECK(ack_wire2.empty());
        CHECK_FALSE(receiver.NeedSend(base_time));
    }

    SECTION("TailRedundancyResendsRecentPackets")
    {
        // Redundancy=2: every new send round also re-emits up to 2 previously-sent packets
        UdpOrderedChannel sender {MakeOptions(4, 1024, 100, 200, /*redundancy*/ 2)};
        UdpOrderedChannel receiver {MakeOptions(4)};

        // Send 3 packets first, then a 4th that should trigger redundancy of 2 of the first 3
        auto data1 {Bytes("AAAA"
                          "BBBB"
                          "CCCC")};
        vector<vector<uint8_t>> wire1 {};
        REQUIRE(sender.PrepareOutput(data1, wire1, base_time) == data1.size());
        REQUIRE(wire1.size() == 3);

        auto data2 {Bytes("DDDD")};
        vector<vector<uint8_t>> wire2 {};
        REQUIRE(sender.PrepareOutput(data2, wire2, BumpTime(base_time, 5)) == data2.size());
        // 1 new + 2 redundant = 3 packets
        CHECK(wire2.size() == 3);

        // Drop wire1 entirely; only wire2 reaches the receiver. Channel should still recover
        // because wire2 carries the redundant copies of B and C, plus the new D
        REQUIRE(FeedAll(wire2, receiver, BumpTime(base_time, 5)) == 3);

        // Receiver still missing A → no ready data yet
        CHECK_FALSE(receiver.HasReadyData());

        // Sender retries A on resend timeout
        nanotime retry_time {BumpTime(base_time, 1000)};
        vector<vector<uint8_t>> wire3 {};
        sender.PrepareOutput({}, wire3, retry_time);
        REQUIRE_FALSE(wire3.empty());
        REQUIRE(FeedAll(wire3, receiver, retry_time) >= 1);

        vector<uint8_t> ready {};
        CHECK(receiver.ExtractReadyData(ready) == data1.size() + data2.size());
        CHECK(BytesEq(ready, "AAAABBBBCCCCDDDD"));
    }

    SECTION("DisconnectPacketBuildsCorrectType")
    {
        UdpOrderedChannel ch {MakeOptions()};
        ch.SetSessionId(0xABCDU);

        auto raw {ch.MakeDisconnectPacket()};
        UdpPacketInfo info {};
        REQUIRE(TryParseUdpPacket(raw, info));
        CHECK(info.Type == UdpPacketType::Disconnect);
        CHECK(info.SessionId == 0xABCDU);
        CHECK(info.Payload.empty());
    }

    SECTION("ResetClearsState")
    {
        UdpOrderedChannel sender {MakeOptions(8)};
        sender.SetSessionId(0x55U);
        CHECK(sender.HasSession());

        auto data {Bytes("resetme!")};
        vector<vector<uint8_t>> wire {};
        REQUIRE(sender.PrepareOutput(data, wire, base_time) == data.size());
        // After sending, NeedSend at base_time is false (just sent), but pending is non-empty
        CHECK(sender.NeedSend(BumpTime(base_time, 1000)));

        sender.Reset();
        CHECK(sender.GetSessionId() == 0U);
        CHECK_FALSE(sender.HasSession());
        CHECK(sender.CanAcceptPayload(base_time));
        CHECK_FALSE(sender.HasReadyData());
        CHECK_FALSE(sender.NeedSend(BumpTime(base_time, 1000)));
    }
}

TEST_CASE("NetworkUdp::AdaptiveResend")
{
    nanotime base_time {nanotime(int64_t {1})};

    SECTION("FirstSampleWaitsTheRoundTripAndFourVariations")
    {
        UdpOrderedChannel sender {MakeOptions(8, 1024, /*resend margin*/ 100, 200, 0, /*max resend*/ 5000)};
        UdpOrderedChannel receiver {MakeOptions(8)};

        // The first 400 ms sample sets the smoothed round trip to 400 ms and its variation to 200 ms
        ExchangeOnce(sender, receiver, base_time, 400);

        nanotime lost_time {BumpTime(base_time, 1000)};
        SendLost(sender, lost_time);
        CheckResendDueAt(sender, lost_time, 1200);
    }

    SECTION("SteadyRoundTripWaitsTheMarginBeyondIt")
    {
        UdpOrderedChannel sender {MakeOptions(8, 1024, /*resend margin*/ 100, 200, 0, /*max resend*/ 5000)};
        UdpOrderedChannel receiver {MakeOptions(8)};

        // A steady queue decays the variation, so the margin alone keeps its packets from timing out
        for (int64_t exchange {0}; exchange != 30; exchange++) {
            ExchangeOnce(sender, receiver, BumpTime(base_time, exchange * 1000), 400);
        }

        nanotime lost_time {BumpTime(base_time, 30000)};
        SendLost(sender, lost_time);
        CheckResendDueAt(sender, lost_time, 500);
    }

    SECTION("FastLinkStillWaitsTheMargin")
    {
        UdpOrderedChannel sender {MakeOptions(8, 1024, /*resend margin*/ 100, 200, 0, /*max resend*/ 5000)};
        UdpOrderedChannel receiver {MakeOptions(8)};

        ExchangeOnce(sender, receiver, base_time, 10);

        nanotime lost_time {BumpTime(base_time, 1000)};
        SendLost(sender, lost_time);
        CheckResendDueAt(sender, lost_time, 110);
    }

    SECTION("AcknowledgedResendDoesNotSampleTheRoundTrip")
    {
        UdpOrderedChannel sender {MakeOptions(8, 1024, /*resend margin*/ 100, 200, 0, /*max resend*/ 5000)};
        UdpOrderedChannel receiver {MakeOptions(8)};

        ExchangeOnce(sender, receiver, base_time, 400);

        nanotime lost_time {BumpTime(base_time, 1000)};
        SendLost(sender, lost_time);

        nanotime resend_time {BumpTime(lost_time, 1200)};
        vector<vector<uint8_t>> resend_wire {};
        sender.PrepareOutput({}, resend_wire, resend_time);
        REQUIRE(resend_wire.size() == 1);
        REQUIRE(FeedAll(resend_wire, receiver, resend_time) == 1);

        // Sampled, this 100 ms answer to the resent copy would move the timeout off 1200 ms
        vector<vector<uint8_t>> ack_wire {};
        receiver.PrepareOutput({}, ack_wire, resend_time);
        REQUIRE(FeedAll(ack_wire, sender, BumpTime(resend_time, 100)) == 1);
        CHECK_FALSE(sender.NeedSend(BumpTime(resend_time, 100)));

        nanotime next_lost_time {BumpTime(base_time, 3000)};
        SendLost(sender, next_lost_time);
        CheckResendDueAt(sender, next_lost_time, 1200);
    }

    SECTION("RepeatedResendsDoubleTheWaitUpToTheCap")
    {
        UdpOrderedChannel sender {MakeOptions(8, 1024, /*resend margin*/ 100, 200, 0, /*max resend*/ 1000)};
        UdpOrderedChannel receiver {MakeOptions(8)};

        // A 50 ms round trip sets the timeout to 150 ms; then the waits run 150, 300, 600 and stay at the 1000 ms cap
        ExchangeOnce(sender, receiver, base_time, 50);

        nanotime lost_time {BumpTime(base_time, 1000)};
        SendLost(sender, lost_time);

        array<int64_t, 5> resend_offsets {150, 450, 1050, 2050, 3050};

        for (int64_t resend_offset : resend_offsets) {
            CHECK_FALSE(sender.NeedSend(BumpTime(lost_time, resend_offset - 1)));

            vector<vector<uint8_t>> resend_wire {};
            sender.PrepareOutput({}, resend_wire, BumpTime(lost_time, resend_offset));
            CHECK(resend_wire.size() == 1);
        }
    }

    SECTION("BottleneckQueueDrainsWithoutResends")
    {
        // The link serializes one 100-byte packet per 10 ms behind a FIFO queue, so a 32-packet window waits 320 ms in it
        constexpr int32_t packet_count {200};
        constexpr int64_t serialize_ms {10};
        constexpr int64_t propagation_ms {20};
        constexpr int64_t step_ms {2};

        auto run_transfer {[&](UdpTransportOptions options) -> pair<int32_t, timespan> {
            UdpOrderedChannel sender {options};
            UdpOrderedChannel receiver {MakeOptions(100, 3200)};
            vector<uint8_t> data {};
            data.resize(numeric_cast<size_t>(packet_count) * 100);

            for (size_t i {0}; i != data.size(); i++) {
                data[i] = numeric_cast<uint8_t>(i % 251);
            }

            deque<pair<nanotime, vector<uint8_t>>> forward_link {};
            deque<pair<nanotime, vector<uint8_t>>> backward_link {};
            nanotime link_free_time {base_time};
            size_t consumed {0};
            vector<uint8_t> received {};
            int32_t sends {0};
            nanotime now {base_time};

            for (; received.size() != data.size(); now = BumpTime(now, step_ms)) {
                REQUIRE(now - base_time < timespan {std::chrono::seconds {120}});

                while (!forward_link.empty() && forward_link.front().first <= now) {
                    UdpPacketInfo info {};
                    REQUIRE(TryParseUdpPacket(forward_link.front().second, info));
                    receiver.HandleIncomingPayload(info, now);
                    forward_link.pop_front();
                }

                while (!backward_link.empty() && backward_link.front().first <= now) {
                    UdpPacketInfo info {};
                    REQUIRE(TryParseUdpPacket(backward_link.front().second, info));
                    sender.HandleIncomingPayload(info, now);
                    backward_link.pop_front();
                }

                vector<vector<uint8_t>> acks {};
                receiver.PrepareOutput({}, acks, now);

                for (auto& ack : acks) {
                    backward_link.emplace_back(BumpTime(now, propagation_ms), std::move(ack));
                }

                vector<vector<uint8_t>> packets {};
                consumed += sender.PrepareOutput(BytesTail(data, consumed), packets, now);

                for (auto& packet : packets) {
                    link_free_time = BumpTime(std::max(link_free_time, now), serialize_ms);
                    forward_link.emplace_back(BumpTime(link_free_time, propagation_ms), std::move(packet));
                    sends++;
                }

                vector<uint8_t> ready {};
                receiver.ExtractReadyData(ready);
                received.insert(received.end(), ready.begin(), ready.end());
            }

            CHECK(received == data);
            return {sends, now - base_time};
        }};

        // The link needs 2 s for the packets themselves, so each is sent once and the transfer ends near that
        auto [adaptive_sends, adaptive_time] {run_transfer(MakeOptions(100, 3200, /*resend margin*/ 100, 200, 0, /*max resend*/ 5000))};
        CAPTURE(adaptive_sends, adaptive_time.milliseconds());
        CHECK(adaptive_sends == packet_count);
        CHECK(adaptive_time < timespan {std::chrono::milliseconds {2200}});

        // Equal bounds pin every wait to 150 ms like a fixed timer, which resends the queue it waits behind
        auto [pinned_sends, pinned_time] {run_transfer(MakeOptions(100, 3200, /*resend margin*/ 150, 200, 0, /*max resend*/ 150))};
        CAPTURE(pinned_sends, pinned_time.milliseconds());
        CHECK(pinned_sends > packet_count * 2);
    }

    SECTION("RejectsInvalidResendBounds")
    {
        CHECK_THROWS_AS(UdpOrderedChannel(MakeOptions(8, 1024, /*resend margin*/ 0)), NetworkUdpException);
        CHECK_THROWS_AS(UdpOrderedChannel(MakeOptions(8, 1024, /*resend margin*/ 300, 200, 0, /*max resend*/ 200)), NetworkUdpException);
        CHECK_NOTHROW(UdpOrderedChannel(MakeOptions(8, 1024, /*resend margin*/ 200, 200, 0, /*max resend*/ 200)));
    }
}

TEST_CASE("NetworkUdp::LossRecovery")
{
    nanotime base_time {nanotime(int64_t {1})};
    nanotime ack_time {BumpTime(base_time, 60)};

    // Sends numbered one-byte packets and returns them unparsed, so a case decides which of them arrive
    auto send_numbered {[&](UdpOrderedChannel& sender, size_t count) -> vector<vector<uint8_t>> {
        vector<uint8_t> data {};
        data.resize(count);

        for (size_t i {0}; i != count; i++) {
            data[i] = numeric_cast<uint8_t>(i % 251);
        }

        vector<vector<uint8_t>> wire {};
        REQUIRE(sender.PrepareOutput(data, wire, base_time) == count);
        REQUIRE(wire.size() == count);
        return wire;
    }};

    auto acknowledge {[&](UdpOrderedChannel& receiver, UdpOrderedChannel& sender, bool header_only) {
        vector<vector<uint8_t>> ack_wire {};
        receiver.PrepareOutput({}, ack_wire, ack_time);
        REQUIRE(ack_wire.size() == 1);

        UdpPacketInfo info {};
        REQUIRE(TryParseUdpPacket(ack_wire.front(), info));
        CHECK(info.Type == UdpPacketType::KeepAlive);

        if (header_only) {
            info.Payload = {};
        }

        sender.HandleIncomingPayload(info, ack_time);
    }};

    auto resent_sequences {[&](UdpOrderedChannel& sender, nanotime now) -> vector<uint32_t> {
        vector<vector<uint8_t>> wire {};
        sender.PrepareOutput({}, wire, now);
        vector<uint32_t> sequences {};

        for (const auto& packet : wire) {
            UdpPacketInfo info {};
            REQUIRE(TryParseUdpPacket(packet, info));
            CHECK(info.Type == UdpPacketType::Payload);
            sequences.emplace_back(info.Sequence);
        }

        return sequences;
    }};

    SECTION("LaterDeliveriesResendTheMissingPacketAtOnce")
    {
        UdpOrderedChannel sender {MakeOptions(1)};
        UdpOrderedChannel receiver {MakeOptions(64)};
        vector<vector<uint8_t>> wire {send_numbered(sender, 5)};
        wire.erase(wire.begin() + 1);
        FeedAll(wire, receiver, base_time);
        acknowledge(receiver, sender, false);

        CHECK(sender.NeedSend(ack_time));
        CHECK(resent_sequences(sender, ack_time) == vector<uint32_t> {2});
        CHECK_FALSE(sender.NeedSend(ack_time));
    }

    SECTION("SlightReorderingDoesNotResend")
    {
        UdpOrderedChannel sender {MakeOptions(1)};
        UdpOrderedChannel receiver {MakeOptions(64)};
        vector<vector<uint8_t>> wire {send_numbered(sender, 4)};
        wire.erase(wire.begin() + 1);
        FeedAll(wire, receiver, base_time);
        acknowledge(receiver, sender, false);

        CHECK_FALSE(sender.NeedSend(ack_time));
        CHECK(resent_sequences(sender, ack_time).empty());
    }

    SECTION("AcknowledgementsPastTheHeaderBitsRevealFarLosses")
    {
        UdpOrderedChannel sender {MakeOptions(1)};
        UdpOrderedChannel receiver {MakeOptions(64)};
        vector<vector<uint8_t>> wire {send_numbered(sender, 200)};
        wire.erase(wire.begin() + 149);
        wire.erase(wire.begin() + 1);
        FeedAll(wire, receiver, base_time);
        acknowledge(receiver, sender, false);

        CHECK(sender.GetPendingBytes() == 2);
        CHECK(resent_sequences(sender, ack_time) == vector<uint32_t> {2, 150});
    }

    SECTION("HeaderOnlyPeerGetsNoCopiesOfUnreportedPackets")
    {
        UdpOrderedChannel sender {MakeOptions(1)};
        UdpOrderedChannel receiver {MakeOptions(64)};
        vector<vector<uint8_t>> wire {send_numbered(sender, 200)};
        wire.erase(wire.begin() + 1);
        FeedAll(wire, receiver, base_time);
        acknowledge(receiver, sender, true);

        // The header bits end at packet 33, and the timeout says nothing about the packets after it
        CHECK(sender.GetPendingBytes() == 168);
        CHECK(resent_sequences(sender, ack_time) == vector<uint32_t> {2});
        CHECK(resent_sequences(sender, BumpTime(ack_time, 1000)) == vector<uint32_t> {2});
    }

    SECTION("AcknowledgementBitsRespectThePacketBudget")
    {
        UdpOrderedChannel sender {MakeOptions(1, 4096)};
        UdpOrderedChannel receiver {MakeOptions(16)};
        vector<vector<uint8_t>> wire {send_numbered(sender, 1000)};
        wire.erase(wire.begin());
        FeedAll(wire, receiver, base_time);

        vector<vector<uint8_t>> ack_wire {};
        receiver.PrepareOutput({}, ack_wire, base_time);
        REQUIRE(ack_wire.size() == 1);
        UdpPacketInfo info {};
        REQUIRE(TryParseUdpPacket(ack_wire.front(), info));
        CHECK(info.Payload.size() == 16);
    }

    SECTION("StreamLeavesInPacedBursts")
    {
        UdpOrderedChannel sender {MakeOptions(1000, 1024 * 1024)};
        vector<uint8_t> data {};
        data.resize(200000);
        vector<vector<uint8_t>> wire {};
        size_t first_burst {sender.PrepareOutput(data, wire, base_time)};
        CHECK(first_burst >= 32 * 1024);
        CHECK(first_burst < 34 * 1024);
        CHECK_FALSE(sender.CanAcceptPayload(base_time));

        // The rest of the first window follows as time passes, and then it waits for acknowledgements
        nanotime later {BumpTime(base_time, 50)};
        REQUIRE(sender.CanAcceptPayload(later));
        size_t second_burst {sender.PrepareOutput(BytesTail(data, first_burst), wire, later)};
        CHECK(first_burst + second_burst >= 64 * 1024);
        CHECK(first_burst + second_burst < 66 * 1024);
        CHECK_FALSE(sender.CanAcceptPayload(BumpTime(base_time, 500)));
    }
}

TEST_CASE("NetworkUdp::SendWindow")
{
    nanotime base_time {nanotime(int64_t {1})};
    constexpr size_t max_bytes {1024 * 1024};
    constexpr size_t initial_bytes {64 * 1024};
    constexpr size_t packet_bytes {1000};
    UdpSendWindow window {max_bytes};

    auto run_round {[&](size_t delivered_packets, size_t lost_packets, bool limited, int64_t round_trip_ms, int64_t time_ms) {
        for (size_t i {0}; i != delivered_packets; i++) {
            window.RegisterDelivery(packet_bytes);
        }
        for (size_t i {0}; i != lost_packets; i++) {
            window.RegisterLoss(packet_bytes);
        }

        window.RegisterRoundTrip(std::chrono::milliseconds {round_trip_ms}, BumpTime(base_time, time_ms));

        if (limited) {
            window.RegisterLimit();
        }

        window.FinishRound();
    }};

    REQUIRE(window.GetBytes() == initial_bytes);

    SECTION("GrowsOnlyWhileItHoldsTheStreamBack")
    {
        run_round(60, 0, false, 50, 0);
        CHECK(window.GetBytes() == initial_bytes);

        run_round(60, 0, true, 50, 50);
        CHECK(window.GetBytes() == initial_bytes * 2);

        for (int64_t round {0}; round != 10; round++) {
            run_round(60, 0, true, 50, 100 + round * 50);
        }

        CHECK(window.GetBytes() == max_bytes);
    }

    SECTION("RandomLossDoesNotShrinkIt")
    {
        run_round(95, 5, true, 50, 0);
        CHECK(window.GetBytes() == initial_bytes * 2);

        // One lost packet of a sparse exchange is no congestion either
        run_round(1, 2, false, 50, 50);
        CHECK(window.GetBytes() == initial_bytes * 2);
    }

    SECTION("HeavyLossShrinksItOncePerTwoRounds")
    {
        run_round(80, 20, true, 50, 0);
        size_t shrunk_bytes {window.GetBytes()};
        CHECK(shrunk_bytes < initial_bytes);
        CHECK(shrunk_bytes > initial_bytes / 2);

        // The next round still reports packets of the wider window
        run_round(80, 20, true, 50, 50);
        CHECK(window.GetBytes() == shrunk_bytes);

        run_round(80, 20, true, 50, 100);
        CHECK(window.GetBytes() < shrunk_bytes);

        // After the first congestion it probes the link carefully
        size_t bytes_before_growth {window.GetBytes()};
        run_round(80, 0, true, 50, 150);
        run_round(80, 0, true, 50, 200);
        CHECK(window.GetBytes() == bytes_before_growth + bytes_before_growth / 4);
    }

    SECTION("QueueingDelayStopsAndThenShrinksIt")
    {
        run_round(60, 0, false, 50, 0);
        run_round(60, 0, true, 100, 50);
        CHECK(window.GetBytes() == initial_bytes);

        run_round(60, 0, true, 200, 100);
        CHECK(window.GetBytes() < initial_bytes);
    }

    SECTION("LongerPathStopsCountingAsAQueue")
    {
        run_round(60, 0, false, 50, 0);

        // The base expires in two ten-second halves
        run_round(60, 0, false, 300, 10000);
        run_round(60, 0, false, 300, 20000);
        run_round(60, 0, false, 300, 20300);
        size_t settled_bytes {window.GetBytes()};
        run_round(60, 0, true, 300, 20600);
        CHECK(window.GetBytes() > settled_bytes);
    }

    SECTION("StallsKeepAFloor")
    {
        window.HandleStall();
        window.HandleStall();
        CHECK(window.GetBytes() == initial_bytes / 2);

        for (int32_t stall {0}; stall != 10; stall++) {
            window.FinishRound();
            window.HandleStall();
        }

        CHECK(window.GetBytes() == 16 * 1024);

        window.Reset();
        CHECK(window.GetBytes() == initial_bytes);
    }

    SECTION("SmallCeilingBoundsIt")
    {
        UdpSendWindow small_window {1024};
        CHECK(small_window.GetBytes() == 1024);
        small_window.HandleStall();
        CHECK(small_window.GetBytes() == 1024);
    }
}

TEST_CASE("NetworkUdp::BulkThroughput")
{
    constexpr size_t data_size {4 * 1024 * 1024};
    UdpTransportOptions options {MakeOptions(1200, 1024 * 1024, 150, 500, 1, 5000)};

    // With a fixed 64 KiB window and resends by timeout the fast link gave 1023, 508 and 25 KB/s at 60 ms
    // for 0, 1 and 5% of loss, and 256, 174 and 21 KB/s at 250 ms
    auto check_speed {[&](const SimulatedLink& link, int64_t min_speed, size_t max_sent_percent) {
        TransferResult result {RunBulkTransfer(options, link, data_size)};
        CAPTURE(link.RoundTripMs, link.LossPercent, link.BytesPerMs, link.ShortAcks, result.KilobytesPerSecond, result.SentPackets, result.NeededPackets);
        CHECK(result.KilobytesPerSecond >= min_speed);
        CHECK(result.SentPackets * 100 <= result.NeededPackets * max_sent_percent);
    }};

    SECTION("FastLink")
    {
        SimulatedLink link {.RoundTripMs = 60, .LossPercent = 0, .BytesPerMs = 10000, .QueueBytes = 1000000, .ReceiverSocketBytes = 2 * 1024 * 1024, .ReceiverFrameMs = 16, .ShortAcks = false};
        check_speed(link, 4000, 101);
        link.LossPercent = 1;
        check_speed(link, 3500, 110);
        link.LossPercent = 5;
        check_speed(link, 3000, 115);

        link.RoundTripMs = 250;
        link.LossPercent = 0;
        check_speed(link, 1500, 101);
        link.LossPercent = 1;
        check_speed(link, 1300, 110);
        link.LossPercent = 5;
        check_speed(link, 1200, 115);
    }

    SECTION("HeaderOnlyReceiver")
    {
        SimulatedLink link {.RoundTripMs = 60, .LossPercent = 0, .BytesPerMs = 10000, .QueueBytes = 1000000, .ReceiverSocketBytes = 65536, .ReceiverFrameMs = 16, .ShortAcks = true};
        check_speed(link, 1500, 101);
        link.LossPercent = 1;
        check_speed(link, 1000, 110);
        link.LossPercent = 5;
        check_speed(link, 400, 115);

        link.RoundTripMs = 250;
        link.LossPercent = 0;
        check_speed(link, 1000, 101);
        link.LossPercent = 1;
        check_speed(link, 350, 110);
        link.LossPercent = 5;
        check_speed(link, 120, 115);
    }

    SECTION("SlowLink")
    {
        SimulatedLink link {.RoundTripMs = 60, .LossPercent = 0, .BytesPerMs = 200, .QueueBytes = 65536, .ReceiverSocketBytes = 2 * 1024 * 1024, .ReceiverFrameMs = 16, .ShortAcks = false};
        check_speed(link, 160, 125);
        link.LossPercent = 5;
        check_speed(link, 150, 130);

        // A header-only receiver on a lossy slow link once left the sender waiting for a window that nothing reopened
        link.RoundTripMs = 250;
        link.ReceiverSocketBytes = 65536;
        link.ShortAcks = true;
        check_speed(link, 60, 160);
    }
}

FO_END_NAMESPACE
