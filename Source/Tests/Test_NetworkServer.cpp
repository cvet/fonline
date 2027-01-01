// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "NetSockets.h"
#include "NetworkServer.h"
#include "ServerConnection.h"
#include "Test_BakerHelpers.h"

#if FO_LINUX
#include <sys/resource.h>
#endif

#if FO_HAVE_WEB_SOCKETS
#define ASIO_STANDALONE 1
#define ASIO_NO_DEPRECATED 1
#include "asio.hpp"
#define _WEBSOCKETPP_CPP11_FUNCTIONAL_ // NOLINT(clang-diagnostic-reserved-macro-identifier, bugprone-reserved-identifier)
#define _WEBSOCKETPP_CPP11_SYSTEM_ERROR_ // NOLINT(clang-diagnostic-reserved-macro-identifier, bugprone-reserved-identifier)
#define _WEBSOCKETPP_CPP11_RANDOM_DEVICE_ // NOLINT(clang-diagnostic-reserved-macro-identifier, bugprone-reserved-identifier)
#define _WEBSOCKETPP_CPP11_MEMORY_ // NOLINT(clang-diagnostic-reserved-macro-identifier, bugprone-reserved-identifier)
#define _WEBSOCKETPP_CPP11_STL_ // NOLINT(clang-diagnostic-reserved-macro-identifier, bugprone-reserved-identifier)
// LibreSSL intentionally replaces overlapping WinCrypt names, including after Windows.h in a unity batch
#define LIBRESSL_DISABLE_OVERRIDE_WINCRYPT_DEFINES_WARNING
FO_DISABLE_WARNINGS_PUSH()
#include "asio/ssl.hpp"
#include "openssl/ec.h"
#include "openssl/pem.h"
#include "openssl/rsa.h"
#include "openssl/x509.h"
#include "websocketpp/client.hpp"
#include "websocketpp/config/asio_no_tls_client.hpp"
FO_DISABLE_WARNINGS_POP()
#endif

FO_BEGIN_NAMESPACE

namespace
{
    static std::atomic_uint16_t TestServerPort {27100};

    // Windows lets a wildcard listener start on a port another process holds on the loopback address, and that process
    // then takes the connections, so such a port is skipped before a test server sees it
    static auto TakeTestPort() -> uint16_t
    {
        FO_VERIFY_AND_THROW(net_sockets::startup(), "Can't start the socket layer");

        for (int32_t attempt {0}; attempt != 64; ++attempt) {
            uint16_t port {TestServerPort.fetch_add(1)};
            tcp_server probe {};

            if (probe.listen("127.0.0.1", port)) {
                return port;
            }
        }

        throw GenericException("No free loopback port for a network test");
    }

    template<typename Predicate>
    auto WaitForCondition(Predicate&& predicate, std::chrono::milliseconds timeout = std::chrono::milliseconds {1000}) -> bool
    {
        auto deadline {std::chrono::steady_clock::now() + timeout};

        while (std::chrono::steady_clock::now() < deadline) {
            if (predicate()) {
                return true;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds {5});
        }

        return predicate();
    }

    static auto MakeServerNetworkSettings() -> GlobalSettings
    {
        auto settings {GlobalSettings(false)};

        settings.SetupDefaultSettings();
        settings.ApplyAutoSettings({});

        BakerTests::ApplySelfContainedServerSettings(settings);

        return settings;
    }

    // Exposes the protected send path so the disconnect contract can be exercised without a transport
    class SendProbeConnection final : public NetworkServerConnection
    {
    public:
        explicit SendProbeConnection(ptr<ServerNetworkSettings> settings, bool reenter = false) :
            NetworkServerConnection(settings),
            _reenter {reenter}
        {
        }

        using NetworkServerConnection::RegisterDelivery;
        using NetworkServerConnection::SendCallback;

        void Receive(const_span<uint8_t> buf) { ReceiveCallback(buf); }
        auto GetTransportCloseCount() const -> uint32_t { return _transportCloses.load(); }

    private:
        void DispatchImpl() override { }
        void DisconnectImpl() override
        {
            _transportCloses.fetch_add(1);

            if (_reenter) {
                Disconnect();
            }
        }

        bool _reenter;
        std::atomic<uint32_t> _transportCloses {};
    };

    static auto MakeTestChannelKey(uint8_t fill) -> crypto::key_bytes
    {
        crypto::key_bytes secret_key {};
        secret_key.fill(fill);
        return secret_key;
    }

    // Plays the client half of the handshake against a connection whose transport the test drives by hand
    static auto EstablishClientChannel(SendProbeConnection& net_connection, const crypto::key_bytes& server_public_key) -> unique_ptr<SecureChannel>
    {
        vector<crypto::key_bytes> server_keys {server_public_key};
        auto client_channel {safe_alloc::make_unique<SecureChannel>(server_keys)};

        vector<uint8_t> offer {};
        client_channel->TakeHandshakeOutput(offer);
        net_connection.Receive(offer);

        vector<uint8_t> answer {net_connection.SendCallback()};
        vector<uint8_t> plaintext {};
        client_channel->Receive(answer, plaintext);

        FO_VERIFY_AND_THROW(client_channel->IsEstablished(), "Test client channel did not complete its handshake");
        FO_VERIFY_AND_THROW(plaintext.empty(), "Test server sent data before the client spoke");
        return client_channel;
    }

    // Gets new data right after it has answered that there is none, and nobody else dispatches the connection
    static auto MakeLateSender(NetworkServerConnection& connection) -> NetworkServerConnection::AsyncSendCallback
    {
        return [&connection, call_count = 0]() mutable -> vector<uint8_t> {
            switch (call_count++) {
            case 0:
                connection.Dispatch();
                return {};
            case 1:
                return {1, 2, 3};
            default:
                return {};
            }
        };
    }

    // A port another process or an outgoing socket happens to hold is skipped instead of failing the test
    static auto StartAsioServerOnFreePort(GlobalSettings& settings, uint16_t& port, const copyable_function<void(shared_ptr<NetworkServerConnection>)>& callback) -> unique_ptr<NetworkServer>
    {
        string startup_error {};

        for (int32_t attempt {0}; attempt != 64; ++attempt) {
            port = TakeTestPort();
            BakerTests::OverrideSetting(settings.Network.ServerPort, port);

            try {
                return NetworkServer::StartAsioServer(&settings, callback);
            }
            catch (const std::exception& ex) {
                startup_error = ex.what();
            }
        }

        throw GenericException("No free port for a test TCP server", startup_error);
    }

#if FO_LINUX && !FO_UNDEFINED_SANITIZER
    // Leaves the process without a single free descriptor, which makes the next accept fail as on an overloaded host.
    // The undefined behavior sanitizer checks pointers through a pipe and ends the process when it cannot open one
    class DescriptorExhaustion final
    {
    public:
        DescriptorExhaustion()
        {
            FO_VERIFY_AND_THROW(::getrlimit(RLIMIT_NOFILE, &_previousLimit) == 0, "Can't read the descriptor limit");

            int32_t lowest_free {::dup(0)};
            FO_VERIFY_AND_THROW(lowest_free >= 0, "Can't probe the lowest free descriptor");
            ::close(lowest_free);

            rlimit lowered_limit {_previousLimit};
            lowered_limit.rlim_cur = numeric_cast<rlim_t>(lowest_free);
            FO_VERIFY_AND_THROW(::setrlimit(RLIMIT_NOFILE, &lowered_limit) == 0, "Can't lower the descriptor limit");
        }
        DescriptorExhaustion(const DescriptorExhaustion&) = delete;
        DescriptorExhaustion(DescriptorExhaustion&&) noexcept = delete;
        auto operator=(const DescriptorExhaustion&) = delete;
        auto operator=(DescriptorExhaustion&&) noexcept = delete;
        ~DescriptorExhaustion() { ::setrlimit(RLIMIT_NOFILE, &_previousLimit); }

    private:
        rlimit _previousLimit {};
    };

    auto GetProcessCpuTime() -> std::chrono::microseconds
    {
        rusage usage {};
        FO_VERIFY_AND_THROW(::getrusage(RUSAGE_SELF, &usage) == 0, "Can't read the processor time of the process");

        return std::chrono::seconds {usage.ru_utime.tv_sec + usage.ru_stime.tv_sec} + std::chrono::microseconds {usage.ru_utime.tv_usec + usage.ru_stime.tv_usec};
    }
#endif
}

TEST_CASE("NetworkServerStopsPullingOutgoingDataAfterDisconnect")
{
    auto settings {MakeServerNetworkSettings()};

    auto conn {safe_alloc::make_shared<SendProbeConnection>(&settings)};
    size_t send_calls {0};
    vector<uint8_t> payload {7, 8, 9};

    conn->SetAsyncCallbacks(
        [&]() -> vector<uint8_t> {
            send_calls++;
            return payload;
        },
        [](const_span<uint8_t>) {}, []() {});

    vector<uint8_t> output {conn->SendCallback()};

    CHECK(send_calls == 1);
    CHECK(output == payload);

    conn->Disconnect();

    // The transport can outlive its sender, so a disconnected connection must not request more data
    output = conn->SendCallback();

    CHECK(send_calls == 1);
    CHECK(output.empty());
}

TEST_CASE("NetworkTransportClosureDoesNotWaitForCallbacks", "[rpc-runtime]")
{
    bool receive {};
    bool reenter {};

    SECTION("A sender remains blocked while the transport closes")
    {
    }
    SECTION("A receiver remains blocked while the transport closes")
    {
        receive = true;
    }
    SECTION("A nested close does not wait on the blocked sender")
    {
        reenter = true;
    }

    auto settings {MakeServerNetworkSettings()};
    auto connection {safe_alloc::make_shared<SendProbeConnection>(&settings, reenter)};
    std::atomic<bool> release {};
    std::atomic<uint32_t> notifications {};
    std::promise<void> entered {};
    auto entered_future {entered.get_future()};
    std::promise<void> requested {};
    auto requested_future {requested.get_future()};
    std::promise<void> cleanup_entered {};
    std::promise<void> cleaned {};
    auto cleanup_entered_future {cleanup_entered.get_future()};
    auto cleaned_future {cleaned.get_future()};
    auto block {[&] {
        entered.set_value();

        while (!release.load()) {
            coarse_sleep(std::chrono::milliseconds {1});
        }
    }};
    connection->SetAsyncCallbacks(
        [&]() -> vector<uint8_t> {
            if (!receive) {
                block();
            }

            return {};
        },
        [&](const_span<uint8_t>) {
            if (receive) {
                block();
            }
        },
        [&] { notifications.fetch_add(1); });
    std::thread callback_worker {[&] {
        if (receive) {
            connection->Receive(vector<uint8_t> {1});
        }
        else {
            (void)connection->SendCallback();
        }
    }};
    std::thread request_worker {};
    std::thread cleanup_worker {};
    auto cleanup {scope_exit([&]() noexcept {
        release.store(true);

        for (auto worker : {std::ref(callback_worker), std::ref(request_worker), std::ref(cleanup_worker)}) {
            if (worker.get().joinable()) {
                worker.get().join();
            }
        }

        safe_call([&] { connection->Disconnect(); });
    })};
    REQUIRE(entered_future.wait_for(std::chrono::seconds {5}) == std::future_status::ready);
    request_worker = std::thread([&] {
        try {
            connection->RequestDisconnect();
            requested.set_value();
        }
        catch (...) {
            requested.set_exception(std::current_exception());
        }
    });
    bool requested_ready {requested_future.wait_for(std::chrono::seconds {5}) == std::future_status::ready};
    REQUIRE(requested_ready);
    requested_future.get();
    CHECK(connection->IsDisconnected());
    CHECK(connection->GetTransportCloseCount() == 1);
    CHECK(notifications.load() == 0);
    connection->RequestDisconnect();
    CHECK(connection->GetTransportCloseCount() == 1);

    cleanup_worker = std::thread([&] {
        cleanup_entered.set_value();

        try {
            connection->Disconnect();
            cleaned.set_value();
        }
        catch (...) {
            cleaned.set_exception(std::current_exception());
        }
    });
    REQUIRE(cleanup_entered_future.wait_for(std::chrono::seconds {5}) == std::future_status::ready);
    CHECK(cleaned_future.wait_for(std::chrono::milliseconds {20}) == std::future_status::timeout);
    CHECK(notifications.load() == 0);
    release.store(true);
    REQUIRE(cleaned_future.wait_for(std::chrono::seconds {5}) == std::future_status::ready);
    cleaned_future.get();
    CHECK(notifications.load() == 1);
    connection->Disconnect();
    CHECK(notifications.load() == 1);
}

