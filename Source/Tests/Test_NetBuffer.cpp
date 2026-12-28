// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "NetBuffer.h"

FO_BEGIN_NAMESPACE

TEST_CASE("NetBuffer")
{
    SECTION("GrowthOverflowPreservesBufferedBytes")
    {
        NetOutBuffer out_buf {8};
        out_buf.Write<uint32_t>(0x12345678u);

        CHECK_THROWS_AS(out_buf.GrowBuf(std::numeric_limits<size_t>::max()), OverflowException);
        CHECK(out_buf.GetDataSize() == sizeof(uint32_t));

        NetOutBuffer empty_buf {0};
        CHECK_THROWS_AS(empty_buf.GrowBuf(std::numeric_limits<size_t>::max()), OverflowException);
        CHECK(empty_buf.GetDataSize() == 0);

        NetInBuffer in_buf {8};
        in_buf.AddData(out_buf.GetData());
        CHECK(in_buf.Read<uint32_t>() == 0x12345678u);

        NetInBuffer in_overflow_buf {8};
        in_overflow_buf.AddData(out_buf.GetData());

        CHECK_THROWS_AS(in_overflow_buf.GrowBuf(std::numeric_limits<size_t>::max()), OverflowException);
        CHECK(in_overflow_buf.GetBufferedUnreadSize() == sizeof(uint32_t));
        CHECK(in_overflow_buf.Read<uint32_t>() == 0x12345678u);
    }

    SECTION("OutputLimitRejectsBeforeGrowth")
    {
        NetOutBuffer out_buf {2};
        std::array<uint8_t, 4> admitted {1, 2, 3, 4};
        uint8_t rejected {5};

        out_buf.SetMaxBufLen(admitted.size());
        out_buf.Push(admitted);

        CHECK_THROWS_AS(out_buf.Push(&rejected, sizeof(rejected)), NetBufferException);
        CHECK(out_buf.GetDataSize() == admitted.size());
        CHECK(std::ranges::equal(out_buf.GetData(), admitted));

        out_buf.SetMaxBufLen(0);
        CHECK_NOTHROW(out_buf.Push(&rejected, sizeof(rejected)));
        CHECK(out_buf.GetDataSize() == admitted.size() + sizeof(rejected));
    }

    SECTION("PrimitiveAndStringRoundtrip")
    {
        NetOutBuffer out_buf {8};
        out_buf.Write<int32_t>(42);
        out_buf.Write<float32_t>(12.5f);
        out_buf.Write<string>(string {"hello"});

        NetInBuffer in_buf {8};
        in_buf.AddData(out_buf.GetData());

        CHECK(in_buf.Read<int32_t>() == 42);
        CHECK(in_buf.Read<float32_t>() == 12.5f);
        CHECK(in_buf.Read<string>() == "hello");
        CHECK(in_buf.GetReadPos() == out_buf.GetDataSize());
    }

    SECTION("BoolAcceptsOnlyZeroAndOne")
    {
        NetOutBuffer out_buf {8};
        out_buf.Write<bool>(true);
        out_buf.Write<bool>(false);

        NetInBuffer in_buf {8};
        in_buf.AddData(out_buf.GetData());

        CHECK(in_buf.Read<bool>());
        CHECK_FALSE(in_buf.Read<bool>());

        for (uint8_t value : {uint8_t {2}, uint8_t {121}, uint8_t {255}}) {
            NetOutBuffer invalid_out_buf {8};
            invalid_out_buf.Write<uint8_t>(value);
            invalid_out_buf.Write<uint32_t>(1);

            NetInBuffer invalid_in_buf {8};
            invalid_in_buf.AddData(invalid_out_buf.GetData());

            CHECK_THROWS_AS(invalid_in_buf.Read<bool>(), NetBufferException);
            CHECK(invalid_in_buf.GetUnreadSize() == 0);
        }
    }

    SECTION("DiscardWriteBufDropsPrefix")
    {
        NetOutBuffer out_buf {8};
        out_buf.Write<uint32_t>(111);
        out_buf.Write<uint32_t>(222);
        out_buf.DiscardWriteBuf(sizeof(uint32_t));

        NetInBuffer in_buf {8};
        in_buf.AddData(out_buf.GetData());

        CHECK(in_buf.Read<uint32_t>() == 222);
        CHECK(out_buf.GetDataSize() == sizeof(uint32_t));
    }

    SECTION("DiscardWriteBufTooMuchResetsAndThrows")
    {
        NetOutBuffer out_buf {8};
        out_buf.Write<uint32_t>(111);

        CHECK_THROWS_AS(out_buf.DiscardWriteBuf(sizeof(uint32_t) + 1), NetBufferException);
        CHECK(out_buf.GetDataSize() == 0);
    }

    SECTION("ResetOutgoingBufferCancelsTheActiveFrame")
    {
        NetOutBuffer out_buf {8};
        out_buf.StartMsg(NetMessage::Ping);
        out_buf.Write<uint32_t>(123);
        out_buf.EndMsg();
        out_buf.StartMsg(NetMessage::RemoteCall);
        out_buf.Write<uint32_t>(456);

        static_cast<NetBuffer&>(out_buf).ResetBuf();
        CHECK(out_buf.IsEmpty());
        REQUIRE_FALSE(out_buf.IsMsgStarted());
        REQUIRE_NOTHROW(out_buf.StartMsg(NetMessage::Ping));
        out_buf.Write<uint32_t>(789);
        out_buf.EndMsg();

        NetInBuffer input {8};
        input.AddData(out_buf.GetData());
        REQUIRE(input.NeedProcess());
        CHECK(input.ReadMsg() == NetMessage::Ping);
        CHECK(input.Read<uint32_t>() == 789);
    }

    SECTION("RejectedMessageStartKeepsEarlierFrames")
    {
        // The limit rejects the first, the second or the third field of the message header
        size_t header_space {GENERATE(size_t {0}, size_t {4}, size_t {8})};
        NetOutBuffer out_buf {8};
        out_buf.StartMsg(NetMessage::Ping);
        out_buf.Write<uint32_t>(123);
        out_buf.EndMsg();
        size_t sent_size {out_buf.GetDataSize()};

        out_buf.SetMaxBufLen(sent_size + header_space);
        CHECK_THROWS_AS(out_buf.StartMsg(NetMessage::Ping), NetBufferException);
        CHECK(out_buf.GetDataSize() == sent_size);
        REQUIRE_FALSE(out_buf.IsMsgStarted());

        out_buf.SetMaxBufLen(0);
        out_buf.StartMsg(NetMessage::Ping);
        out_buf.Write<uint32_t>(456);
        out_buf.EndMsg();

        NetInBuffer input {8};
        input.AddData(out_buf.GetData());

        for (uint32_t expected : {123u, 456u}) {
            REQUIRE(input.NeedProcess());
            CHECK(input.ReadMsg() == NetMessage::Ping);
            CHECK(input.Read<uint32_t>() == expected);
        }
    }

    SECTION("InvalidDiscardResetsTheActiveFrame")
    {
        NetOutBuffer out_buf {8};
        out_buf.StartMsg(NetMessage::Ping);
        CHECK_THROWS_AS(out_buf.DiscardWriteBuf(out_buf.GetDataSize() + 1), NetBufferException);
        CHECK(out_buf.IsEmpty());
        REQUIRE_FALSE(out_buf.IsMsgStarted());
        REQUIRE_NOTHROW(out_buf.StartMsg(NetMessage::Ping));
        out_buf.EndMsg();
    }

    SECTION("MessageFramingHandlesPartialInput")
    {
        NetOutBuffer out_buf {8};
        out_buf.StartMsg(NetMessage::Ping);
        out_buf.Write<uint16_t>(321);
        out_buf.EndMsg();

        auto data {out_buf.GetData()};
        size_t partial_size {data.size() - 1};

        NetInBuffer in_buf {8};
        in_buf.AddData(data.first(partial_size));
        CHECK_FALSE(in_buf.NeedProcess());

        in_buf.AddData(data.subspan(partial_size, 1));
        CHECK(in_buf.NeedProcess());
        CHECK(in_buf.ReadMsg() == NetMessage::Ping);
        CHECK(in_buf.Read<uint16_t>() == 321);
        in_buf.ShrinkReadBuf();
        CHECK(in_buf.GetDataSize() == 0);
        CHECK(in_buf.GetReadPos() == 0);
    }

    SECTION("HashedStringRoundtrip")
    {
        hash_storage hashes {};
        hstring value {hashes.to_hashed_string("net_hash_value")};

        NetOutBuffer out_buf {8};
        out_buf.Write<hstring>(value);

        NetInBuffer in_buf {8};
        in_buf.AddData(out_buf.GetData());

        hstring read_value {in_buf.Read<hstring>(hashes)};
        CHECK(read_value == value);
        CHECK(read_value.as_str() == "net_hash_value");
    }

    SECTION("UnresolvedHashReportsWithHandlerAndCanBeLearned")
    {
        hash_storage sender {};
        hstring value {sender.to_hashed_string("runtime_only_hash")};

        NetOutBuffer out_buf {8};
        out_buf.Write<hstring>(value);

        // A receiver that doesn't know this hash yet fails and reports the raw hash
        hash_storage receiver {};
        hstring::hash_t reported_hash {0};
        receiver.set_resolve_hash_failure_handler([&reported_hash](hstring::hash_t hash) { reported_hash = hash; });

        NetInBuffer in_buf {8};
        in_buf.AddData(out_buf.GetData());

        CHECK_THROWS_AS(in_buf.Read<hstring>(receiver), NetBufferException);
        CHECK(reported_hash == value.as_hash());

        // Learning the string (as the client does from the server's HashList) makes the same hash resolve
        hstring learned {receiver.to_hashed_string("runtime_only_hash")};
        CHECK(learned.as_hash() == value.as_hash());

        NetInBuffer in_buf_again {8};
        in_buf_again.AddData(out_buf.GetData());
        hstring read_value {in_buf_again.Read<hstring>(receiver)};
        CHECK(read_value.as_hash() == value.as_hash());
        CHECK(read_value.as_str() == "runtime_only_hash");
    }

    SECTION("InvalidSignatureThrows")
    {
        NetInBuffer in_buf {8};
        uint32_t invalid_signature {0xDEADBEEF};
        in_buf.AddData({reinterpret_cast<const uint8_t*>(&invalid_signature), sizeof(invalid_signature)});

        CHECK_THROWS_AS(in_buf.NeedProcess(), UnknownMessageException);
    }

    SECTION("InvalidMessageLengthThrowsAndResetsBuffer")
    {
        NetInBuffer in_buf {8};
        uint32_t signature {NetBuffer::NETMSG_SIGNATURE};
        uint32_t invalid_len {sizeof(uint32_t) + sizeof(uint32_t) + sizeof(NetMessage) - 1};

        in_buf.AddData({reinterpret_cast<const uint8_t*>(&signature), sizeof(signature)});
        in_buf.AddData({reinterpret_cast<const uint8_t*>(&invalid_len), sizeof(invalid_len)});

        CHECK_THROWS_AS(in_buf.NeedProcess(), UnknownMessageException);
        CHECK(in_buf.GetDataSize() == 0);
        CHECK(in_buf.GetReadPos() == 0);
    }

    SECTION("StringLengthExceedingBufferThrowsBeforeAllocating")
    {
        // A client-declared string length larger than the bytes actually buffered must be rejected
        // before the resize, so a tiny message cannot amplify into a multi-GB allocation
        NetInBuffer in_buf {8};
        uint32_t bogus_len {0xFFFFFFFF};
        in_buf.AddData({reinterpret_cast<const uint8_t*>(&bogus_len), sizeof(bogus_len)});

        CHECK_THROWS_AS(in_buf.Read<string>(), NetBufferException);
        CHECK(in_buf.GetDataSize() == 0);
        CHECK(in_buf.GetReadPos() == 0);
    }

    SECTION("MaxMsgLenRejectsOversizedMessage")
    {
        NetOutBuffer out_buf {8};
        out_buf.StartMsg(NetMessage::Ping);
        out_buf.Write<uint32_t>(0);
        out_buf.EndMsg();
        auto data {out_buf.GetData()};

        NetInBuffer in_buf {8};
        in_buf.SetMaxMsgLen(data.size() - 1);
        in_buf.AddData(data);

        CHECK_THROWS_AS(in_buf.NeedProcess(), UnknownMessageException);
        CHECK(in_buf.GetDataSize() == 0);

        // The same message is accepted when the cap admits it
        NetInBuffer in_buf_ok {8};
        in_buf_ok.SetMaxMsgLen(data.size());
        in_buf_ok.AddData(data);
        CHECK(in_buf_ok.NeedProcess());
        CHECK(in_buf_ok.ReadMsg() == NetMessage::Ping);
    }

    SECTION("ConcatenatedFramesCannotExtendTheCurrentMessagePayload")
    {
        NetOutBuffer out_buf {16};
        out_buf.StartMsg(NetMessage::RemoteCall);
        out_buf.Write<uint32_t>(4);
        out_buf.EndMsg();
        size_t first_frame_size {out_buf.GetDataSize()};
        out_buf.StartMsg(NetMessage::Ping);
        out_buf.Write<uint32_t>(0xAABBCCDD);
        out_buf.EndMsg();

        NetInBuffer in_buf {16};
        in_buf.AddData(out_buf.GetData());
        REQUIRE(in_buf.NeedProcess());
        CHECK(in_buf.ReadMsg() == NetMessage::RemoteCall);
        CHECK(in_buf.GetUnreadSize() == sizeof(uint32_t));
        CHECK(in_buf.GetBufferedUnreadSize() == out_buf.GetDataSize() - (first_frame_size - sizeof(uint32_t)));
        CHECK(in_buf.Read<uint32_t>() == 4);
        CHECK(in_buf.GetUnreadSize() == 0);

        REQUIRE(in_buf.NeedProcess());
        CHECK(in_buf.ReadMsg() == NetMessage::Ping);
        CHECK(in_buf.Read<uint32_t>() == 0xAABBCCDD);
        in_buf.ShrinkReadBuf();
        CHECK(in_buf.GetDataSize() == 0);
    }

    SECTION("CurrentFrameRejectsCrossFrameRead")
    {
        NetOutBuffer out_buf {16};
        out_buf.StartMsg(NetMessage::RemoteCall);
        out_buf.Write<uint16_t>(7);
        out_buf.EndMsg();
        out_buf.StartMsg(NetMessage::Ping);
        out_buf.Write<uint32_t>(42);
        out_buf.EndMsg();

        NetInBuffer in_buf {16};
        in_buf.AddData(out_buf.GetData());
        REQUIRE(in_buf.NeedProcess());
        CHECK(in_buf.ReadMsg() == NetMessage::RemoteCall);
        CHECK_THROWS_AS(in_buf.Read<uint32_t>(), NetBufferException);
        CHECK(in_buf.GetDataSize() == 0);
    }

    SECTION("UnreadBufferCapRejectsFragmentFloodBeforeGrowth")
    {
        NetInBuffer in_buf {8};
        in_buf.SetMaxBufLen(8);
        array<uint8_t, 5> first {1, 2, 3, 4, 5};
        array<uint8_t, 4> second {6, 7, 8, 9};
        in_buf.AddData(first);
        CHECK(in_buf.GetBufferedUnreadSize() == first.size());
        CHECK_THROWS_AS(in_buf.AddData(second), NetBufferException);
        CHECK(in_buf.GetDataSize() == 0);
    }

    SECTION("ZeroInitialBufferRoundtrip")
    {
        string payload {"zero-capacity"};

        NetOutBuffer out_buf {0};
        out_buf.Write<uint8_t>(static_cast<uint8_t>(0x5A));
        out_buf.Write<uint32_t>(0x0BADF00Du);
        out_buf.Write<float32_t>(1.25f);
        out_buf.Write<string>(payload);
        CHECK(out_buf.GetDataSize() == sizeof(uint8_t) + sizeof(uint32_t) + sizeof(float32_t) + sizeof(uint32_t) + payload.length());

        NetInBuffer in_buf {0};
        in_buf.AddData(out_buf.GetData());
        CHECK(in_buf.GetBufferedUnreadSize() == out_buf.GetDataSize());
        CHECK(in_buf.Read<uint8_t>() == static_cast<uint8_t>(0x5A));
        CHECK(in_buf.Read<uint32_t>() == 0x0BADF00Du);
        CHECK(in_buf.Read<float32_t>() == 1.25f);
        CHECK(in_buf.Read<string>() == payload);
        CHECK(in_buf.GetUnreadSize() == 0);
    }

    SECTION("GrowthAcrossMultipleCapacities")
    {
        uint32_t value_count {128};
        uint32_t initial_value {0x10203040u};

        NetOutBuffer out_buf {0};

        for (uint32_t i {0}; i < value_count; i++) {
            out_buf.Write<uint32_t>(initial_value + i);
        }

        CHECK(out_buf.GetDataSize() == value_count * sizeof(uint32_t));

        NetInBuffer in_buf {0};

        for (uint32_t i {0}; i < value_count; i++) {
            in_buf.AddData(out_buf.GetData().subspan(numeric_cast<size_t>(i) * sizeof(uint32_t), sizeof(uint32_t)));
        }

        CHECK(in_buf.GetBufferedUnreadSize() == value_count * sizeof(uint32_t));

        for (uint32_t i {0}; i < value_count; i++) {
            CHECK(in_buf.Read<uint32_t>() == initial_value + i);
        }

        CHECK(in_buf.GetUnreadSize() == 0);
    }

    SECTION("ShortFrameReadReportsPositionsFromBeforeReset")
    {
        // A ping that carries only the answer flag: the frame ends right after it, so the sender clock cannot be read
        NetOutBuffer out_buf {16};
        out_buf.StartMsg(NetMessage::Ping);
        out_buf.Write(true);
        out_buf.EndMsg();

        NetInBuffer in_buf {16};
        in_buf.AddData(out_buf.GetData());
        REQUIRE(in_buf.NeedProcess());
        REQUIRE(in_buf.ReadMsg() == NetMessage::Ping);
        CHECK(in_buf.Read<bool>());

        bool thrown {false};

        try {
            (void)in_buf.Read<int64_t>();
        }
        catch (const NetBufferException& ex) {
            thrown = true;

            // Requested length, read position, frame end and buffered end, as they were when the read failed
            const_span<string> params {ex.params()};
            REQUIRE(params.size() == 4);
            CHECK(params[0] == "8");
            CHECK(params[1] == "10");
            CHECK(params[2] == "10");
            CHECK(params[3] == "10");
        }

        CHECK(thrown);
        CHECK(in_buf.GetDataSize() == 0);
    }

    SECTION("FrameBeyondBufferedDataReportsEndFromBeforeReset")
    {
        NetOutBuffer out_buf {32};
        out_buf.StartMsg(NetMessage::Ping);
        out_buf.Write(false);
        out_buf.Write<int64_t>(1);
        out_buf.EndMsg();

        // The header announces the whole frame while only its first twelve bytes arrived
        NetInBuffer in_buf {32};
        in_buf.AddData(out_buf.GetData().subspan(0, 12));

        bool thrown {false};

        try {
            (void)in_buf.ReadMsg();
        }
        catch (const NetBufferException& ex) {
            thrown = true;

            const_span<string> params {ex.params()};
            REQUIRE(params.size() == 3);
            CHECK(params[0] == "18");
            CHECK(params[1] == "0");
            CHECK(params[2] == "12");
        }

        CHECK(thrown);
        CHECK(in_buf.GetDataSize() == 0);
    }

    SECTION("PropsCountBeyondFrameReportsUnreadFromBeforeReset")
    {
        NetOutBuffer out_buf {16};
        out_buf.Write<uint16_t>(5);
        out_buf.Write<uint16_t>(0);
        out_buf.Write<uint8_t>(0);

        NetInBuffer in_buf {16};
        in_buf.AddData(out_buf.GetData());

        vector<vector<uint8_t>> props_data {};
        bool thrown {false};

        try {
            in_buf.ReadPropsData(props_data);
        }
        catch (const NetBufferException& ex) {
            thrown = true;

            const_span<string> params {ex.params()};
            REQUIRE(params.size() == 2);
            CHECK(params[0] == "5");
            CHECK(params[1] == "3");
        }

        CHECK(thrown);
        CHECK(in_buf.GetDataSize() == 0);
    }
}

