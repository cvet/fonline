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
        CHECK_FALSE(sender.CanAcceptPayload());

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

        CHECK(sender.CanAcceptPayload());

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
        CHECK(info.Payload.empty());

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
        CHECK(sender.CanAcceptPayload());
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

FO_END_NAMESPACE