TEST_CASE("ServerConnectionRecordsWhyItWasDisconnected")
{
    static constexpr DisconnectReason ALL_REASONS[] {DisconnectReason::None, DisconnectReason::ClientClosed, DisconnectReason::InactivityTimeout, DisconnectReason::PingTimeout, DisconnectReason::LoginTimeout, DisconnectReason::ProtocolError, DisconnectReason::UpdaterError, DisconnectReason::ServerShutdown, DisconnectReason::ScriptRequest, DisconnectReason::LoginFailed, DisconnectReason::ReplacedByReconnect, DisconnectReason::RpcRuntimeLimit};

    SECTION("every reason is named, so a new one cannot silently degrade a log line to \"unknown\"")
    {
        set<string_view> names {};

        for (DisconnectReason reason : ALL_REASONS) {
            string_view name {GetDisconnectReasonName(reason)};

            INFO(static_cast<int32_t>(reason));
            CHECK(name != "unknown");
            CHECK(names.insert(name).second);
        }
    }

    SECTION("a live connection has no reason yet")
    {
        auto settings {MakeServerNetworkSettings()};
        SecureChannelIdentity identity {MakeTestChannelKey(0x42)};
        auto net_connection {safe_alloc::make_shared<SendProbeConnection>(&settings)};
        auto connection {safe_alloc::make_unique<ServerConnection>(&settings, net_connection, identity)};

        CHECK(connection->GetDisconnectReason() == DisconnectReason::None);
    }

    SECTION("the peer going away on its own is recorded as a client-side close")
    {
        auto settings {MakeServerNetworkSettings()};
        SecureChannelIdentity identity {MakeTestChannelKey(0x42)};
        auto net_connection {safe_alloc::make_shared<SendProbeConnection>(&settings)};
        auto connection {safe_alloc::make_unique<ServerConnection>(&settings, net_connection, identity)};

        net_connection->Disconnect();

        CHECK(connection->GetDisconnectReason() == DisconnectReason::ClientClosed);
    }

    SECTION("the deciding path wins over the transport teardown that follows it")
    {
        auto settings {MakeServerNetworkSettings()};
        SecureChannelIdentity identity {MakeTestChannelKey(0x42)};
        auto net_connection {safe_alloc::make_shared<SendProbeConnection>(&settings)};
        auto connection {safe_alloc::make_unique<ServerConnection>(&settings, net_connection, identity)};

        // The transport close callback records ClientClosed of its own accord; without first-wins that
        // generic cause would bury the real one and the logout would read as a player who simply left
        connection->HardDisconnect(DisconnectReason::PingTimeout);

        CHECK(connection->GetDisconnectReason() == DisconnectReason::PingTimeout);

        connection->HardDisconnect(DisconnectReason::ServerShutdown);

        CHECK(connection->GetDisconnectReason() == DisconnectReason::PingTimeout);
    }
}

TEST_CASE("ServerConnectionCountsOnlyNewUpdateBytesAsLoginProgress")
{
    auto settings {MakeServerNetworkSettings()};

    BakerTests::OverrideSetting(settings.ServerNetwork.LoginTimeoutMs, 100);

    SecureChannelIdentity identity {MakeTestChannelKey(0x42)};
    auto net_connection {safe_alloc::make_shared<SendProbeConnection>(&settings)};
    auto connection {safe_alloc::make_unique<ServerConnection>(&settings, net_connection, identity)};
    nanotime first_progress {timespan {std::chrono::milliseconds {1050}}};
    nanotime replay_time {timespan {std::chrono::milliseconds {1075}}};
    nanotime overlap_progress {timespan {std::chrono::milliseconds {1100}}};
    nanotime late_replay_time {timespan {std::chrono::milliseconds {1125}}};
    nanotime disjoint_progress {timespan {std::chrono::milliseconds {1150}}};
    nanotime next_file_progress {timespan {std::chrono::milliseconds {1200}}};
    nanotime timeout_time {timespan {std::chrono::milliseconds {1300}}};

    // The progress clock starts when the transport is created
    nanotime initial_time {connection->GetDiagnostics().LastLoginProgressTime};

    connection->RegisterUpdateFileProgress(1, 10, 0, replay_time);
    CHECK(connection->GetDiagnostics().LastLoginProgressTime == initial_time);

    connection->RegisterUpdateFileProgress(1, 10, 10, first_progress);
    CHECK(connection->GetDiagnostics().LastLoginProgressTime == first_progress);

    connection->RegisterUpdateFileProgress(1, 10, 10, replay_time);
    connection->RegisterUpdateFileProgress(1, 12, 3, replay_time);
    CHECK(connection->GetDiagnostics().LastLoginProgressTime == first_progress);

    connection->RegisterUpdateFileProgress(1, 15, 10, overlap_progress);
    CHECK(connection->GetDiagnostics().LastLoginProgressTime == overlap_progress);

    connection->RegisterUpdateFileProgress(1, 10, 15, late_replay_time);
    CHECK(connection->GetDiagnostics().LastLoginProgressTime == overlap_progress);

    connection->RegisterUpdateFileProgress(1, 30, 5, disjoint_progress);
    CHECK(connection->GetDiagnostics().LastLoginProgressTime == disjoint_progress);

    connection->RegisterUpdateFileProgress(2, 10, 10, next_file_progress);
    CHECK(connection->GetDiagnostics().LastLoginProgressTime == next_file_progress);

    connection->RegisterUpdateFileProgress(2, 10, 10, timeout_time);
    CHECK(connection->GetDiagnostics().LastLoginProgressTime == next_file_progress);
    CHECK(connection->IsLoginTimedOut(timeout_time));
}

TEST_CASE("ServerConnectionBoundsServedUpdateRanges")
{
    auto settings {MakeServerNetworkSettings()};

    BakerTests::OverrideSetting(settings.ServerNetwork.LoginTimeoutMs, 100);

    SecureChannelIdentity identity {MakeTestChannelKey(0x42)};
    auto net_connection {safe_alloc::make_shared<SendProbeConnection>(&settings)};
    auto connection {safe_alloc::make_unique<ServerConnection>(&settings, net_connection, identity)};
    nanotime base_time {timespan {std::chrono::seconds {10}}};

    // Disjoint one-byte ranges at even offsets fill the tracked set
    for (int32_t i {0}; i < 1024; i++) {
        nanotime time {base_time + std::chrono::milliseconds {i}};
        connection->RegisterUpdateFileProgress(1, numeric_cast<uint64_t>(i) * 2, 1, time);
        REQUIRE(connection->GetDiagnostics().LastLoginProgressTime == time);
    }

    nanotime capped_progress {base_time + std::chrono::seconds {2}};
    nanotime gap_replay {base_time + std::chrono::seconds {3}};
    nanotime old_gap_replay {base_time + std::chrono::seconds {4}};

    // Past the limit a new byte still counts, but absorbs the gap to its neighbour instead of adding a range
    connection->RegisterUpdateFileProgress(1, 2048, 1, capped_progress);
    CHECK(connection->GetDiagnostics().LastLoginProgressTime == capped_progress);

    connection->RegisterUpdateFileProgress(1, 2047, 1, gap_replay);
    CHECK(connection->GetDiagnostics().LastLoginProgressTime == capped_progress);

    // Gaps below the absorbed one stay unserved
    connection->RegisterUpdateFileProgress(1, 1, 1, old_gap_replay);
    CHECK(connection->GetDiagnostics().LastLoginProgressTime == old_gap_replay);
}

TEST_CASE("ServerConnectionSizesUpdatePortionsToTheMeasuredLink")
{
    auto settings {MakeServerNetworkSettings()};

    // A response is sized to drain within a quarter of the ping interval, one second here
    BakerTests::OverrideSetting(settings.ServerNetwork.PingPeriodMs, 4000);

    SecureChannelIdentity identity {MakeTestChannelKey(0x42)};
    auto net_connection {safe_alloc::make_shared<SendProbeConnection>(&settings)};
    auto connection {safe_alloc::make_unique<ServerConnection>(&settings, net_connection, identity)};
    constexpr uint64_t probe_size {ServerConnection::UPDATE_PORTION_PROBE_SIZE};
    constexpr uint64_t max_size {64 * probe_size};
    constexpr uint64_t file_size {1024 * probe_size};
    nanotime time {timespan {std::chrono::seconds {10}}};

    // The client asks again once the previous response has arrived, so the pause is its delivery time
    auto request {[&](uint64_t requested_size, int32_t delivery_ms) {
        time = time + std::chrono::milliseconds {delivery_ms};
        return connection->TakeUpdatePortionSize(requested_size, max_size, time);
    }};

    // Nothing is known about the link yet
    CHECK(request(file_size, 0) == probe_size);

    // The probe took four fifths of the share, so a quarter more fits
    CHECK(request(file_size, 800) == probe_size * 5 / 4);

    // A small response can look instant, so each step at most doubles what has really arrived
    CHECK(request(file_size, 1) == probe_size * 5 / 2);
    CHECK(request(100, 1) == 100);
    CHECK(request(file_size, 1) == probe_size * 5);
    CHECK(request(file_size, 1) == probe_size * 10);
    CHECK(request(file_size, 1) == probe_size * 20);
    CHECK(request(file_size, 1) == probe_size * 40);
    CHECK(request(file_size, 1) == max_size);
    CHECK(request(file_size, 1000) == max_size);

    // The link slows down: a response that took four times the share is followed by a quarter of it
    CHECK(request(file_size, 4000) == max_size / 4);

    // A short tail that arrives in time says nothing about the link
    CHECK(request(100, 1000) == 100);
    CHECK(request(file_size, 50) == max_size / 4);

    // A late tail does, and the size never drops below the probe
    CHECK(request(100, 1000) == 100);
    CHECK(request(file_size, 2000) == probe_size);
    CHECK(request(file_size, 8000) == probe_size);

    // A request smaller than the limit is served whole, and an empty response measures nothing
    CHECK(request(10, 500) == 10);
    CHECK(request(0, 100) == 0);
    CHECK(request(file_size, 60000) == 2 * probe_size);

    // A configured maximum below the probe bounds the probe too
    auto small_connection {safe_alloc::make_unique<ServerConnection>(&settings, safe_alloc::make_shared<SendProbeConnection>(&settings), identity)};
    CHECK(small_connection->TakeUpdatePortionSize(file_size, 1000, time) == 1000);
}

TEST_CASE("ServerConnectionWaitsForAPeerThatStillTakesAnUpdaterResponse")
{
    auto settings {MakeServerNetworkSettings()};
    BakerTests::OverrideSetting(settings.ServerNetwork.PingPeriodMs, 4000);
    BakerTests::OverrideSetting(settings.ServerNetwork.InactivityTimeoutMs, 10000);

    SecureChannelIdentity identity {MakeTestChannelKey(0x42)};
    auto net_connection {safe_alloc::make_shared<SendProbeConnection>(&settings)};
    auto connection {safe_alloc::make_unique<ServerConnection>(&settings, net_connection, identity)};
    nanotime start {timespan {std::chrono::seconds {10}}};
    auto at {[start](int32_t ms) { return start + std::chrono::milliseconds {ms}; }};
    connection->RegisterActivity(start);

    // Progress of ordinary output says nothing about an updater response
    net_connection->RegisterDelivery(at(9000));
    CHECK_FALSE(connection->IsUpdateDelivering(at(9000)));
    CHECK(connection->IsInactive(at(10000)));

    // Fresh progress of a response outweighs the silence, and one ping interval without it does not
    CHECK(connection->TakeUpdatePortionSize(1000, 1000, start) == 1000);
    CHECK(connection->IsUpdateDelivering(at(12999)));
    CHECK_FALSE(connection->IsInactive(at(12999)));
    CHECK_FALSE(connection->IsUpdateDelivering(at(13000)));
    CHECK(connection->IsInactive(at(13000)));

    // A login ends the updater session together with its allowance
    connection->ClearUpdateOutputLimit();
    CHECK_FALSE(connection->IsUpdateDelivering(at(12999)));
}

TEST_CASE("ServerConnectionLatchesInputOverflowForItsOwningWorker")
{
    auto settings {MakeServerNetworkSettings()};

    BakerTests::OverrideSetting(settings.ServerNetwork.MaxMessageSize, 64);
    BakerTests::OverrideSetting(settings.ServerNetwork.MaxBufferedInputSize, 64);

    SecureChannelIdentity identity {MakeTestChannelKey(0x42)};
    auto net_connection {safe_alloc::make_shared<SendProbeConnection>(&settings)};
    auto connection {safe_alloc::make_unique<ServerConnection>(&settings, net_connection, identity)};
    unique_ptr<SecureChannel> client_channel {EstablishClientChannel(*net_connection, identity.GetPublicKey())};

    CHECK_FALSE(connection->IsInputRejected());

    // An escaping overflow would unwind the transport read chain before it re-arms, and disconnecting
    // from here would deadlock on the receive lock the callback already holds
    vector<uint8_t> flood {vector<uint8_t>(128, uint8_t {0xAB})};
    vector<uint8_t> sealed_flood {};
    client_channel->Seal(flood, sealed_flood);

    CHECK_NOTHROW(net_connection->Receive(sealed_flood));
    CHECK(connection->IsInputRejected());
    CHECK(connection->GetDisconnectReason() == DisconnectReason::None);
}

TEST_CASE("ServerConnectionBoundsHashReportLogs")
{
    auto settings {MakeServerNetworkSettings()};

    SecureChannelIdentity identity {MakeTestChannelKey(0x42)};
    auto net_connection {safe_alloc::make_shared<SendProbeConnection>(&settings)};
    auto connection {safe_alloc::make_unique<ServerConnection>(&settings, net_connection, identity)};

    // Reports of delivered and never-sent hashes share one budget, so neither kind floods the log from one peer
    for (int32_t i {0}; i < 4; i++) {
        CHECK(connection->TryRegisterHashReportLog());
    }

    CHECK_FALSE(connection->TryRegisterHashReportLog());
    CHECK_FALSE(connection->TryRegisterHashReportLog());
}