TEST_CASE("NetBufferAdversarial")
{
    // Deterministically corrupt frames through the full receive pipeline.
    // Parsing may succeed or throw a known exception, but must not over-read or hit UB
    SECTION("CorruptedFramesNeverOverread")
    {
        auto build_frame {[&](uint32_t variant) {
            NetOutBuffer out {16};
            out.StartMsg(NetMessage::RemoteCall);
            out.Write<uint32_t>(variant * 2654435761U);
            out.Write<string_view>(variant % 2 == 0 ? "payload-string" : "");
            out.Write<uint16_t>(static_cast<uint16_t>(variant));
            out.EndMsg();
            auto data {out.GetData()};
            return vector<uint8_t> {data.begin(), data.end()};
        }};

        uint32_t rng {0x1234567};
        auto next {[&rng]() {
            rng = rng * 1664525U + 1013904223U;
            return rng;
        }};

        int parsed {0};
        int threw {0};

        for (int iter {0}; iter < 5000; iter++) {
            auto frame {build_frame(static_cast<uint32_t>(iter))};

            // Every 8th frame is left intact as a control; the rest get 1..3 random bit flips
            if (iter % 8 != 0 && !frame.empty()) {
                int32_t flips {static_cast<int32_t>(next() % 3) + 1};

                for (int f {0}; f < flips; f++) {
                    frame[next() % frame.size()] ^= static_cast<uint8_t>(1U << (next() % 8));
                }
            }

            NetInBuffer in {16};
            in.AddData({frame.data(), frame.size()});

            try {
                if (in.NeedProcess()) {
                    (void)in.ReadMsg();
                    (void)in.Read<uint32_t>();
                    (void)in.Read<string>();
                    (void)in.Read<uint16_t>();
                    parsed++;
                }
            }
            catch (const std::exception&) {
                // Any malformed input must surface as a thrown engine exception, not a crash/overread
                threw++;
            }
        }

        CHECK(parsed > 0); // the intact control frames always parse
        CHECK(threw > 0); // corruption is actually detected on the malformed frames
        CHECK(parsed + threw <= 5000);
    }

    // Reject property block counts and sizes beyond buffered wire data before allocation.
    // Preserve well-formed round trips
    SECTION("PropsDataWireRoundtripAndCorruption")
    {
        vector<uint8_t> a {1, 2, 3, 4};
        vector<uint8_t> b {};
        vector<uint8_t> c {9, 9, 9};
        vector<nptr<const uint8_t>> ptrs {a.data(), b.data(), c.data()};
        vector<uint32_t> sizes {static_cast<uint32_t>(a.size()), static_cast<uint32_t>(b.size()), static_cast<uint32_t>(c.size())};

        NetOutBuffer out {16};
        out.WritePropsData(ptrs, sizes);

        NetInBuffer in {16};
        in.AddData(out.GetData());

        vector<vector<uint8_t>> read_back {};
        in.ReadPropsData(read_back);
        REQUIRE(read_back.size() == 3);
        CHECK(read_back[0] == a);
        CHECK(read_back[1] == b);
        CHECK(read_back[2] == c);

        // Malformed: one block declares 0xFFFFFFFF bytes with nothing behind it → reject before resize
        NetOutBuffer bad {16};
        bad.Write<uint16_t>(1);
        bad.Write<uint32_t>(0xFFFFFFFF);

        NetInBuffer bad_in {16};
        bad_in.AddData(bad.GetData());

        vector<vector<uint8_t>> bad_out {};
        CHECK_THROWS_AS(bad_in.ReadPropsData(bad_out), NetBufferException);
        CHECK(bad_in.GetDataSize() == 0); // buffer reset on rejection

        // Malformed: the block count far exceeds what the remaining bytes could possibly carry
        NetOutBuffer bad2 {16};
        bad2.Write<uint16_t>(0xFFFF);
        bad2.Write<uint32_t>(0); // only 4 trailing bytes, nowhere near 0xFFFF blocks

        NetInBuffer bad2_in {16};
        bad2_in.AddData(bad2.GetData());

        vector<vector<uint8_t>> bad2_out {};
        CHECK_THROWS_AS(bad2_in.ReadPropsData(bad2_out), NetBufferException);
    }
}

