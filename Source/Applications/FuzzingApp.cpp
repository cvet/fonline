// FOnline Engine
// SPDX-License-Identifier: MIT

#ifndef FO_TESTING_APP
#error FO_TESTING_APP is not defined
#endif

#if !FO_TESTING_APP
#error FO_TESTING_APP is not enabled
#endif

#include "Common.h"

#include "AnyData.h"
#include "ConfigFile.h"
#include "HashedString.h"
#include "NetBuffer.h"
#include "NetworkUdp.h"
#include "SecureChannel.h"
#include "TextPack.h"

FO_BEGIN_NAMESPACE

// Parsers of data that comes from outside the process. libFuzzer grows the inputs by code coverage, and a sanitizer
// report, a hang or a foreign exception is a finding; an engine exception is how a parser rejects bad input
struct FuzzTarget
{
    string_view Name {};
    void (*Run)(const_span<uint8_t> data) {};
};

static void FuzzNetBuffer(const_span<uint8_t> data);
static void FuzzUdpPacket(const_span<uint8_t> data);
static void FuzzSecureChannel(const_span<uint8_t> data);
static void FuzzConfigFile(const_span<uint8_t> data);
static void FuzzAnyData(const_span<uint8_t> data);
static void ReadNetMessageBody(NetInBuffer& in_buf, NetMessage msg);
static auto MakeText(const_span<uint8_t> data) -> string;

static constexpr array<FuzzTarget, 5> FUZZ_TARGETS {{
    {.Name = "NetBuffer", .Run = FuzzNetBuffer},
    {.Name = "UdpPacket", .Run = FuzzUdpPacket},
    {.Name = "SecureChannel", .Run = FuzzSecureChannel},
    {.Name = "ConfigFile", .Run = FuzzConfigFile},
    {.Name = "AnyData", .Run = FuzzAnyData},
}};

static nptr<const FuzzTarget> ActiveTarget {};

static void FuzzNetBuffer(const_span<uint8_t> data)
{
    if (data.empty()) {
        return;
    }

    NetInBuffer in_buf {16};
    in_buf.SetMaxMsgLen(size_t {1} << 20);
    in_buf.SetMaxBufLen(size_t {1} << 22);

    // Half of the inputs arrive inside a valid frame, or the fuzzer would rarely get past the frame header
    if ((data[0] & 1) != 0) {
        NetOutBuffer out_buf {16};
        out_buf.StartMsg(static_cast<NetMessage>(data[0] >> 1));
        out_buf.Push(data.subspan(1));
        out_buf.EndMsg();
        in_buf.AddData(out_buf.GetData());
    }
    else {
        in_buf.AddData(data.subspan(1));
    }

    while (in_buf.NeedProcess()) {
        ReadNetMessageBody(in_buf, in_buf.ReadMsg());
        in_buf.ShrinkReadBuf();
    }
}

static void ReadNetMessageBody(NetInBuffer& in_buf, NetMessage msg)
{
    static hash_storage hashes {};

    switch (static_cast<uint32_t>(msg) % 5) {
    case 0: {
        vector<vector<uint8_t>> props {};
        in_buf.ReadPropsData(props);
        break;
    }
    case 1: {
        TextPack texts {&hashes};
        (void)ReadTextList(in_buf, hashes, texts);
        break;
    }
    case 2:
        (void)in_buf.Read<bool>();
        (void)in_buf.Read<string>();
        (void)in_buf.Read<hstring>(hashes);
        break;
    case 3:
        (void)in_buf.PeekQueuedMessage();
        (void)in_buf.PromoteQueuedPing();
        break;
    default:
        (void)in_buf.Read<uint64_t>();
        break;
    }
}

static void FuzzUdpPacket(const_span<uint8_t> data)
{
    UdpPacketInfo packet {};
    (void)TryParseUdpPacket(data, packet);
}

static void FuzzSecureChannel(const_span<uint8_t> data)
{
    static SecureChannelIdentity identity {crypto::key_bytes {1, 2, 3}};

    SecureChannel server {identity};
    vector<uint8_t> plaintext {};
    server.Receive(data, plaintext);
}

static void FuzzConfigFile(const_span<uint8_t> data)
{
    ConfigFile config {MakeText(data)};
}

static void FuzzAnyData(const_span<uint8_t> data)
{
    if (data.empty()) {
        return;
    }

    bool as_dict {(data[0] & 1) != 0};
    bool as_array {(data[0] & 2) != 0};
    auto value_type {static_cast<AnyData::ValueType>((data[0] >> 2) % 4)};
    (void)AnyData::ParseValue(MakeText(data.subspan(1)), as_dict, as_array, value_type);
}

static auto MakeText(const_span<uint8_t> data) -> string
{
    string text {};
    text.reserve(data.size());

    for (uint8_t byte : data) {
        text += std::bit_cast<char>(byte);
    }

    return text;
}

FO_END_NAMESPACE

FO_USING_NAMESPACE();

// Every target keeps a corpus of its own, so a run fuzzes the one named by --target. libFuzzer skips such options
extern "C" int LLVMFuzzerInitialize(int* argc, char*** argv)
{
    static constexpr string_view TARGET_OPTION {"--target="};

    span<char*> args {*argv, numeric_cast<size_t>(*argc)};
    string target_name {};

    for (string_view arg : args) {
        if (arg == "--list-targets") {
            for (const FuzzTarget& target : FUZZ_TARGETS) {
                std::cout << target.Name << '\n';
            }

            std::exit(0);
        }
        if (arg.starts_with(TARGET_OPTION)) {
            target_name = arg.substr(TARGET_OPTION.size());
        }
    }

    for (const FuzzTarget& target : FUZZ_TARGETS) {
        if (target.Name == target_name) {
            ActiveTarget = &target;
            return 0;
        }
    }

    std::cerr << "Unknown fuzz target '" << target_name << "', pass --target=<name> from --list-targets\n";
    std::exit(2);
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    try {
        ActiveTarget->Run(const_span<uint8_t> {data, size});
    }
    catch (const BaseEngineException&) {
        return 0;
    }

    return 0;
}