TEST_CASE("ServerConnectionBoundsQueuedUpdaterOutput")
{
    auto settings {MakeServerNetworkSettings()};

    BakerTests::OverrideSetting(settings.Network.DisableZlibCompression, true);

    SecureChannelIdentity identity {MakeTestChannelKey(0x42)};
    auto net_connection {safe_alloc::make_shared<SendProbeConnection>(&settings)};
    auto connection {safe_alloc::make_unique<ServerConnection>(&settings, net_connection, identity)};
    unique_ptr<SecureChannel> client_channel {EstablishClientChannel(*net_connection, identity.GetPublicKey())};
    vector<uint8_t> update_data {vector<uint8_t>(2 * ServerConnection::UPDATE_OUTPUT_CONTROL_RESERVE, uint8_t {0xAB})};

    REQUIRE(connection->QueueUpdateFileData(update_data, update_data.size()));
    vector<uint8_t> active_batch {net_connection->SendCallback()};
    REQUIRE_FALSE(active_batch.empty());

    // A ping answer waiting in the same queue must not make the next full response look like an overflow
    CHECK_NOTHROW([&] {
        ServerConnection::OutBufAccessor control_out_buf {make_ptr(connection.get()), NetMessage::Ping};
        control_out_buf->Push(vector<uint8_t>(64, uint8_t {0xEF}));
    }());

    REQUIRE(connection->QueueUpdateFileData(update_data, update_data.size()));
    CHECK_FALSE(connection->QueueUpdateFileData(update_data, update_data.size()));

    CHECK_THROWS_AS(
        [&] {
            ServerConnection::OutBufAccessor rejected_out_buf(make_ptr(connection.get()), NetMessage::Ping);
            rejected_out_buf->Push(vector<uint8_t>(ServerConnection::UPDATE_OUTPUT_CONTROL_RESERVE + 1, uint8_t {0xCD}));
        }(),
        NetBufferException);
    CHECK_FALSE(connection->QueueUpdateFileData(update_data, update_data.size()));

    vector<uint8_t> plaintext {};
    client_channel->Receive(active_batch, plaintext);

    NetInBuffer response {plaintext.size()};
    response.AddData(plaintext);
    REQUIRE(response.NeedProcess());
    REQUIRE(response.ReadMsg() == NetMessage::UpdateFileData);
    REQUIRE(response.Read<int32_t>() == numeric_cast<int32_t>(update_data.size()));

    vector<uint8_t> received_data {};
    received_data.resize(update_data.size());
    response.Pop(received_data.data(), received_data.size());
    CHECK(received_data == update_data);

    vector<uint8_t> next_batch {net_connection->SendCallback()};
    REQUIRE_FALSE(next_batch.empty());

    plaintext.clear();
    client_channel->Receive(next_batch, plaintext);

    NetInBuffer next_response {plaintext.size()};
    next_response.AddData(plaintext);

    // The ping answer was queued before the second response, so it leaves first
    REQUIRE(next_response.NeedProcess());
    REQUIRE(next_response.ReadMsg() == NetMessage::Ping);

    vector<uint8_t> control_payload {};
    control_payload.resize(next_response.GetUnreadSize());
    next_response.Pop(control_payload.data(), control_payload.size());
    CHECK(control_payload == vector<uint8_t>(64, uint8_t {0xEF}));

    REQUIRE(next_response.NeedProcess());
    REQUIRE(next_response.ReadMsg() == NetMessage::UpdateFileData);
    REQUIRE(next_response.Read<int32_t>() == numeric_cast<int32_t>(update_data.size()));

    vector<uint8_t> next_received_data {};
    next_received_data.resize(update_data.size());
    next_response.Pop(next_received_data.data(), next_received_data.size());
    CHECK(next_received_data == update_data);

    CHECK(connection->QueueUpdateFileData(update_data, update_data.size()));

    connection->ClearUpdateOutputLimit();

    CHECK_NOTHROW([&] {
        ServerConnection::OutBufAccessor out_buf {make_ptr(connection.get()), NetMessage::Ping};
        out_buf->Push(vector<uint8_t>(128, uint8_t {0xCD}));
    }());
}

TEST_CASE("ServerConnectionDestructionWaitsForRunningNetworkCallback")
{
    auto settings {MakeServerNetworkSettings()};
    SecureChannelIdentity identity {MakeTestChannelKey(0x42)};
    auto net_connection {safe_alloc::make_shared<SendProbeConnection>(&settings)};
    auto connection {safe_alloc::make_unique<ServerConnection>(&settings, net_connection, identity)};
    std::promise<void> callback_entered_promise {};
    std::future<void> callback_entered {callback_entered_promise.get_future()};
    std::promise<void> release_callback_promise {};
    std::shared_future<void> release_callback {release_callback_promise.get_future().share()};
    std::promise<void> destruction_started_promise {};
    std::future<void> destruction_started {destruction_started_promise.get_future()};
    std::future<void> receive_task {};
    std::future<void> destruction_task {};
    bool callback_released {false};
    auto release_callback_guard {scope_exit([&]() noexcept {
        if (!callback_released) {
            safe_call([&] { release_callback_promise.set_value(); });
        }
    })};

    connection->SetDataArrivedCallback([&] {
        callback_entered_promise.set_value();
        release_callback.wait();
    });

    receive_task = run_async(launch_async_only, "ServerConnectionReceiveCallback", [&] { net_connection->Receive(vector<uint8_t> {1}); });
    REQUIRE(callback_entered.wait_for(std::chrono::seconds {10}) == std::future_status::ready);

    destruction_task = run_async(launch_async_only, "ServerConnectionDestruction", [connection_ = std::move(connection), &destruction_started_promise]() mutable {
        unique_ptr<ServerConnection> doomed_connection {std::move(connection_)};
        destruction_started_promise.set_value();
    });

    CHECK(destruction_started.wait_for(std::chrono::seconds {10}) == std::future_status::ready);
    CHECK(destruction_task.wait_for(std::chrono::milliseconds {100}) == std::future_status::timeout);

    release_callback_promise.set_value();
    callback_released = true;
    receive_task.get();
    destruction_task.get();

    CHECK_NOTHROW(net_connection->Receive(vector<uint8_t> {2}));
}

TEST_CASE("NetworkServerDummyConnectionIsDisconnected")
{
    auto settings {MakeServerNetworkSettings()};

    shared_ptr<NetworkServerConnection> conn {NetworkServer::CreateDummyConnection(&settings)};
    REQUIRE(conn);

    CHECK(conn->GetHost() == "Dummy");
    CHECK(conn->IsDisconnected());

    conn->Dispatch();
    conn->Disconnect();

    CHECK(conn->IsDisconnected());
}

TEST_CASE("NetworkServerDummyConnectionCanStayConnected")
{
    auto settings {MakeServerNetworkSettings()};

    shared_ptr<NetworkServerConnection> conn {NetworkServer::CreateDummyConnection(&settings, NetworkServer::DummyConnectionState::Connected)};
    REQUIRE(conn);

    CHECK(conn->GetHost() == "Dummy");
    CHECK_FALSE(conn->IsDisconnected());

    conn->Dispatch();
    CHECK_FALSE(conn->IsDisconnected());

    conn->Disconnect();
    CHECK(conn->IsDisconnected());
}

TEST_CASE("ServerConnectionPingsEveryTransportButWatchdogsOnlyRemotePeers")
{
    SECTION("ordinary transports retain the remote-peer watchdog")
    {
        auto settings {MakeServerNetworkSettings()};
        SecureChannelIdentity identity {MakeTestChannelKey(0x42)};
        auto net_connection {safe_alloc::make_shared<SendProbeConnection>(&settings)};
        auto connection {safe_alloc::make_unique<ServerConnection>(&settings, net_connection, identity)};

        REQUIRE(net_connection->NeedsPingWatchdog());
        connection->MarkHandshakeComplete();

        CHECK(connection->NeedPing(nanotime {}));
        CHECK(connection->NeedsPingWatchdog());
    }

    SECTION("interthread peers are pinged for the round trip but keep their explicit callback lifetime")
    {
        auto settings {MakeServerNetworkSettings()};
        auto port {TakeTestPort()};
        BakerTests::OverrideSetting(settings.Network.ServerPort, port);

        shared_ptr<NetworkServerConnection> accepted_conn {};
        auto server {NetworkServer::StartInterthreadServer(&settings, [&](shared_ptr<NetworkServerConnection> conn) { accepted_conn = std::move(conn); })};
        auto cleanup {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};

        auto client_send {FindInterthreadListener(port).value()({.Receive = [](const_span<uint8_t>) { }})};
        REQUIRE(accepted_conn);
        REQUIRE(client_send);
        CHECK_FALSE(accepted_conn->NeedsPingWatchdog());

        SecureChannelIdentity identity {MakeTestChannelKey(0x42)};
        auto connection {safe_alloc::make_unique<ServerConnection>(&settings, accepted_conn, identity)};
        connection->MarkHandshakeComplete();

        CHECK(connection->NeedPing(nanotime {}));
        CHECK_FALSE(connection->NeedsPingWatchdog());

        connection->RegisterPingRequest(nanotime {timespan {std::chrono::milliseconds {1000}}});
        CHECK(connection->HasPendingPing());

        connection->RegisterPingAnswer(nanotime {timespan {std::chrono::milliseconds {1040}}});
        CHECK_FALSE(connection->HasPendingPing());
        CHECK(connection->GetRoundTrip() == timespan {std::chrono::milliseconds {40}});
    }
}

TEST_CASE("ServerConnectionHandshakeTimeoutIsAbsolute")
{
    auto settings {MakeServerNetworkSettings()};
    BakerTests::OverrideSetting(settings.ServerNetwork.HandshakeTimeoutMs, 100);
    SecureChannelIdentity identity {MakeTestChannelKey(0x42)};
    auto net_connection {safe_alloc::make_shared<SendProbeConnection>(&settings)};
    nanotime transport_time {net_connection->GetConnectionTime()};
    auto connection {safe_alloc::make_unique<ServerConnection>(&settings, net_connection, identity)};
    nanotime after_deadline {transport_time + std::chrono::seconds {1}};

    connection->RegisterLoginProgress(after_deadline);

    CHECK(connection->IsHandshakeTimedOut(after_deadline));

    connection->MarkHandshakeComplete();

    CHECK_FALSE(connection->IsHandshakeTimedOut(after_deadline));

    BakerTests::OverrideSetting(settings.ServerNetwork.HandshakeTimeoutMs, 0);
    auto unlimited_net_connection {safe_alloc::make_shared<SendProbeConnection>(&settings)};
    auto unlimited_connection {safe_alloc::make_unique<ServerConnection>(&settings, unlimited_net_connection, identity)};

    CHECK_FALSE(unlimited_connection->IsHandshakeTimedOut(after_deadline));
}

TEST_CASE("ServerConnectionHoldsLanguageChangesOverItsBudget")
{
    auto settings {MakeServerNetworkSettings()};
    SecureChannelIdentity identity {MakeTestChannelKey(0x42)};
    auto net_connection {safe_alloc::make_shared<SendProbeConnection>(&settings)};
    auto connection {safe_alloc::make_unique<ServerConnection>(&settings, net_connection, identity)};
    nanotime start {timespan {std::chrono::seconds {10}}};
    vector<string> languages {"russ", "engl"};

    SECTION("nothing requested changes nothing")
    {
        CHECK_FALSE(connection->TakeLanguageChange(start).has_value());
    }

    SECTION("a request in force spends no budget")
    {
        connection->RequestLanguage("russ");
        CHECK(connection->TakeLanguageChange(start) == optional<string> {"russ"});

        connection->RequestLanguage("russ");
        CHECK_FALSE(connection->TakeLanguageChange(start).has_value());
        CHECK_FALSE(connection->TakeLanguageChange(start).has_value());
    }

    SECTION("a request over the budget waits for the next window, and a later one replaces it")
    {
        for (size_t i {0}; i != 10; ++i) {
            connection->RequestLanguage(languages[i % 2]);
            CHECK(connection->TakeLanguageChange(start) == optional<string> {languages[i % 2]});
        }

        // The tenth change left "engl" in force
        connection->RequestLanguage("ru18");
        CHECK_FALSE(connection->TakeLanguageChange(start + std::chrono::seconds {59}).has_value());

        connection->RequestLanguage("en18");
        CHECK_FALSE(connection->TakeLanguageChange(start + std::chrono::seconds {59}).has_value());
        CHECK(connection->TakeLanguageChange(start + std::chrono::seconds {60}) == optional<string> {"en18"});
        CHECK_FALSE(connection->TakeLanguageChange(start + std::chrono::seconds {60}).has_value());
    }

    SECTION("a waiting request that returns to the language in force is dropped")
    {
        for (size_t i {0}; i != 10; ++i) {
            connection->RequestLanguage(languages[i % 2]);
            CHECK(connection->TakeLanguageChange(start) == optional<string> {languages[i % 2]});
        }

        connection->RequestLanguage("russ");
        connection->RequestLanguage("engl");
        CHECK_FALSE(connection->TakeLanguageChange(start + std::chrono::seconds {60}).has_value());

        connection->RequestLanguage("russ");
        CHECK(connection->TakeLanguageChange(start + std::chrono::seconds {60}) == optional<string> {"russ"});
    }
}