TEST_CASE("NetBufferPromotesOnlyCompletePingsWhilePreservingDeferredFrames")
{
    NetOutBuffer output {32};
    output.StartMsg(NetMessage::RemoteCall);
    output.Write<int32_t>(11);
    output.EndMsg();
    output.StartMsg(NetMessage::Ping);
    output.Write(false);
    output.Write<int64_t>(101);
    output.EndMsg();
    size_t first_end {output.GetDataSize()};
    output.StartMsg(NetMessage::RemoteCall);
    output.Write<int32_t>(22);
    output.EndMsg();
    output.StartMsg(NetMessage::Ping);
    output.Write(true);
    output.Write<int64_t>(102);
    output.EndMsg();

    NetInBuffer input {32};
    auto bytes {output.GetData()};
    input.AddData(bytes.first(first_end - 1));
    CHECK_FALSE(input.PromoteQueuedPing());
    CHECK(input.GetReadPos() == 0);

    input.AddData(bytes.subspan(first_end - 1, bytes.size() - first_end));
    REQUIRE(input.PromoteQueuedPing());
    REQUIRE(input.ReadMsg() == NetMessage::Ping);
    CHECK_FALSE(input.Read<bool>());
    CHECK(input.Read<int64_t>() == 101);
    CHECK_FALSE(input.PromoteQueuedPing());

    input.ShrinkReadBuf();
    input.AddData(bytes.last(1));
    REQUIRE(input.PromoteQueuedPing());
    REQUIRE(input.ReadMsg() == NetMessage::Ping);
    CHECK(input.Read<bool>());
    CHECK(input.Read<int64_t>() == 102);
    CHECK_FALSE(input.PromoteQueuedPing());

    REQUIRE(input.ReadMsg() == NetMessage::RemoteCall);
    CHECK(input.Read<int32_t>() == 11);
    REQUIRE(input.NeedProcess());
    REQUIRE(input.ReadMsg() == NetMessage::RemoteCall);
    CHECK(input.Read<int32_t>() == 22);
    CHECK_FALSE(input.NeedProcess());
}