TEST_CASE("NetworkServerInterthreadBuffersDispatchesAndShutsDown")
{
    auto settings {MakeServerNetworkSettings()};
    auto port {TakeTestPort()};
    BakerTests::OverrideSetting(settings.Network.ServerPort, port);

    shared_ptr<NetworkServerConnection> accepted_conn {};
    vector<uint8_t> received_data {};
    vector<uint8_t> sent_data {};
    vector<uint8_t> response_data {4, 5, 6};
    size_t client_disconnect_count {0};
    size_t server_disconnect_count {0};

    auto server {NetworkServer::StartInterthreadServer(&settings, [&](shared_ptr<NetworkServerConnection> conn) { accepted_conn = std::move(conn); })};

    auto shutdown {scope_exit([&server, port]() noexcept {
        safe_call([&server] { server->Shutdown(); });

        safe_call([port] { (void)RemoveInterthreadListener(port); });
    })};

    REQUIRE(HasInterthreadListener(port));
    CHECK_THROWS(NetworkServer::StartInterthreadServer(&settings, [](shared_ptr<NetworkServerConnection>) { }));

    auto client_send {FindInterthreadListener(port).value()({.Receive = [&](const_span<uint8_t> buf) {
        if (buf.empty()) {
            client_disconnect_count++;
        }
        else {
            sent_data.assign(buf.begin(), buf.end());
        }
    }})};

    REQUIRE(accepted_conn);
    REQUIRE(client_send);

    client_send(vector<uint8_t> {1, 2, 3});

    accepted_conn->SetAsyncCallbacks([&]() -> vector<uint8_t> { return response_data; }, [&](const_span<uint8_t> buf) { received_data.assign(buf.begin(), buf.end()); }, [&]() { server_disconnect_count++; });

    CHECK(received_data == vector<uint8_t>({1, 2, 3}));

    accepted_conn->Dispatch();
    CHECK(sent_data == vector<uint8_t>({4, 5, 6}));

    accepted_conn->Disconnect();
    CHECK(accepted_conn->IsDisconnected());
    CHECK(client_disconnect_count == 1);
    CHECK(server_disconnect_count == 1);

    accepted_conn->Disconnect();
    CHECK(client_disconnect_count == 1);
    CHECK(server_disconnect_count == 1);

    server->Shutdown();

    CHECK_FALSE(HasInterthreadListener(port));
}

TEST_CASE("NetworkServerInterthreadCopiedListenerRejectsAfterShutdown")
{
    auto settings {MakeServerNetworkSettings()};
    auto port {TakeTestPort()};
    BakerTests::OverrideSetting(settings.Network.ServerPort, port);

    size_t accepted_count {0};
    size_t client_disconnect_count {0};
    InterthreadListener copied_listener {};
    {
        auto server {NetworkServer::StartInterthreadServer(&settings, [&](shared_ptr<NetworkServerConnection>) { accepted_count++; })};
        auto cleanup {scope_exit([&server, port]() noexcept {
            safe_call([&server] { server->Shutdown(); });
            safe_call([port] { (void)RemoveInterthreadListener(port); });
        })};

        copied_listener = FindInterthreadListener(port).value();

        server->Shutdown();
    }
    REQUIRE(copied_listener);

    auto client_send {copied_listener({.Receive = [&](const_span<uint8_t> buf) {
        if (buf.empty()) {
            client_disconnect_count++;
        }
    }})};

    CHECK(client_send);
    CHECK(accepted_count == 0);
    CHECK(client_disconnect_count == 1);
}

// Batches are sealed in the order they are taken, so several dispatching threads must also hand them over in that order
TEST_CASE("NetworkServerInterthreadKeepsTheOrderOfBatchesOfSeveralThreads")
{
    static constexpr int32_t WRITER_COUNT {4};
    static constexpr int32_t DISPATCHES_PER_THREAD {5000};

    auto settings {MakeServerNetworkSettings()};
    auto port {TestServerPort.fetch_add(1)};
    BakerTests::OverrideSetting(settings.Network.ServerPort, port);

    shared_ptr<NetworkServerConnection> connection {};
    auto server {NetworkServer::StartInterthreadServer(&settings, [&](shared_ptr<NetworkServerConnection> conn) { connection = std::move(conn); })};
    auto shutdown_server {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};

    mutex received_locker {};
    vector<uint8_t> received {};
    auto client_send {FindInterthreadListener(port).value()({.Receive = [&](const_span<uint8_t> buf) {
        scoped_lock locker {received_locker};
        received.insert(received.end(), buf.begin(), buf.end());
    }})};
    REQUIRE(connection);

    uint8_t next_value {};
    connection->SetAsyncCallbacks([&next_value]() -> vector<uint8_t> { return {next_value++}; }, [](const_span<uint8_t>) {}, []() {});

    vector<std::thread> writers {};

    for (int32_t writer {0}; writer != WRITER_COUNT; ++writer) {
        writers.emplace_back([&connection] {
            for (int32_t i {0}; i != DISPATCHES_PER_THREAD; ++i) {
                connection->Dispatch();
            }
        });
    }
    for (auto& writer : writers) {
        writer.join();
    }

    scoped_lock locker {received_locker};
    REQUIRE(received.size() == numeric_cast<size_t>(WRITER_COUNT * DISPATCHES_PER_THREAD));

    size_t swapped_count {};

    for (size_t i {0}; i != received.size(); ++i) {
        if (received[i] != static_cast<uint8_t>(i)) {
            swapped_count++;
        }
    }

    CHECK(swapped_count == 0);
}

#if FO_HAVE_ASIO
TEST_CASE("NetworkServerAsioRearmsAcceptAfterCallbackException")
{
    REQUIRE(net_sockets::startup());

    auto settings {MakeServerNetworkSettings()};

    // Accept rearming precedes detached exception reporting; own that report before the next test changes the log sink
    auto report_promise {safe_alloc::make_shared<std::promise<bool>>()};
    auto report_future {report_promise->get_future()};
    auto previous_exception_callback {exceptions::get_callback()};
    exceptions::set_callback([report_promise, previous_exception_callback](string_view message, const stack_trace::catched_data& trace, bool fatal) mutable {
        if (message == "test accept callback failure") {
            report_promise->set_value(fatal);
            return;
        }

        if (previous_exception_callback) {
            previous_exception_callback(message, trace, fatal);
        }
        else {
            logging::write_base(strex("{}\n", message), &trace);
            logging::write_base("\n\n");
        }
    });

    auto restore_exception_callback {scope_exit([previous_exception_callback]() noexcept { exceptions::set_callback(previous_exception_callback); })};

    std::atomic_int callback_count {};
    std::promise<shared_ptr<NetworkServerConnection>> second_connection_promise {};
    auto second_connection_future {second_connection_promise.get_future()};

    uint16_t port {0};
    string startup_error {};
    auto start_server {[&settings, &port, &startup_error, &callback_count, &second_connection_promise]() -> unique_ptr<NetworkServer> {
        for (int32_t attempt {0}; attempt != 64; ++attempt) {
            port = TakeTestPort();
            BakerTests::OverrideSetting(settings.Network.ServerPort, port);

            try {
                return NetworkServer::StartAsioServer(&settings, [&](shared_ptr<NetworkServerConnection> conn) {
                    auto callback_index {callback_count.fetch_add(1)};

                    if (callback_index == 0) {
                        throw std::runtime_error("test accept callback failure");
                    }

                    second_connection_promise.set_value(std::move(conn));
                });
            }
            catch (const std::exception& ex) {
                startup_error = ex.what();
            }
        }

        throw std::runtime_error(startup_error.empty() ? "NetworkServer ASIO start failed" : startup_error.c_str());
    }};

    unique_ptr<NetworkServer> server {start_server()};

    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};

    tcp_socket first_client {};
    REQUIRE(first_client.connect("127.0.0.1", port));
    REQUIRE(WaitForCondition([&callback_count] { return callback_count.load() >= 1; }));
    first_client.close();

    tcp_socket second_client {};
    REQUIRE(second_client.connect("127.0.0.1", port));
    REQUIRE(second_connection_future.wait_for(std::chrono::seconds {5}) == std::future_status::ready);

    auto second_connection {second_connection_future.get()};
    REQUIRE(second_connection);
    CHECK_FALSE(second_connection->GetHost().empty());
    CHECK(second_connection->GetPort() != 0);

    second_connection->Disconnect();
    second_client.close();

    REQUIRE(report_future.wait_for(std::chrono::seconds {5}) == std::future_status::ready);
    CHECK_FALSE(report_future.get());
}

TEST_CASE("NetworkServerAsioShutdownDisconnectsAcceptedConnections")
{
    REQUIRE(net_sockets::startup());

    auto settings {MakeServerNetworkSettings()};
    std::promise<shared_ptr<NetworkServerConnection>> accepted_connection_promise {};
    auto accepted_connection_future {accepted_connection_promise.get_future()};

    // A port another process or an outgoing socket happens to hold is skipped instead of failing the shutdown check
    uint16_t port {0};
    unique_nptr<NetworkServer> server {};
    string startup_error {};

    for (int32_t attempt {0}; attempt != 64 && !server; ++attempt) {
        port = TakeTestPort();
        BakerTests::OverrideSetting(settings.Network.ServerPort, port);

        try {
            server = NetworkServer::StartAsioServer(&settings, [&](shared_ptr<NetworkServerConnection> conn) { accepted_connection_promise.set_value(std::move(conn)); });
        }
        catch (const std::exception& ex) {
            startup_error = ex.what();
        }
    }

    CAPTURE(startup_error);
    REQUIRE(server);

    bool server_shutdown {false};
    auto shutdown {scope_exit([&server, &server_shutdown]() noexcept {
        if (!server_shutdown) {
            safe_call([&server] { server->Shutdown(); });
        }
    })};

    tcp_socket client {};
    REQUIRE(client.connect("127.0.0.1", port));
    REQUIRE(accepted_connection_future.wait_for(std::chrono::seconds {5}) == std::future_status::ready);

    shared_ptr<NetworkServerConnection> accepted_connection {accepted_connection_future.get()};
    REQUIRE(accepted_connection);

    std::atomic_int disconnect_count {};
    accepted_connection->SetAsyncCallbacks([]() -> vector<uint8_t> { return {}; }, [](const_span<uint8_t>) {}, [&disconnect_count] { disconnect_count.fetch_add(1); });
    CHECK_FALSE(accepted_connection->IsDisconnected());

    server->Shutdown();
    server_shutdown = true;

    CHECK(accepted_connection->IsDisconnected());
    CHECK(disconnect_count.load() == 1);

    client.close();
}

TEST_CASE("NetworkServerAsioWritesDispatchedBatchBeforeItsClose")
{
    REQUIRE(net_sockets::startup());

    auto settings {MakeServerNetworkSettings()};
    std::promise<shared_ptr<NetworkServerConnection>> accepted_connection_promise {};
    auto accepted_connection_future {accepted_connection_promise.get_future()};

    uint16_t port {};
    unique_ptr<NetworkServer> server {StartAsioServerOnFreePort(settings, port, [&](shared_ptr<NetworkServerConnection> conn) { accepted_connection_promise.set_value(std::move(conn)); })};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};

    tcp_socket client {};
    REQUIRE(client.connect("127.0.0.1", port));
    REQUIRE(accepted_connection_future.wait_for(std::chrono::seconds {5}) == std::future_status::ready);

    shared_ptr<NetworkServerConnection> accepted_connection {accepted_connection_future.get()};
    vector<uint8_t> payload(1000, uint8_t {7});
    std::atomic_bool payload_taken {};

    accepted_connection->SetAsyncCallbacks([&]() -> vector<uint8_t> { return payload_taken.exchange(true) ? vector<uint8_t> {} : payload; }, [](const_span<uint8_t>) {}, []() {});
    accepted_connection->Dispatch();
    accepted_connection->Disconnect();

    vector<uint8_t> received {};
    array<uint8_t, 4096> buf {};
    int32_t received_bytes {};

    do {
        REQUIRE(client.can_read(std::chrono::seconds {5}));
        received_bytes = client.receive(buf);

        if (received_bytes > 0) {
            received.insert(received.end(), buf.begin(), buf.begin() + received_bytes);
        }
    } while (received_bytes > 0);

    CHECK(received_bytes == 0);
    CHECK(received == payload);
}

TEST_CASE("NetworkServerAsioSendsDataThatComesWhileTheSenderIsAsked")
{
    REQUIRE(net_sockets::startup());

    auto settings {MakeServerNetworkSettings()};
    std::promise<shared_ptr<NetworkServerConnection>> accepted_connection_promise {};
    auto accepted_connection_future {accepted_connection_promise.get_future()};

    uint16_t port {};
    unique_ptr<NetworkServer> server {StartAsioServerOnFreePort(settings, port, [&](shared_ptr<NetworkServerConnection> conn) { accepted_connection_promise.set_value(std::move(conn)); })};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};

    tcp_socket client {};
    REQUIRE(client.connect("127.0.0.1", port));
    REQUIRE(accepted_connection_future.wait_for(std::chrono::seconds {5}) == std::future_status::ready);

    shared_ptr<NetworkServerConnection> connection {accepted_connection_future.get()};
    connection->SetAsyncCallbacks(MakeLateSender(*connection), [](const_span<uint8_t>) { }, []() { });
    connection->Dispatch();

    array<uint8_t, 16> buf {};
    REQUIRE(client.can_read(std::chrono::seconds {5}));
    REQUIRE(client.receive(buf) == 3);
    CHECK((buf[0] == 1 && buf[1] == 2 && buf[2] == 3));
}

TEST_CASE("NetworkServerAsioReportsDeliveryWhileThePeerTakesABatch")
{
    REQUIRE(net_sockets::startup());

    auto settings {MakeServerNetworkSettings()};
    std::promise<shared_ptr<NetworkServerConnection>> accepted_connection_promise {};
    auto accepted_connection_future {accepted_connection_promise.get_future()};

    uint16_t port {};
    unique_ptr<NetworkServer> server {StartAsioServerOnFreePort(settings, port, [&](shared_ptr<NetworkServerConnection> conn) { accepted_connection_promise.set_value(std::move(conn)); })};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};

    tcp_socket client {};
    REQUIRE(client.connect("127.0.0.1", port));
    REQUIRE(accepted_connection_future.wait_for(std::chrono::seconds {5}) == std::future_status::ready);

    // Far more than the socket buffers of both ends hold, so the batch waits for the peer
    constexpr size_t batch_size {64 * 1024 * 1024};
    shared_ptr<NetworkServerConnection> connection {accepted_connection_future.get()};
    std::atomic_int taken_batches {};
    connection->SetAsyncCallbacks([&]() -> vector<uint8_t> { return taken_batches.fetch_add(1) == 0 ? vector<uint8_t>(batch_size, uint8_t {7}) : vector<uint8_t> {}; }, [](const_span<uint8_t>) {}, []() {});
    CHECK_FALSE(connection->GetLastDeliveryTime());
    connection->Dispatch();

    auto wait_stall {[&]() -> nanotime {
        nanotime last_time {connection->GetLastDeliveryTime()};
        nanotime stable_since {nanotime::now()};

        while (nanotime::now() - stable_since < std::chrono::milliseconds {300}) {
            std::this_thread::sleep_for(std::chrono::milliseconds {10});

            if (nanotime delivery_time {connection->GetLastDeliveryTime()}; delivery_time != last_time) {
                last_time = delivery_time;
                stable_since = nanotime::now();
            }
        }

        return last_time;
    }};

    // The buffers fill up and the progress stops together with the silent peer
    nanotime stall_time {wait_stall()};
    CHECK(stall_time);
    REQUIRE(taken_batches.load() == 1);

    // Reading a half moves it again although the batch is still not finished
    vector<uint8_t> buf(1024 * 1024);
    size_t received {};

    while (received < batch_size / 2) {
        REQUIRE(client.can_read(std::chrono::seconds {5}));
        int32_t received_bytes {client.receive(buf)};
        REQUIRE(received_bytes > 0);
        received += numeric_cast<size_t>(received_bytes);
    }

    CHECK(wait_stall() > stall_time);
    CHECK(taken_batches.load() == 1);
}

// The io thread closes the socket on a peer hangup while a worker still sends, and only one of them may touch it
TEST_CASE("NetworkServerAsioPeerHangupDuringDispatchIsSafe")
{
    REQUIRE(net_sockets::startup());

    auto settings {MakeServerNetworkSettings()};
    mutex state_mutex {};
    shared_ptr<NetworkServerConnection> accepted_connection {};
    std::atomic_int disconnect_count {};

    uint16_t port {};
    unique_ptr<NetworkServer> server {StartAsioServerOnFreePort(settings, port, [&](shared_ptr<NetworkServerConnection> conn) {
        // An empty answer ends the write chain, so the worker starts the next one itself instead of the io thread
        conn->SetAsyncCallbacks([has_data = false]() mutable -> vector<uint8_t> { return (has_data = !has_data) ? vector<uint8_t>(16, uint8_t {1}) : vector<uint8_t> {}; }, [](const_span<uint8_t>) {}, [&disconnect_count] { disconnect_count.fetch_add(1); });

        scoped_lock lock {state_mutex};

        accepted_connection = std::move(conn);
    })};
    auto shutdown {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};

    constexpr int32_t ROUNDS {100};

    for (int32_t round {0}; round != ROUNDS; ++round) {
        tcp_socket client {};
        REQUIRE(client.connect("127.0.0.1", port));

        shared_ptr<NetworkServerConnection> connection {};
        REQUIRE(WaitForCondition(
            [&] {
                scoped_lock lock {state_mutex};
                connection = std::move(accepted_connection);
                accepted_connection = {};
                return !!connection;
            },
            std::chrono::milliseconds {5000}));

        std::thread sender {[&connection] {
            while (!connection->IsDisconnected()) {
                connection->Dispatch();
            }
        }};
        auto join_sender {scope_exit([&connection, &sender]() noexcept {
            safe_call([&connection] { connection->Disconnect(); });
            safe_call([&sender] { sender.join(); });
        })};

        // The first bytes show that the worker is already sending
        CHECK(client.can_read(std::chrono::seconds {5}));
        client.close();
        CHECK(WaitForCondition([&connection] { return connection->IsDisconnected(); }, std::chrono::milliseconds {5000}));
    }

    CHECK(WaitForCondition([&disconnect_count] { return disconnect_count.load() == ROUNDS; }, std::chrono::milliseconds {5000}));
}

#if FO_LINUX && !FO_UNDEFINED_SANITIZER
// A failed accept must not end the listener: the peer that waits in the backlog is served once descriptors are free again
TEST_CASE("NetworkServerAsioResumesAcceptAfterDescriptorExhaustion")
{
    REQUIRE(net_sockets::startup());

    auto settings {MakeServerNetworkSettings()};
    std::atomic_int accepted_count {};
    unique_nptr<NetworkServer> server {};
    string startup_error {};

    for (int32_t attempt {0}; attempt != 64 && !server; ++attempt) {
        BakerTests::OverrideSetting(settings.Network.ServerPort, TakeTestPort());

        try {
            server = NetworkServer::StartAsioServer(&settings, [&accepted_count](shared_ptr<NetworkServerConnection> conn) {
                ignore_unused(conn);
                accepted_count.fetch_add(1);
            });
        }
        catch (const std::exception& ex) {
            startup_error = ex.what();
        }
    }

    CAPTURE(startup_error);
    REQUIRE(server);

    auto shutdown_server {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};

    asio::io_context context {};
    asio::ip::tcp::socket client {context};
    client.open(asio::ip::tcp::v4());

    {
        DescriptorExhaustion exhaustion {};
        client.connect(asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), numeric_cast<uint16_t>(settings.Network.ServerPort)));
        std::this_thread::sleep_for(std::chrono::milliseconds {300});
    }

    CHECK(WaitForCondition([&accepted_count] { return accepted_count.load() == 1; }, std::chrono::milliseconds {5000}));
}
#endif
#endif

#if FO_HAVE_WEB_SOCKETS
TEST_CASE("NetworkServerWebSocketsReportsAddressInUseInEnglish")
{
    REQUIRE(net_sockets::startup());

    auto settings {MakeServerNetworkSettings()};
    BakerTests::OverrideSetting(settings.Network.SecuredWebSockets, false);

    // The port counter is per-process while CI runs several processes on one machine, so a genuinely free port is
    // found first and only the second bind fails deliberately
    uint16_t port {0};
    unique_nptr<NetworkServer> server {};
    string startup_error {};

    for (int32_t attempt {0}; attempt != 64 && !server; ++attempt) {
        port = TakeTestPort();
        BakerTests::OverrideSetting(settings.Network.WebSocketPort, static_cast<int32_t>(port));

        try {
            server = NetworkServer::StartWebSocketsServer(&settings, [](shared_ptr<NetworkServerConnection>) { });
        }
        catch (const std::exception& ex) {
            startup_error = ex.what();
        }
    }

    CAPTURE(startup_error);
    REQUIRE(server);

    auto shutdown_server {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};

    string error_message {};

    try {
        NetworkServer::StartWebSocketsServer(&settings, [](shared_ptr<NetworkServerConnection>) { });
    }
    catch (const std::exception& ex) {
        error_message = ex.what();
    }

    CAPTURE(error_message);

    REQUIRE_FALSE(error_message.empty());
    CHECK(error_message.find("Address already in use") != string::npos);
    CHECK(error_message.find(std::to_string(port)) != string::npos);
    CHECK(std::ranges::all_of(error_message, [](char ch) { return static_cast<unsigned char>(ch) < 0x80; }));
}

// Binds like an independent process without SO_REUSEADDR, so any socket still reserving the port shows up as a failure
static auto TryBindWithoutReuse(uint16_t port) -> std::error_code
{
    asio::io_context context {};
    asio::ip::tcp::acceptor probe {context};

    std::error_code error {};
    probe.open(asio::ip::tcp::v6(), error);

    if (!error) {
        probe.bind(asio::ip::tcp::endpoint(asio::ip::tcp::v6(), port), error);
    }

    return error;
}

// The owner of a stopped server keeps it for the sockets that still belong to its io context
TEST_CASE("NetworkServerFreesItsPortAtShutdownAndNotOnlyWhenItIsDestroyed")
{
    REQUIRE(net_sockets::startup());

    auto settings {MakeServerNetworkSettings()};
    unique_nptr<NetworkServer> server {};
    uint16_t port {};

    SECTION("TCP")
    {
        server = StartAsioServerOnFreePort(settings, port, [](shared_ptr<NetworkServerConnection>) { });
    }

    SECTION("WebSockets")
    {
        BakerTests::OverrideSetting(settings.Network.SecuredWebSockets, false);

        for (int32_t attempt {0}; attempt != 64 && !server; ++attempt) {
            port = TestServerPort.fetch_add(1);
            BakerTests::OverrideSetting(settings.Network.WebSocketPort, static_cast<int32_t>(port));

            try {
                server = NetworkServer::StartWebSocketsServer(&settings, [](shared_ptr<NetworkServerConnection>) { });
            }
            catch (const NetworkServerException& ex) {
                UNSCOPED_INFO(ex.what());
            }
        }
    }

    REQUIRE(server);
    CHECK(TryBindWithoutReuse(port));

    server->Shutdown();

    std::error_code bind_error {TryBindWithoutReuse(port)};
    INFO(net_sockets::error_text(bind_error));
    CHECK_FALSE(bind_error);
}

static auto TryListen(asio::ip::tcp::acceptor& acceptor, uint16_t port, bool reuse_addr) -> bool
{
    std::error_code error {};
    acceptor.open(asio::ip::tcp::v6(), error);

    if (!error) {
        acceptor.set_option(asio::socket_base::reuse_address(reuse_addr), error);
    }
    if (!error) {
        acceptor.bind(asio::ip::tcp::endpoint(asio::ip::tcp::v6(), port), error);
    }
    if (!error) {
        acceptor.listen(asio::socket_base::max_listen_connections, error);
    }

    if (error) {
        std::error_code close_error {};
        acceptor.close(close_error);
        return false;
    }

    return true;
}

// A restart must reopen the port whose previous connection the old server closed first: a POSIX kernel keeps that
// port reserved in TIME_WAIT, which the bind probe proves, while Windows never blocks it
TEST_CASE("NetworkServerWebSocketsRebindsPortLeftInTimeWaitByPreviousServer")
{
    REQUIRE(net_sockets::startup());

    auto settings {MakeServerNetworkSettings()};
    BakerTests::OverrideSetting(settings.Network.SecuredWebSockets, false);

    auto require_ok {[](const std::error_code& socket_error) {
        INFO(net_sockets::error_text(socket_error));
        REQUIRE_FALSE(socket_error);
    }};

    asio::io_context context {};
    asio::ip::tcp::acceptor previous_listener {context};
    uint16_t port {0};

    // The probe first skips ports another process holds, because a reusing listener could share them on Windows
    for (int32_t attempt {0}; attempt != 64 && !previous_listener.is_open(); ++attempt) {
        port = TakeTestPort();

        if (!TryBindWithoutReuse(port)) {
            TryListen(previous_listener, port, true);
        }
    }

    REQUIRE(previous_listener.is_open());

    auto loopback {asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), port)};
    std::error_code error {};

    asio::ip::tcp::socket client {context};
    client.connect(loopback, error);
    require_ok(error);

    asio::ip::tcp::socket accepted {context};
    previous_listener.accept(accepted, error);
    require_ok(error);

    // The old server closes first, so its half of the connection is the one that lingers once the peer follows
    accepted.shutdown(asio::ip::tcp::socket::shutdown_both, error);
    require_ok(error);
    accepted.close(error);
    require_ok(error);

    client.non_blocking(true, error);
    require_ok(error);

    vector<uint8_t> sink {vector<uint8_t>(16)};
    std::error_code read_error {};

    REQUIRE(WaitForCondition(
        [&] {
            client.read_some(asio::buffer(sink), read_error);
            return read_error != asio::error::would_block;
        },
        std::chrono::milliseconds {5000}));
    CHECK(read_error == asio::error::eof);

    client.close(error);
    require_ok(error);
    previous_listener.close(error);
    require_ok(error);

#if !FO_WINDOWS
    REQUIRE(WaitForCondition([port] { return TryBindWithoutReuse(port) == asio::error::address_in_use; }, std::chrono::milliseconds {5000}));
#endif

    BakerTests::OverrideSetting(settings.Network.WebSocketPort, static_cast<int32_t>(port));

    unique_nptr<NetworkServer> server {};
    string startup_error {};

    try {
        server = NetworkServer::StartWebSocketsServer(&settings, [](shared_ptr<NetworkServerConnection>) { });
    }
    catch (const std::exception& ex) {
        startup_error = ex.what();
    }

    CAPTURE(startup_error);
    REQUIRE(server);

    auto shutdown_server {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};

    asio::ip::tcp::socket restarted_client {context};
    restarted_client.connect(loopback, error);
    require_ok(error);
}

// A listener that is still alive keeps its port whichever options its owner chose, and the refusal is reported in English
TEST_CASE("NetworkServerWebSocketsRefusesPortHeldByIndependentListener")
{
    REQUIRE(net_sockets::startup());

    auto settings {MakeServerNetworkSettings()};
    BakerTests::OverrideSetting(settings.Network.SecuredWebSockets, false);

    for (bool owner_reuse_addr : {false, true}) {
        asio::io_context context {};
        asio::ip::tcp::acceptor owner {context};
        uint16_t port {0};

        for (int32_t attempt {0}; attempt != 64 && !owner.is_open(); ++attempt) {
            port = TakeTestPort();

            if (!TryBindWithoutReuse(port)) {
                TryListen(owner, port, owner_reuse_addr);
            }
        }

        CAPTURE(owner_reuse_addr);
        REQUIRE(owner.is_open());

        BakerTests::OverrideSetting(settings.Network.WebSocketPort, static_cast<int32_t>(port));

        unique_nptr<NetworkServer> server {};
        string error_message {};

        try {
            server = NetworkServer::StartWebSocketsServer(&settings, [](shared_ptr<NetworkServerConnection>) { });
        }
        catch (const std::exception& ex) {
            error_message = ex.what();
        }

        auto shutdown_server {scope_exit([&server]() noexcept {
            if (server) {
                safe_call([&server] { server->Shutdown(); });
            }
        })};

        CAPTURE(error_message);
        REQUIRE_FALSE(server);
        REQUIRE_FALSE(error_message.empty());
        CHECK(error_message.find("Address already in use") != string::npos);
        CHECK(error_message.find(std::to_string(port)) != string::npos);
    }
}