TEST_CASE("NetBufferPingSearchStopsAtAnInvalidHeaderAndResets")
{
    NetOutBuffer ping {32};
    ping.StartMsg(NetMessage::Ping);
    ping.Write(true);
    ping.Write<int64_t>(103);
    ping.EndMsg();

    NetOutBuffer invalid {32};
    invalid.StartMsg(NetMessage::RemoteCall);
    invalid.Write<int32_t>(33);
    invalid.EndMsg();
    invalid.Write<uint32_t>(0);

    NetInBuffer input {32};
    input.AddData(invalid.GetData());
    input.AddData(ping.GetData());
    CHECK_FALSE(input.PromoteQueuedPing());
    REQUIRE(input.ReadMsg() == NetMessage::RemoteCall);
    CHECK(input.Read<int32_t>() == 33);
    CHECK_THROWS_AS(input.NeedProcess(), UnknownMessageException);

    input.AddData(ping.GetData());
    REQUIRE(input.PromoteQueuedPing());
    REQUIRE(input.ReadMsg() == NetMessage::Ping);
    CHECK_THROWS_AS(input.PromoteQueuedPing(), NetBufferException);
}

TEST_CASE("NetBufferQueuedFrameDiagnostics", "[rpc-runtime]")
{
    NetOutBuffer output {32};
    output.StartMsg(NetMessage::RemoteCall);
    output.Write<hstring::hash_t>(0x100000017ULL);
    output.Write<int32_t>(0);
    output.EndMsg();
    size_t first_size {output.GetDataSize()};

    SECTION("A fragment becomes queued only when its final byte arrives")
    {
        NetInBuffer input {32};
        auto bytes {output.GetData()};
        input.AddData(bytes.first(first_size - 1));
        CHECK_FALSE(input.PeekQueuedMessage());
        CHECK(input.GetReadPos() == 0);
        CHECK(input.GetBufferedUnreadSize() == first_size - 1);
        input.AddData(bytes.last(1));
        auto queued {input.PeekQueuedMessage()};
        REQUIRE(queued);
        CHECK(queued->PrefixBytes == first_size);
        CHECK(queued->RemoteCallHash == 0x100000017ULL);
        CHECK(input.GetReadPos() == 0);
    }

    SECTION("Peeking skips a live frame without consuming its unread payload")
    {
        output.StartMsg(NetMessage::RemoteCall);
        output.Write<hstring::hash_t>(0x200000019ULL);
        output.Write<int32_t>(0);
        output.EndMsg();
        NetInBuffer input {32};
        input.AddData(output.GetData());
        REQUIRE(input.ReadMsg() == NetMessage::RemoteCall);
        size_t read_pos {input.GetReadPos()};
        auto queued {input.PeekQueuedMessage()};
        REQUIRE(queued);
        CHECK(queued->RemoteCallHash == 0x200000019ULL);
        CHECK(queued->PrefixBytes == output.GetDataSize() - read_pos);
        CHECK(input.GetReadPos() == read_pos);
        CHECK(input.Read<hstring::hash_t>() == 0x100000017ULL);
        CHECK(input.Read<int32_t>() == 0);
        input.ShrinkReadBuf();
        queued = input.PeekQueuedMessage();
        REQUIRE(queued);
        CHECK(queued->PrefixBytes == output.GetDataSize() - first_size);
        CHECK(input.ReadMsg() == NetMessage::RemoteCall);
        CHECK(input.Read<hstring::hash_t>() == 0x200000019ULL);
        CHECK(input.Read<int32_t>() == 0);
        CHECK_FALSE(input.NeedProcess());
    }

    SECTION("Diagnostic peeks leave malformed-input rejection to the processing owner")
    {
        NetOutBuffer malformed {16};
        malformed.Write<uint32_t>(0);
        malformed.Write<uint32_t>(9);
        malformed.Write(NetMessage::Ping);
        NetInBuffer input {16};
        input.AddData(malformed.GetData());
        CHECK_FALSE(input.PeekQueuedMessage());
        CHECK(input.GetReadPos() == 0);
        CHECK(input.GetBufferedUnreadSize() == malformed.GetDataSize());
        CHECK_THROWS(input.NeedProcess());
    }
}

FO_END_NAMESPACE