// A real client connects, sends a frame that must reach the receive callback, and then the transport must tear
// down without racing the io thread — the path whose threading bugs the sanitizer jobs turn into failures
TEST_CASE("NetworkServerWebSocketsDeliversFrameAndTearsDownCleanly")
{
    REQUIRE(net_sockets::startup());

    auto settings {MakeServerNetworkSettings()};
    BakerTests::OverrideSetting(settings.Network.SecuredWebSockets, false);

    mutex state_mutex {};
    shared_ptr<NetworkServerConnection> accepted_conn {};
    vector<uint8_t> received {};

    // Same host-shared port hazard as the address-in-use case above: advance until a bind lands
    // instead of failing the transport test over a port another process happens to hold
    uint16_t port {0};
    unique_nptr<NetworkServer> server {};
    string startup_error {};

    for (int32_t attempt {0}; attempt != 64 && !server; ++attempt) {
        port = TakeTestPort();
        BakerTests::OverrideSetting(settings.Network.WebSocketPort, static_cast<int32_t>(port));

        try {
            server = NetworkServer::StartWebSocketsServer(&settings, [&](shared_ptr<NetworkServerConnection> conn) {
                conn->SetAsyncCallbacks([]() -> vector<uint8_t> { return {}; },
                    [&](const_span<uint8_t> buf) {
                        scoped_lock lock {state_mutex};

                        received.insert(received.end(), buf.begin(), buf.end());
                    },
                    []() {});

                scoped_lock lock {state_mutex};

                accepted_conn = std::move(conn);
            });
        }
        catch (const std::exception& ex) {
            startup_error = ex.what();
        }
    }

    CAPTURE(startup_error);
    REQUIRE(server);

    auto shutdown_server {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};

    websocketpp::client<websocketpp::config::asio_client> client {};
    client.clear_access_channels(websocketpp::log::alevel::all);
    client.clear_error_channels(websocketpp::log::elevel::all);
    client.init_asio();

    vector<uint8_t> payload {1, 2, 3};

    client.set_open_handler([&client, &payload](const websocketpp::connection_hdl& hdl) {
        std::error_code send_error {};
        client.send(hdl, payload.data(), payload.size(), websocketpp::frame::opcode::binary, send_error);
        ignore_unused(send_error);
    });

    std::error_code connect_error {};
    auto connection {client.get_connection("ws://127.0.0.1:" + std::to_string(port), connect_error)};
    REQUIRE_FALSE(connect_error);

    std::error_code subprotocol_error {};
    connection->add_subprotocol("binary", subprotocol_error);
    REQUIRE_FALSE(subprotocol_error);

    client.connect(connection);

    std::thread client_thread {[&client] {
        try {
            client.run();
        }
        catch (...) {
        }
    }};
    auto stop_client {scope_exit([&client, &client_thread]() noexcept {
        safe_call([&client] { client.stop(); });
        safe_call([&client_thread] {
            if (client_thread.joinable()) {
                client_thread.join();
            }
        });
    })};

    REQUIRE(WaitForCondition(
        [&] {
            scoped_lock lock {state_mutex};
            return received.size() >= payload.size();
        },
        std::chrono::milliseconds {5000}));

    shared_ptr<NetworkServerConnection> connection_to_close {};
    {
        scoped_lock lock {state_mutex};

        CHECK(received == payload);
        REQUIRE(accepted_conn);
        connection_to_close = accepted_conn;
    }

    server->Shutdown();
    CHECK(connection_to_close->IsDisconnected());

    client.stop();

    if (client_thread.joinable()) {
        client_thread.join();
    }
}

// A client that does not request the binary subprotocol must be refused with a handshake response, not by an
// exception unwinding the server io loop, and must never reach the connection callback
TEST_CASE("NetworkServerWebSocketsRejectsHandshakeWithoutRequestedSubprotocol")
{
    REQUIRE(net_sockets::startup());

    auto settings {MakeServerNetworkSettings()};
    BakerTests::OverrideSetting(settings.Network.SecuredWebSockets, false);

    std::atomic_int accepted_count {};

    uint16_t port {0};
    unique_nptr<NetworkServer> server {};
    string startup_error {};

    for (int32_t attempt {0}; attempt != 64 && !server; ++attempt) {
        port = TakeTestPort();
        BakerTests::OverrideSetting(settings.Network.WebSocketPort, static_cast<int32_t>(port));

        try {
            server = NetworkServer::StartWebSocketsServer(&settings, [&](shared_ptr<NetworkServerConnection> conn) {
                ignore_unused(conn);
                accepted_count.fetch_add(1);
            });
        }
        catch (const std::exception& ex) {
            startup_error = ex.what();
        }
    }

    CAPTURE(startup_error);
    REQUIRE(server);

    auto shutdown_server {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};

    websocketpp::client<websocketpp::config::asio_client> client {};
    client.clear_access_channels(websocketpp::log::alevel::all);
    client.clear_error_channels(websocketpp::log::elevel::all);
    client.init_asio();

    std::atomic_int open_count {};
    std::atomic_int fail_count {};
    std::atomic_int response_code {};

    client.set_open_handler([&open_count](const websocketpp::connection_hdl& hdl) {
        ignore_unused(hdl);
        open_count.fetch_add(1);
    });
    client.set_fail_handler([&client, &fail_count, &response_code](const websocketpp::connection_hdl& hdl) {
        std::error_code get_error {};
        auto failed_connection {client.get_con_from_hdl(hdl, get_error)};

        if (!get_error) {
            response_code.store(static_cast<int32_t>(failed_connection->get_response_code()));
        }

        fail_count.fetch_add(1);
    });

    std::error_code connect_error {};
    auto connection {client.get_connection("ws://127.0.0.1:" + std::to_string(port), connect_error)};
    REQUIRE_FALSE(connect_error);

    client.connect(connection);

    std::thread client_thread {[&client] {
        try {
            client.run();
        }
        catch (...) {
        }
    }};
    auto stop_client {scope_exit([&client, &client_thread]() noexcept {
        safe_call([&client] { client.stop(); });
        safe_call([&client_thread] {
            if (client_thread.joinable()) {
                client_thread.join();
            }
        });
    })};

    REQUIRE(WaitForCondition([&fail_count] { return fail_count.load() >= 1; }, std::chrono::milliseconds {5000}));

    CHECK(response_code.load() == static_cast<int32_t>(websocketpp::http::status_code::bad_request));
    CHECK(open_count.load() == 0);
    CHECK(accepted_count.load() == 0);
}

// A real client abort overlapping repeated engine-thread teardown must report the disconnect exactly once, and a
// wrapper retained past its endpoint must stay safe while its close runs queued on the endpoint io thread
TEST_CASE("NetworkServerWebSocketsQueuesCloseAcrossPeerAbortAndRetainedWrapper")
{
    REQUIRE(net_sockets::startup());

    auto settings {MakeServerNetworkSettings()};
    BakerTests::OverrideSetting(settings.Network.SecuredWebSockets, false);

    static constexpr int32_t CONNECTION_ROUNDS {3};
    static constexpr int32_t DISCONNECT_CALLS {8};

    for (int32_t round {0}; round != CONNECTION_ROUNDS; ++round) {
        // Declared ahead of the endpoint so the wrapper outlives it, exercising the queued close against a backend
        // connection that is already gone
        vector<uint8_t> payload {1, 2, 3};
        vector<uint8_t> received {};
        mutex state_mutex {};
        std::atomic_int disconnect_count {};
        shared_ptr<NetworkServerConnection> accepted_conn {};

        uint16_t port {0};
        unique_nptr<NetworkServer> server {};
        string startup_error {};

        for (int32_t attempt {0}; attempt != 64 && !server; ++attempt) {
            port = TakeTestPort();
            BakerTests::OverrideSetting(settings.Network.WebSocketPort, static_cast<int32_t>(port));

            try {
                server = NetworkServer::StartWebSocketsServer(&settings, [&](shared_ptr<NetworkServerConnection> conn) {
                    conn->SetAsyncCallbacks([]() -> vector<uint8_t> { return {}; },
                        [&](const_span<uint8_t> buf) {
                            scoped_lock lock {state_mutex};

                            received.insert(received.end(), buf.begin(), buf.end());
                        },
                        [&]() { disconnect_count.fetch_add(1); });

                    scoped_lock lock {state_mutex};

                    accepted_conn = std::move(conn);
                });
            }
            catch (const std::exception& ex) {
                startup_error = ex.what();
            }
        }

        CAPTURE(startup_error);
        CAPTURE(round);
        REQUIRE(server);

        auto shutdown_server {scope_exit([&server]() noexcept {
            if (server) {
                safe_call([&server] { server->Shutdown(); });
            }
        })};

        websocketpp::client<websocketpp::config::asio_client> client {};
        client.clear_access_channels(websocketpp::log::alevel::all);
        client.clear_error_channels(websocketpp::log::elevel::all);
        client.init_asio();

        client.set_open_handler([&client, &payload](const websocketpp::connection_hdl& hdl) {
            std::error_code send_error {};
            client.send(hdl, payload.data(), payload.size(), websocketpp::frame::opcode::binary, send_error);
            ignore_unused(send_error);
        });

        std::error_code connect_error {};
        auto connection {client.get_connection("ws://127.0.0.1:" + std::to_string(port), connect_error)};
        REQUIRE_FALSE(connect_error);

        std::error_code subprotocol_error {};
        connection->add_subprotocol("binary", subprotocol_error);
        REQUIRE_FALSE(subprotocol_error);

        client.connect(connection);

        std::exception_ptr client_error {};
        std::thread client_thread {[&client, &client_error] {
            try {
                client.run();
            }
            catch (const std::exception&) {
                client_error = std::current_exception();
            }
            catch (...) {
                FO_UNKNOWN_EXCEPTION();
            }
        }};
        auto stop_client {scope_exit([&client, &client_thread]() noexcept {
            safe_call([&client] { client.stop(); });
            safe_call([&client_thread] {
                if (client_thread.joinable()) {
                    client_thread.join();
                }
            });
        })};

        REQUIRE(WaitForCondition(
            [&] {
                scoped_lock lock {state_mutex};
                return accepted_conn && received.size() >= payload.size();
            },
            std::chrono::milliseconds {5000}));

        {
            scoped_lock lock {state_mutex};

            CHECK(received == payload);
        }

        // Stop and join the client io loop before closing its socket so the abort comes from the transport alone
        client.stop();

        if (client_thread.joinable()) {
            client_thread.join();
        }

        if (client_error) {
            std::rethrow_exception(client_error);
        }

        std::error_code socket_close_error {};
        connection->get_raw_socket().close(socket_close_error);
        ignore_unused(socket_close_error);

        // Repeated teardown from the engine thread overlaps the abort the server io thread is still processing
        for (int32_t call {0}; call != DISCONNECT_CALLS; ++call) {
            accepted_conn->Disconnect();
        }

        // The peer's io thread can win Disconnect() before it has invoked the callback
        REQUIRE(WaitForCondition([&disconnect_count] { return disconnect_count.load() != 0; }));

        CHECK(disconnect_count.load() == 1);
        CHECK(accepted_conn->IsDisconnected());

        server->Shutdown();
        server.reset();

        accepted_conn->Disconnect();

        CHECK(disconnect_count.load() == 1);
        CHECK(accepted_conn->IsDisconnected());
    }
}

template<typename Callback>
static auto StartWebSocketsServerOnFreePort(GlobalSettings& settings, const Callback& callback) -> unique_ptr<NetworkServer>
{
    string startup_error {};

    for (int32_t attempt {0}; attempt != 64; ++attempt) {
        BakerTests::OverrideSetting(settings.Network.WebSocketPort, static_cast<int32_t>(TakeTestPort()));

        try {
            return NetworkServer::StartWebSocketsServer(&settings, callback);
        }
        catch (const NetworkServerException& ex) {
            startup_error = ex.what();
        }
    }

    throw NetworkServerException("No free port for the WebSocket test listener", startup_error);
}

struct WebFrame
{
    uint8_t Opcode {};
    string Payload {};
};

// Speaks to the listener byte by byte, so a test decides what the peer sends and when it reads
class RawWebClient final
{
public:
    explicit RawWebClient(const GlobalSettings& settings)
    {
        _socket.connect(asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), numeric_cast<uint16_t>(settings.Network.WebSocketPort)));
        _socket.non_blocking(true);
    }
    RawWebClient(const RawWebClient&) = delete;
    RawWebClient(RawWebClient&&) noexcept = delete;
    auto operator=(const RawWebClient&) = delete;
    auto operator=(RawWebClient&&) noexcept = delete;
    ~RawWebClient() = default;

    void Send(string_view data)
    {
        while (!data.empty()) {
            std::error_code error {};
            size_t sent {_socket.write_some(asio::buffer(data.data(), data.size()), error)};
            data.remove_prefix(sent);

            if (error == asio::error::would_block) {
                std::this_thread::sleep_for(std::chrono::milliseconds {1});
            }
            else if (error) {
                throw std::system_error(error);
            }
        }
    }

    // A zero mask leaves the payload readable, which is enough for frames shorter than an extended length
    void SendFrame(uint8_t opcode, string_view payload)
    {
        FO_VERIFY_AND_THROW(payload.size() < 126, "Test frame needs an extended length", payload.size());

        string frame {};
        frame += static_cast<char>(0x80 | opcode);
        frame += static_cast<char>(0x80 | payload.size());
        frame.append(4, '\0');
        frame += payload;
        Send(frame);
    }

    auto ReceiveHeaders() -> string
    {
        size_t header_end {string::npos};

        if (!ReceiveUntil([&] {
                header_end = _received.find("\r\n\r\n", _parsed);
                return header_end != string::npos;
            })) {
            return {};
        }

        string headers {_received.substr(_parsed, header_end - _parsed)};
        _parsed = header_end + 4;
        return headers;
    }

    auto ReceiveFrame() -> optional<WebFrame>
    {
        if (!ReceiveUntil([this] { return _received.size() - _parsed >= 2; })) {
            return std::nullopt;
        }

        uint8_t first_byte {static_cast<uint8_t>(_received[_parsed])};
        size_t payload_size {numeric_cast<size_t>(static_cast<uint8_t>(_received[_parsed + 1]) & 0x7F)};
        size_t length_bytes {payload_size == 127 ? size_t {8} : (payload_size == 126 ? size_t {2} : size_t {0})};

        if (!ReceiveUntil([&] { return _received.size() - _parsed >= 2 + length_bytes; })) {
            return std::nullopt;
        }

        if (length_bytes != 0) {
            payload_size = 0;

            for (size_t i {0}; i != length_bytes; ++i) {
                payload_size = payload_size * 256 + static_cast<uint8_t>(_received[_parsed + 2 + i]);
            }
        }

        size_t payload_begin {_parsed + 2 + length_bytes};

        if (!ReceiveUntil([&] { return _received.size() >= payload_begin + payload_size; })) {
            return std::nullopt;
        }

        WebFrame frame {.Opcode = static_cast<uint8_t>(first_byte & 0x0F), .Payload = _received.substr(payload_begin, payload_size)};
        _received.erase(0, payload_begin + payload_size);
        _parsed = 0;
        return frame;
    }

private:
    template<typename Predicate>
    auto ReceiveUntil(const Predicate& predicate) -> bool
    {
        auto deadline {std::chrono::steady_clock::now() + std::chrono::seconds {5}};

        while (!predicate()) {
            std::error_code error {};
            size_t received {_socket.read_some(asio::buffer(_chunk), error)};
            _received.append(_chunk.data(), received);

            if (error == asio::error::would_block) {
                if (std::chrono::steady_clock::now() >= deadline) {
                    return false;
                }

                std::this_thread::sleep_for(std::chrono::milliseconds {1});
            }
            else if (error) {
                return predicate();
            }
        }

        return true;
    }

    asio::io_context _context {};
    asio::ip::tcp::socket _socket {_context};
    vector<char> _chunk {vector<char>(256 * 1024)};
    string _received {};
    size_t _parsed {};
};

static constexpr string_view WEB_UPGRADE_REQUEST {"GET / HTTP/1.1\r\n"
                                                  "Host: 127.0.0.1\r\n"
                                                  "Upgrade: websocket\r\n"
                                                  "Connection: Upgrade\r\n"
                                                  "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                                                  "Sec-WebSocket-Version: 13\r\n"
                                                  "Sec-WebSocket-Protocol: binary\r\n\r\n"};

// A peer that stops reading must not make the server take, seal and queue everything it has for that peer
TEST_CASE("NetworkServerWebSocketsHoldsNextBatchUntilPreviousIsWritten")
{
    static constexpr int32_t BATCH_COUNT {64};
    static constexpr size_t BATCH_SIZE {1024 * 1024};

    REQUIRE(net_sockets::startup());

    auto settings {MakeServerNetworkSettings()};
    BakerTests::OverrideSetting(settings.Network.SecuredWebSockets, false);

    std::atomic_int taken_count {};
    std::promise<shared_ptr<NetworkServerConnection>> accepted_promise {};
    auto accepted_future {accepted_promise.get_future()};

    auto server {StartWebSocketsServerOnFreePort(settings, [&](shared_ptr<NetworkServerConnection> conn) {
        conn->SetAsyncCallbacks(
            [&]() -> vector<uint8_t> {
                int32_t batch_index {taken_count.load()};

                if (batch_index == BATCH_COUNT) {
                    return {};
                }

                taken_count.store(batch_index + 1);
                return vector<uint8_t>(BATCH_SIZE, numeric_cast<uint8_t>(batch_index));
            },
            [](const_span<uint8_t>) {}, []() {});
        accepted_promise.set_value(std::move(conn));
    })};
    auto shutdown_server {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};

    RawWebClient client {settings};
    client.Send(WEB_UPGRADE_REQUEST);
    REQUIRE(client.ReceiveHeaders().starts_with("HTTP/1.1 101"));
    REQUIRE(accepted_future.wait_for(std::chrono::seconds {5}) == std::future_status::ready);

    shared_ptr<NetworkServerConnection> connection {accepted_future.get()};
    connection->Dispatch();

    // The operating system absorbs a few batches, after which the count must stop until the peer reads
    int32_t settled_count {-1};
    REQUIRE(WaitForCondition(
        [&] {
            int32_t previous_count {std::exchange(settled_count, taken_count.load())};
            std::this_thread::sleep_for(std::chrono::milliseconds {200});
            return previous_count == taken_count.load();
        },
        std::chrono::milliseconds {5000}));
    CHECK(settled_count < BATCH_COUNT / 2);

    for (int32_t i {0}; i != 16; ++i) {
        connection->Dispatch();
    }

    CHECK(taken_count.load() < BATCH_COUNT / 2);

    for (int32_t batch_index {0}; batch_index != BATCH_COUNT; ++batch_index) {
        optional<WebFrame> frame {client.ReceiveFrame()};
        CAPTURE(batch_index);
        REQUIRE(frame);
        CHECK(frame->Opcode == 2);
        REQUIRE(frame->Payload.size() == BATCH_SIZE);
        CHECK(std::ranges::all_of(frame->Payload, [batch_index](char ch) { return static_cast<uint8_t>(ch) == batch_index; }));
    }

    CHECK(taken_count.load() == BATCH_COUNT);
}

// Several engine threads dispatch the same connection; nothing may be reordered or left behind without another dispatch
TEST_CASE("NetworkServerWebSocketsDeliversEveryDispatchedBatchInOrder")
{
    static constexpr int32_t WRITER_COUNT {4};
    static constexpr int32_t WRITES_PER_THREAD {2000};

    REQUIRE(net_sockets::startup());

    auto settings {MakeServerNetworkSettings()};
    BakerTests::OverrideSetting(settings.Network.SecuredWebSockets, false);

    mutex output_locker {};
    string output {};
    int32_t next_value {};
    std::promise<shared_ptr<NetworkServerConnection>> accepted_promise {};
    auto accepted_future {accepted_promise.get_future()};

    auto server {StartWebSocketsServerOnFreePort(settings, [&](shared_ptr<NetworkServerConnection> conn) {
        conn->SetAsyncCallbacks(
            [&]() -> vector<uint8_t> {
                scoped_lock locker {output_locker};
                vector<uint8_t> batch {output.begin(), output.end()};
                output.clear();
                return batch;
            },
            [](const_span<uint8_t>) {}, []() {});
        accepted_promise.set_value(std::move(conn));
    })};
    auto shutdown_server {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};

    RawWebClient client {settings};
    client.Send(WEB_UPGRADE_REQUEST);
    REQUIRE(client.ReceiveHeaders().starts_with("HTTP/1.1 101"));
    REQUIRE(accepted_future.wait_for(std::chrono::seconds {5}) == std::future_status::ready);

    shared_ptr<NetworkServerConnection> connection {accepted_future.get()};
    vector<std::thread> writers {};

    for (int32_t writer {0}; writer != WRITER_COUNT; ++writer) {
        writers.emplace_back([&] {
            for (int32_t i {0}; i != WRITES_PER_THREAD; ++i) {
                {
                    scoped_lock locker {output_locker};
                    output += std::format("{}\n", next_value++);
                }

                connection->Dispatch();
            }
        });
    }

    auto join_writers {scope_exit([&writers]() noexcept {
        for (auto& writer : writers) {
            safe_call([&writer] { writer.join(); });
        }
    })};

    string expected {};

    for (int32_t value {0}; value != WRITER_COUNT * WRITES_PER_THREAD; ++value) {
        expected += std::format("{}\n", value);
    }

    string received {};

    while (received.size() < expected.size()) {
        optional<WebFrame> frame {client.ReceiveFrame()};
        CAPTURE(received.size());
        REQUIRE(frame);
        received += frame->Payload;
    }

    CHECK((received == expected));
}

// The thread works with the fields of the server, so a server that nobody has shut down waits for it all the same
TEST_CASE("NetworkServerThatNobodyShutsDownWaitsForItsThread")
{
    REQUIRE(net_sockets::startup());

    auto settings {MakeServerNetworkSettings()};
    std::promise<void> entered_promise {};
    auto entered {entered_promise.get_future()};
    uint16_t port {};
    std::atomic_bool is_port_open {};

    // The server goes while its thread is still in here, and its port has to live as long. The context of asio may wait for
    // the call by itself, but only after the port is closed
    auto accept {[&](shared_ptr<NetworkServerConnection>) {
        entered_promise.set_value();
        std::this_thread::sleep_for(std::chrono::milliseconds {200});
        tcp_socket probe {};
        is_port_open = probe.connect("127.0.0.1", port);
    }};

    SECTION("TCP")
    {
        unique_nptr<NetworkServer> server {StartAsioServerOnFreePort(settings, port, accept)};

        tcp_socket client {};
        REQUIRE(client.connect("127.0.0.1", port));
        REQUIRE(entered.wait_for(std::chrono::seconds {5}) == std::future_status::ready);

        server.reset();
        CHECK(is_port_open);
    }

    SECTION("WebSockets")
    {
        BakerTests::OverrideSetting(settings.Network.SecuredWebSockets, false);
        unique_nptr<NetworkServer> server {StartWebSocketsServerOnFreePort(settings, accept)};
        port = numeric_cast<uint16_t>(settings.Network.WebSocketPort);

        RawWebClient client {settings};
        client.Send(WEB_UPGRADE_REQUEST);
        REQUIRE(entered.wait_for(std::chrono::seconds {5}) == std::future_status::ready);

        server.reset();
        CHECK(is_port_open);
    }
}

TEST_CASE("NetworkServerWebSocketsSendsDataThatComesWhileTheSenderIsAsked")
{
    REQUIRE(net_sockets::startup());

    auto settings {MakeServerNetworkSettings()};
    BakerTests::OverrideSetting(settings.Network.SecuredWebSockets, false);

    std::promise<shared_ptr<NetworkServerConnection>> accepted_promise {};
    auto accepted_future {accepted_promise.get_future()};
    auto server {StartWebSocketsServerOnFreePort(settings, [&](shared_ptr<NetworkServerConnection> conn) { accepted_promise.set_value(std::move(conn)); })};
    auto shutdown_server {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};

    RawWebClient client {settings};
    client.Send(WEB_UPGRADE_REQUEST);
    REQUIRE(client.ReceiveHeaders().starts_with("HTTP/1.1 101"));
    REQUIRE(accepted_future.wait_for(std::chrono::seconds {5}) == std::future_status::ready);

    shared_ptr<NetworkServerConnection> connection {accepted_future.get()};
    connection->SetAsyncCallbacks(MakeLateSender(*connection), [](const_span<uint8_t>) { }, []() { });
    connection->Dispatch();

    optional<WebFrame> frame {client.ReceiveFrame()};
    REQUIRE(frame);
    CHECK((frame->Payload == string_view("\x01\x02\x03")));
}

// Replies to pings share the output of a peer that does not read, so only the latest ping may wait for its reply
TEST_CASE("NetworkServerWebSocketsAnswersOnlyLatestPingWhileWriteIsPending")
{
    static constexpr int32_t PING_COUNT {2000};
    static constexpr size_t BATCH_SIZE {32 * 1024 * 1024};

    REQUIRE(net_sockets::startup());

    auto settings {MakeServerNetworkSettings()};
    BakerTests::OverrideSetting(settings.Network.SecuredWebSockets, false);

    std::atomic_bool batch_taken {};
    std::atomic_bool marker_received {};
    std::promise<shared_ptr<NetworkServerConnection>> accepted_promise {};
    auto accepted_future {accepted_promise.get_future()};

    auto server {StartWebSocketsServerOnFreePort(settings, [&](shared_ptr<NetworkServerConnection> conn) {
        conn->SetAsyncCallbacks([&]() -> vector<uint8_t> { return batch_taken.exchange(true) ? vector<uint8_t> {} : vector<uint8_t>(BATCH_SIZE, uint8_t {0xAB}); }, //
            [&](const_span<uint8_t>) { marker_received.store(true); }, []() {});
        accepted_promise.set_value(std::move(conn));
    })};
    auto shutdown_server {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};

    RawWebClient client {settings};
    client.Send(WEB_UPGRADE_REQUEST);
    REQUIRE(client.ReceiveHeaders().starts_with("HTTP/1.1 101"));
    REQUIRE(accepted_future.wait_for(std::chrono::seconds {5}) == std::future_status::ready);

    // An idle connection answers at once
    client.SendFrame(9, "idle");
    optional<WebFrame> idle_pong {client.ReceiveFrame()};
    REQUIRE(idle_pong);
    CHECK(idle_pong->Opcode == 10);
    CHECK(idle_pong->Payload == "idle");

    shared_ptr<NetworkServerConnection> connection {accepted_future.get()};
    connection->Dispatch();

    for (int32_t i {0}; i != PING_COUNT; ++i) {
        client.SendFrame(9, std::format("ping {}", i));
    }

    // The data frame behind the pings proves that the server has read all of them before the peer starts reading
    client.SendFrame(2, "marker");
    REQUIRE(WaitForCondition([&marker_received] { return marker_received.load(); }, std::chrono::milliseconds {5000}));

    optional<WebFrame> data_frame {client.ReceiveFrame()};
    REQUIRE(data_frame);
    CHECK(data_frame->Opcode == 2);
    CHECK(data_frame->Payload.size() == BATCH_SIZE);

    optional<WebFrame> delayed_pong {client.ReceiveFrame()};
    REQUIRE(delayed_pong);
    CHECK(delayed_pong->Opcode == 10);
    CHECK(delayed_pong->Payload == strex("ping {}", PING_COUNT - 1).str());

    client.SendFrame(9, "last");
    optional<WebFrame> last_pong {client.ReceiveFrame()};
    REQUIRE(last_pong);
    CHECK(last_pong->Payload == "last");
}

// The drafts that preceded RFC 6455 are refused, because the oldest of them reads messages without a size limit
TEST_CASE("NetworkServerWebSocketsAcceptsOnlyCurrentProtocolVersion")
{
    REQUIRE(net_sockets::startup());

    auto settings {MakeServerNetworkSettings()};
    BakerTests::OverrideSetting(settings.Network.SecuredWebSockets, false);

    std::atomic_int accepted_count {};
    auto server {StartWebSocketsServerOnFreePort(settings, [&accepted_count](shared_ptr<NetworkServerConnection> conn) {
        ignore_unused(conn);
        accepted_count.fetch_add(1);
    })};
    auto shutdown_server {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};

    string request {};

    SECTION("A handshake without a version")
    {
        request = "GET / HTTP/1.1\r\n"
                  "Host: 127.0.0.1\r\n"
                  "Upgrade: WebSocket\r\n"
                  "Connection: Upgrade\r\n"
                  "Origin: http://127.0.0.1\r\n"
                  "Sec-WebSocket-Key1: 4 @1  46546xW%0l 1 5\r\n"
                  "Sec-WebSocket-Key2: 12998 5 Y3 1  .P00\r\n"
                  "Sec-WebSocket-Protocol: binary\r\n\r\n"
                  "^n:ds[4U";
    }
    SECTION("Version 7")
    {
        request = strex(WEB_UPGRADE_REQUEST).replace("Version: 13", "Version: 7");
    }
    SECTION("Version 8")
    {
        request = strex(WEB_UPGRADE_REQUEST).replace("Version: 13", "Version: 8");
    }

    RawWebClient draft_client {settings};
    draft_client.Send(request);

    string refusal {draft_client.ReceiveHeaders()};
    CAPTURE(refusal);
    CHECK(refusal.starts_with("HTTP/1.1 426"));
    CHECK(refusal.contains("Sec-WebSocket-Version: 13"));
    CHECK(accepted_count.load() == 0);

    RawWebClient current_client {settings};
    current_client.Send(WEB_UPGRADE_REQUEST);
    CHECK(current_client.ReceiveHeaders().starts_with("HTTP/1.1 101"));
    CHECK(WaitForCondition([&accepted_count] { return accepted_count.load() == 1; }));
}

TEST_CASE("NetworkServerWebSocketsRefusesHttpBodyBeforeReadingIt")
{
    REQUIRE(net_sockets::startup());

    auto settings {MakeServerNetworkSettings()};
    BakerTests::OverrideSetting(settings.Network.SecuredWebSockets, false);

    auto server {StartWebSocketsServerOnFreePort(settings, [](shared_ptr<NetworkServerConnection> conn) { ignore_unused(conn); })};
    auto shutdown_server {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};

    RawWebClient client {settings};
    client.Send("POST / HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 1048576\r\n\r\n");
    string refusal {client.ReceiveHeaders()};
    CAPTURE(refusal);
    CHECK(refusal.starts_with("HTTP/1.1 413"));
}

TEST_CASE("NetworkServerWebSocketsNamesTheMissingCertificateSetting")
{
    auto settings {MakeServerNetworkSettings()};
    BakerTests::OverrideSetting(settings.Network.SecuredWebSockets, true);

    auto start_server {[&settings] { return NetworkServer::StartWebSocketsServer(&settings, [](shared_ptr<NetworkServerConnection> conn) { ignore_unused(conn); }); }};

    CHECK_THROWS_WITH(start_server(), Catch::Matchers::ContainsSubstring("ServerNetwork.WssPrivateKeyPath is not set"));

    BakerTests::OverrideSetting(settings.ServerNetwork.WssPrivateKeyPath, string {"key.pem"});
    CHECK_THROWS_WITH(start_server(), Catch::Matchers::ContainsSubstring("ServerNetwork.WssCertificatePath is not set"));
}

#if !FO_MEMORY_SANITIZER
// LibreSSL takes random bytes from libc and hashes in assembler. Neither is instrumented, so the memory sanitizer
// reports the buffers they fill as uninitialized
struct TestCertificate
{
    string Certificate {};
    string PrivateKey {};
};

static auto TakePem(BIO* pem) -> string
{
    string text {};
    std::array<char, 1024> chunk {};

    for (int32_t size {BIO_read(pem, chunk.data(), numeric_cast<int32_t>(chunk.size()))}; size > 0; size = BIO_read(pem, chunk.data(), numeric_cast<int32_t>(chunk.size()))) {
        text.append(chunk.data(), numeric_cast<size_t>(size));
    }

    return text;
}

// Self-signed, with the serial number telling a test which certificate a listener presents
static auto MakeTestCertificate(int32_t serial, int32_t key_type) -> TestCertificate
{
    EVP_PKEY_CTX* key_context {EVP_PKEY_CTX_new_id(key_type, nullptr)};
    EVP_PKEY* key {};
    X509* certificate {X509_new()};
    BIO* certificate_pem {BIO_new(BIO_s_mem())};
    BIO* key_pem {BIO_new(BIO_s_mem())};
    auto release {scope_exit([&]() noexcept {
        BIO_free(key_pem);
        BIO_free(certificate_pem);
        X509_free(certificate);
        EVP_PKEY_free(key);
        EVP_PKEY_CTX_free(key_context);
    })};

    bool key_ready {EVP_PKEY_keygen_init(key_context) == 1};

    if (key_type == EVP_PKEY_EC) {
        key_ready = key_ready && EVP_PKEY_CTX_set_ec_paramgen_curve_nid(key_context, NID_X9_62_prime256v1) == 1;
    }
    else {
        key_ready = key_ready && EVP_PKEY_CTX_set_rsa_keygen_bits(key_context, 2048) == 1;
    }

    key_ready = key_ready && EVP_PKEY_keygen(key_context, &key) == 1;
    FO_VERIFY_AND_THROW(key_ready, "Can't generate the test key");

    X509_NAME* name {X509_get_subject_name(certificate)};
    bool certificate_ready {X509_set_version(certificate, 2) == 1 && ASN1_INTEGER_set(X509_get_serialNumber(certificate), serial) == 1};
    certificate_ready = certificate_ready && X509_gmtime_adj(X509_getm_notBefore(certificate), -3600) != nullptr && X509_gmtime_adj(X509_getm_notAfter(certificate), 3600) != nullptr;
    certificate_ready = certificate_ready && X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("localhost"), -1, -1, 0) == 1;
    certificate_ready = certificate_ready && X509_set_issuer_name(certificate, name) == 1 && X509_set_pubkey(certificate, key) == 1 && X509_sign(certificate, key, EVP_sha256()) > 0;
    certificate_ready = certificate_ready && PEM_write_bio_X509(certificate_pem, certificate) == 1 && PEM_write_bio_PrivateKey(key_pem, key, nullptr, nullptr, 0, nullptr, nullptr) == 1;
    FO_VERIFY_AND_THROW(certificate_ready, "Can't build the test certificate");

    return {.Certificate = TakePem(certificate_pem), .PrivateKey = TakePem(key_pem)};
}

// Returns the serial number of the presented certificate, or nothing when the listener does not answer
static auto GetPresentedCertificateSerial(const GlobalSettings& settings) -> optional<int32_t>
{
    asio::io_context context {};
    asio::ssl::context tls_context {asio::ssl::context::tls_client};
    tls_context.set_verify_mode(asio::ssl::verify_none);
    asio::ssl::stream<asio::ip::tcp::socket> stream {context, tls_context};
    std::error_code handshake_error {asio::error::timed_out};

    stream.next_layer().async_connect(asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), numeric_cast<uint16_t>(settings.Network.WebSocketPort)), [&](const std::error_code& connect_error) {
        if (!connect_error) {
            stream.async_handshake(asio::ssl::stream_base::client, [&](const std::error_code& error) { handshake_error = error; });
        }
    });
    context.run_for(std::chrono::seconds {5});

    if (handshake_error) {
        return std::nullopt;
    }

    X509* certificate {SSL_get_peer_certificate(stream.native_handle())};
    auto release {scope_exit([&]() noexcept { X509_free(certificate); })};

    if (certificate == nullptr) {
        return std::nullopt;
    }

    return numeric_cast<int32_t>(ASN1_INTEGER_get(X509_get_serialNumber(certificate)));
}

// A certificate renewal replaces two files one after the other, so a listener can meet a pair that does not match
TEST_CASE("NetworkServerWebSocketsKeepsListeningWhileCertificateIsUnreadable")
{
    REQUIRE(net_sockets::startup());

    string test_dir {fs::path_to_string(std::filesystem::temp_directory_path() / std::format("fo_wss_certificate_{}", platform::get_current_process_id_str()))};
    REQUIRE(fs::create_directories(test_dir));
    auto remove_test_dir {scope_exit([&test_dir]() noexcept { ignore_unused(fs::remove_dir_tree(test_dir)); })};

    string certificate_path {strex(test_dir).combine_path("certificate.pem")};
    string key_path {strex(test_dir).combine_path("key.pem")};
    TestCertificate first {MakeTestCertificate(1, EVP_PKEY_EC)};
    TestCertificate second {MakeTestCertificate(2, EVP_PKEY_EC)};
    TestCertificate other_type {MakeTestCertificate(3, EVP_PKEY_RSA)};
    REQUIRE(fs::write_file(certificate_path, first.Certificate));
    REQUIRE(fs::write_file(key_path, first.PrivateKey));

    auto settings {MakeServerNetworkSettings()};
    BakerTests::OverrideSetting(settings.Network.SecuredWebSockets, true);
    BakerTests::OverrideSetting(settings.ServerNetwork.WssCertificatePath, certificate_path);
    BakerTests::OverrideSetting(settings.ServerNetwork.WssPrivateKeyPath, key_path);

    auto server {StartWebSocketsServerOnFreePort(settings, [](shared_ptr<NetworkServerConnection> conn) { ignore_unused(conn); })};
    auto shutdown_server {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};

    CHECK(GetPresentedCertificateSerial(settings) == 1);

    auto check_first_certificate_stays {[&settings] {
        for (int32_t i {0}; i != 3; ++i) {
            CAPTURE(i);
            REQUIRE(GetPresentedCertificateSerial(settings) == 1);
        }
    }};

    // The certificate is already new while the key is still old
    REQUIRE(fs::write_file(certificate_path, second.Certificate));
    check_first_certificate_stays();

    // The same, but the renewal also changes the key type, which loads without an error
    REQUIRE(fs::write_file(certificate_path, other_type.Certificate));
    check_first_certificate_stays();

    REQUIRE(fs::remove_file(certificate_path));
    check_first_certificate_stays();

    REQUIRE(fs::write_file(certificate_path, second.Certificate));
    REQUIRE(fs::write_file(key_path, second.PrivateKey));

    // The connection being accepted may already own the previous context, the one after it may not
    ignore_unused(GetPresentedCertificateSerial(settings));
    CHECK(GetPresentedCertificateSerial(settings) == 2);
}
#endif

#if FO_LINUX && !FO_UNDEFINED_SANITIZER
// A failed accept completes again at once while the cause lasts, so the listener must pause instead of spinning
TEST_CASE("NetworkServerWebSocketsResumesAcceptAfterDescriptorExhaustion")
{
    REQUIRE(net_sockets::startup());

    auto settings {MakeServerNetworkSettings()};
    BakerTests::OverrideSetting(settings.Network.SecuredWebSockets, false);

    auto server {StartWebSocketsServerOnFreePort(settings, [](shared_ptr<NetworkServerConnection> conn) { ignore_unused(conn); })};
    auto shutdown_server {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};

    asio::io_context context {};
    asio::ip::tcp::socket client {context};
    client.open(asio::ip::tcp::v4());

    {
        DescriptorExhaustion exhaustion {};
        client.connect(asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), numeric_cast<uint16_t>(settings.Network.WebSocketPort)));
        asio::write(client, asio::buffer(WEB_UPGRADE_REQUEST.data(), WEB_UPGRADE_REQUEST.size()));

        std::chrono::microseconds cpu_time_before {GetProcessCpuTime()};
        std::this_thread::sleep_for(std::chrono::milliseconds {1000});
        CHECK(GetProcessCpuTime() - cpu_time_before < std::chrono::milliseconds {500});
        CHECK(client.available() == 0);
    }

    std::array<char, 12> status {};
    asio::read(client, asio::buffer(status));
    CHECK(string_view(status.data(), status.size()) == "HTTP/1.1 101");
}
#endif

#endif

FO_END_NAMESPACE
