// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "ClientConnection.h"
#include "NetSockets.h"
#include "NetworkClient.h"
#include "NetworkServer.h"
#include "NetworkUdp.h"
#include "Test_BakerHelpers.h"

FO_BEGIN_NAMESPACE

namespace
{
    static std::atomic_uint16_t TestClientPort {28000};

    class ThrowingNetworkClientConnection final : public NetworkClientConnection
    {
    public:
        explicit ThrowingNetworkClientConnection(ClientNetworkSettings& settings) :
            NetworkClientConnection(SettingsPtr(settings))
        {
        }

        [[nodiscard]] auto GetDisconnectCount() const noexcept -> size_t { return _disconnectCount; }

        void SetConnectingState() noexcept
        {
            _isConnecting = true;
            _isConnected = false;
        }

        void SetConnectedState() noexcept
        {
            _isConnecting = false;
            _isConnected = true;
        }

        static auto CollectMessages(vector<uint8_t>& buf, const vector<vector<uint8_t>>& messages, size_t& read_count) -> size_t
        {
            return CollectStream(buf, [&](span<uint8_t> tail) -> size_t {
                if (read_count == messages.size()) {
                    return 0;
                }

                const auto& message {messages[read_count]};
                REQUIRE(message.size() <= tail.size());
                std::copy(message.begin(), message.end(), tail.begin());
                read_count++;
                return message.size();
            });
        }

        [[nodiscard]] static auto GetStreamPassLimit() noexcept -> size_t { return STREAM_PASS_LIMIT; }

        void ThrowOnCheck() noexcept { _throwOnCheck = true; }
        void ThrowOnSend() noexcept { _throwOnSend = true; }
        void ThrowOnReceive() noexcept { _throwOnReceive = true; }

    protected:
        auto CheckStatusImpl(bool for_write) -> bool override
        {
            ignore_unused(for_write);

            if (_throwOnCheck) {
                throw std::runtime_error("check failure");
            }

            return true;
        }

        auto SendDataImpl(const_span<uint8_t> buf) -> size_t override
        {
            if (_throwOnSend) {
                throw std::runtime_error("send failure");
            }

            return buf.size();
        }

        auto ReceiveDataImpl(vector<uint8_t>& buf) -> size_t override
        {
            if (_throwOnReceive) {
                throw std::runtime_error("receive failure");
            }

            if (buf.empty()) {
                return 0;
            }

            buf[0] = uint8_t {42};
            return 1;
        }

        void DisconnectImpl() noexcept override { _disconnectCount++; }

    private:
        static auto SettingsPtr(ClientNetworkSettings& settings) noexcept -> ptr<ClientNetworkSettings> { return &settings; }

        bool _throwOnCheck {};
        bool _throwOnSend {};
        bool _throwOnReceive {};
        size_t _disconnectCount {};
    };

    static auto MakeClientNetworkSettings() -> GlobalSettings
    {
        auto settings {GlobalSettings(false)};

        settings.SetupDefaultSettings();
        settings.ApplyAutoSettings({});

        return settings;
    }

    // Plays the proxy for one client: answers its requests in turn and returns the first of them
    static auto AnswerProxyClient(tcp_server& proxy, const vector<vector<uint8_t>>& answers) -> vector<uint8_t>
    {
        vector<uint8_t> first_request {};

        if (!proxy.can_accept(std::chrono::seconds {5})) {
            return first_request;
        }

        tcp_socket client {proxy.accept()};

        for (const auto& answer : answers) {
            if (!client.can_read(std::chrono::seconds {5})) {
                break;
            }

            array<uint8_t, 256> buf {};
            int32_t len {client.receive(buf)};

            if (first_request.empty() && len > 0) {
                first_request.assign(buf.begin(), buf.begin() + numeric_cast<ptrdiff_t>(len));
            }

            (void)client.send(answer);
        }

        return first_request;
    }
}

TEST_CASE("NetworkClientInterthreadSendReceiveAndDisconnect")
{
    auto settings {MakeClientNetworkSettings()};
    auto port {TestClientPort.fetch_add(1)};
    BakerTests::OverrideSetting(settings.Network.ServerPort, port);

    InterthreadDataCallback server_send_to_client {};
    vector<uint8_t> server_received {};
    size_t client_disconnect_count {0};

    REQUIRE(AddInterthreadListener(port, [&](InterthreadClientEnd client) -> InterthreadDataCallback {
        server_send_to_client = std::move(client.Receive);

        return [&](const_span<uint8_t> buf) {
            if (buf.empty()) {
                client_disconnect_count++;
            }
            else {
                server_received.assign(buf.begin(), buf.end());
            }
        };
    }));

    auto cleanup {scope_exit([port]() noexcept { safe_call([port] { (void)RemoveInterthreadListener(port); }); })};

    auto conn {NetworkClientConnection::CreateInterthreadConnection(&settings)};
    REQUIRE(server_send_to_client);

    CHECK_FALSE(conn->IsConnecting());
    CHECK(conn->IsConnected());
    CHECK(conn->CheckStatus(true));
    CHECK_FALSE(conn->CheckStatus(false));

    vector<uint8_t> incoming_data {1, 2, 3};
    server_send_to_client(incoming_data);

    CHECK(conn->CheckStatus(false));

    auto recv_data {conn->ReceiveData()};
    CHECK(vector<uint8_t>(recv_data.begin(), recv_data.end()) == incoming_data);
    CHECK(conn->GetBytesReceived() == incoming_data.size());

    vector<uint8_t> outgoing_data {4, 5, 6, 7};
    CHECK(conn->SendData(outgoing_data) == outgoing_data.size());
    CHECK(server_received == outgoing_data);
    CHECK(conn->GetBytesSend() == outgoing_data.size());

    conn->Disconnect();

    CHECK_FALSE(conn->IsConnecting());
    CHECK_FALSE(conn->IsConnected());
    CHECK(client_disconnect_count == 1);
    CHECK_FALSE(conn->CheckStatus(true));
    CHECK(conn->SendData(outgoing_data) == 0);
    CHECK(conn->ReceiveData().empty());

    conn->Disconnect();
    CHECK(client_disconnect_count == 1);
}

TEST_CASE("NetworkClientInterthreadHandlesServerDisconnect")
{
    auto settings {MakeClientNetworkSettings()};
    auto port {TestClientPort.fetch_add(1)};
    BakerTests::OverrideSetting(settings.Network.ServerPort, port);

    InterthreadDataCallback server_send_to_client {};

    REQUIRE(AddInterthreadListener(port, [&](InterthreadClientEnd client) -> InterthreadDataCallback {
        server_send_to_client = std::move(client.Receive);

        return [](const_span<uint8_t>) { };
    }));

    auto cleanup {scope_exit([port]() noexcept { safe_call([port] { (void)RemoveInterthreadListener(port); }); })};

    auto conn {NetworkClientConnection::CreateInterthreadConnection(&settings)};
    REQUIRE(server_send_to_client);

    server_send_to_client({});

    CHECK_FALSE(conn->CheckStatus(false));
    CHECK_FALSE(conn->IsConnecting());
    CHECK_FALSE(conn->IsConnected());
    CHECK(conn->ReceiveData().empty());
}

TEST_CASE("NetworkClientCollectsEveryQueuedMessageInOnePass")
{
    // A browser socket yields one message per read and never fills the buffer
    vector<vector<uint8_t>> messages {};
    vector<uint8_t> expected {};

    for (uint8_t i {0}; i < 64; i++) {
        messages.emplace_back(vector<uint8_t> {i, numeric_cast<uint8_t>(i + 1), numeric_cast<uint8_t>(i + 2)});
        expected.insert(expected.end(), messages.back().begin(), messages.back().end());
    }

    vector<uint8_t> buf(256);
    size_t read_count {0};
    size_t len {ThrowingNetworkClientConnection::CollectMessages(buf, messages, read_count)};

    CHECK(read_count == messages.size());
    REQUIRE(len == expected.size());
    CHECK(vector<uint8_t>(buf.begin(), buf.begin() + numeric_cast<ptrdiff_t>(len)) == expected);
}

TEST_CASE("NetworkClientLimitsOneStreamPass")
{
    size_t limit {ThrowingNetworkClientConnection::GetStreamPassLimit()};
    vector<vector<uint8_t>> messages(8, vector<uint8_t>(limit / 4));
    vector<uint8_t> buf(limit / 4);
    size_t read_count {0};

    CHECK(ThrowingNetworkClientConnection::CollectMessages(buf, messages, read_count) == limit);
    CHECK(read_count == 4);
    CHECK(ThrowingNetworkClientConnection::CollectMessages(buf, messages, read_count) == limit);
    CHECK(read_count == messages.size());
    CHECK(ThrowingNetworkClientConnection::CollectMessages(buf, messages, read_count) == 0);
}

TEST_CASE("NetworkClientSocketsDeliverDataSentBeforeClosure")
{
    REQUIRE(net_sockets::startup());

    tcp_server server {};
    REQUIRE(server.listen("127.0.0.1", 0));

    auto settings {MakeClientNetworkSettings()};
    BakerTests::OverrideSetting(settings.Network.ServerPort, server.local_port());
    BakerTests::OverrideSetting(settings.ClientNetwork.ServerHost, string {"127.0.0.1"});

    auto conn {NetworkClientConnection::CreateSocketsConnection(&settings)};
    REQUIRE(server.can_accept(std::chrono::seconds {5}));
    tcp_socket peer {server.accept()};
    REQUIRE(peer.is_valid());

    auto wait_status {[&conn](bool for_write) {
        nanotime deadline {nanotime::now() + std::chrono::seconds {5}};

        while (nanotime::now() < deadline) {
            if (conn->CheckStatus(for_write)) {
                return true;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds {1});
        }

        return false;
    }};

    REQUIRE(wait_status(true));
    REQUIRE(conn->IsConnected());

    vector<uint8_t> farewell {1, 2, 3, 4, 5};
    REQUIRE(peer.send(farewell) == numeric_cast<int32_t>(farewell.size()));
    peer.close();

    REQUIRE(wait_status(false));
    auto recv_data {conn->ReceiveData()};
    CHECK(vector<uint8_t>(recv_data.begin(), recv_data.end()) == farewell);
    CHECK(conn->IsConnected());

    REQUIRE(wait_status(false));
    CHECK_THROWS_AS(conn->ReceiveData(), NetworkClientException);
    CHECK_FALSE(conn->IsConnected());
}

TEST_CASE("NetworkClientSocketsConnectToTheServerItselfWithoutAProxy")
{
    REQUIRE(net_sockets::startup());

    tcp_server server {};
    REQUIRE(server.listen("127.0.0.1", 0));
    tcp_server proxy {};
    REQUIRE(proxy.listen("127.0.0.1", 0));

    string proxy_type {GENERATE(string {"None"}, string {})};
    CAPTURE(proxy_type);

    auto settings {MakeClientNetworkSettings()};
    BakerTests::OverrideSetting(settings.Network.ServerPort, server.local_port());
    BakerTests::OverrideSetting(settings.ClientNetwork.ServerHost, string {"127.0.0.1"});
    BakerTests::OverrideSetting(settings.ClientNetwork.ProxyType, proxy_type);
    BakerTests::OverrideSetting(settings.ClientNetwork.ProxyHost, string {"127.0.0.1"});
    BakerTests::OverrideSetting(settings.ClientNetwork.ProxyPort, proxy.local_port());

    auto conn {NetworkClientConnection::CreateSocketsConnection(&settings)};
    CHECK(server.can_accept(std::chrono::seconds {5}));
    CHECK_FALSE(proxy.can_accept());
}

TEST_CASE("NetworkClientSocketsSpeakTheProtocolOfTheProxyType")
{
    REQUIRE(net_sockets::startup());

    string proxy_type {};
    vector<uint8_t> expected_request {};
    vector<vector<uint8_t>> answers {};

    SECTION("Socks4")
    {
        proxy_type = "Socks4";
        expected_request = {4, 1, 0x0F, 0xA0, 127, 0, 0, 1, 0};
        answers.emplace_back(vector<uint8_t> {0, 0x5A});
    }

    SECTION("Socks5")
    {
        proxy_type = "Socks5";
        expected_request = {5, 1, 2};
        answers.emplace_back(vector<uint8_t> {5, 0});
        answers.emplace_back(vector<uint8_t> {5, 0});
    }

    SECTION("Http")
    {
        proxy_type = "Http";
        string_view request {"CONNECT 127.0.0.1:4000 HTTP/1.0\r\n\r\n"};
        string_view answer {"HTTP/1.0 200 Connection established\r\n\r\n"};
        expected_request.assign(request.begin(), request.end());
        answers.emplace_back(vector<uint8_t>(answer.begin(), answer.end()));
    }

    tcp_server proxy {};
    REQUIRE(proxy.listen("127.0.0.1", 0));

    auto settings {MakeClientNetworkSettings()};
    BakerTests::OverrideSetting(settings.Network.ServerPort, 4000);
    BakerTests::OverrideSetting(settings.ClientNetwork.ServerHost, string {"127.0.0.1"});
    BakerTests::OverrideSetting(settings.ClientNetwork.ProxyType, proxy_type);
    BakerTests::OverrideSetting(settings.ClientNetwork.ProxyHost, string {"127.0.0.1"});
    BakerTests::OverrideSetting(settings.ClientNetwork.ProxyPort, proxy.local_port());

    // The connection object talks to the proxy until the way to the server is open, so the proxy needs its own thread
    vector<uint8_t> first_request {};
    thread proxy_thread {run_thread("TestProxy", [&] { first_request = AnswerProxyClient(proxy, answers); })};

    unique_nptr<NetworkClientConnection> conn {};
    CHECK_NOTHROW(conn = NetworkClientConnection::CreateSocketsConnection(&settings));
    proxy_thread.join();

    CHECK(first_request == expected_request);
    REQUIRE(conn);
    CHECK(conn->IsConnected());
}

TEST_CASE("ClientConnectionReportsAnUnknownProxyTypeWithoutConnecting")
{
    REQUIRE(net_sockets::startup());

    tcp_server server {};
    REQUIRE(server.listen("127.0.0.1", 0));

    string proxy_type {GENERATE(string {"Socks6"}, string {"socks5"}, string {"1"})};
    CAPTURE(proxy_type);

    auto settings {MakeClientNetworkSettings()};
    BakerTests::OverrideSetting(settings.Network.ServerPort, server.local_port());
    BakerTests::OverrideSetting(settings.ClientNetwork.ServerHost, string {"127.0.0.1"});
    BakerTests::OverrideSetting(settings.ClientNetwork.ProxyType, proxy_type);
    BakerTests::OverrideSetting(settings.ClientNetwork.ProxyHost, string {"127.0.0.1"});
    BakerTests::OverrideSetting(settings.ClientNetwork.ProxyPort, server.local_port());

    CHECK_THROWS_WITH(NetworkClientConnection::CreateSocketsConnection(&settings), Catch::Matchers::ContainsSubstring("expected None, Socks4, Socks5 or Http") && Catch::Matchers::ContainsSubstring("ClientNetwork.ProxyType") && Catch::Matchers::ContainsSubstring(proxy_type.c_str()));

    size_t connect_call_count {0};
    optional<ClientConnection::ConnectResult> connect_result {};
    ClientConnection client {&settings, ClientConnection::ResourceMode::Platform};

    client.SetConnectHandler([&](ClientConnection::ConnectResult result) {
        connect_call_count++;
        connect_result = result;
    });

    CHECK_NOTHROW(client.Connect());
    CHECK(connect_call_count == 1);
    CHECK(connect_result == ClientConnection::ConnectResult::Failed);
    CHECK_FALSE(client.IsConnecting());

    // The proxy and the server share one listener here, so neither was contacted
    CHECK_FALSE(server.can_accept(std::chrono::milliseconds {100}));
}

TEST_CASE("ClientConnectionRequiredInterthreadNeverFallsBackToSockets")
{
    // Sockets start up front so a wrong branch reaches a live socket attempt; a socket creation
    // failure would otherwise fake the expected immediate Failed callback and hide the missing check
    REQUIRE(net_sockets::startup());

    auto settings {MakeClientNetworkSettings()};
    uint16_t port {TestClientPort.fetch_add(1)};
    BakerTests::OverrideSetting(settings.Network.ServerPort, port);
    BakerTests::OverrideSetting(settings.ClientNetwork.RequireInterthreadTransport, true);
    REQUIRE_FALSE(HasInterthreadListener(port));

    SECTION("TcpPreference")
    {
        BakerTests::OverrideSetting(settings.ClientNetwork.UseUdp, false);
    }

    SECTION("UdpPreference")
    {
        BakerTests::OverrideSetting(settings.ClientNetwork.UseUdp, true);
    }

    size_t connect_call_count {0};
    optional<ClientConnection::ConnectResult> connect_result {};
    ClientConnection client {&settings, ClientConnection::ResourceMode::Platform};

    client.SetConnectHandler([&](ClientConnection::ConnectResult result) {
        connect_call_count++;
        connect_result = result;
    });

    client.Connect();

    CHECK(connect_call_count == 1);
    CHECK(connect_result == ClientConnection::ConnectResult::Failed);
    CHECK_FALSE(client.IsConnecting());
    CHECK_FALSE(client.IsConnected());

    CHECK_NOTHROW(client.Process());
    client.Disconnect();
    CHECK(connect_call_count == 1);
}

TEST_CASE("ClientConnectionRequiredInterthreadUsesAvailableListener")
{
    auto settings {MakeClientNetworkSettings()};
    uint16_t port {TestClientPort.fetch_add(1)};
    BakerTests::OverrideSetting(settings.Network.ServerPort, port);
    BakerTests::OverrideSetting(settings.ClientNetwork.RequireInterthreadTransport, true);
    BakerTests::OverrideSetting(settings.ClientNetwork.UseUdp, true);

    size_t accept_count {0};

    REQUIRE(AddInterthreadListener(port, [&](InterthreadClientEnd) -> InterthreadDataCallback {
        accept_count++;

        return [](const_span<uint8_t>) { };
    }));

    {
        auto cleanup {scope_exit([port]() noexcept { safe_call([port] { (void)RemoveInterthreadListener(port); }); })};

        size_t connect_call_count {0};
        optional<ClientConnection::ConnectResult> connect_result {};
        ClientConnection client {&settings, ClientConnection::ResourceMode::Platform};

        client.SetConnectHandler([&](ClientConnection::ConnectResult result) {
            connect_call_count++;
            connect_result = result;
        });

        client.Connect();

        CHECK(accept_count == 1);
        CHECK(client.IsConnecting());
        CHECK_FALSE(client.IsConnected());
        CHECK(connect_call_count == 0);

        client.Disconnect();
        CHECK(connect_call_count == 1);
        CHECK(connect_result == ClientConnection::ConnectResult::Failed);
        CHECK_FALSE(client.IsConnecting());
        CHECK_FALSE(client.IsConnected());
        CHECK(accept_count == 1);
    }

    CHECK_FALSE(HasInterthreadListener(port));
}

TEST_CASE("ClientConnectionInterthreadNotRequiredKeepsSocketAttempt")
{
    REQUIRE(net_sockets::startup());

    auto settings {MakeClientNetworkSettings()};
    uint16_t port {TestClientPort.fetch_add(1)};
    BakerTests::OverrideSetting(settings.Network.ServerPort, port);
    BakerTests::OverrideSetting(settings.ClientNetwork.ServerHost, string {"127.0.0.1"});
    REQUIRE_FALSE(HasInterthreadListener(port));

    SECTION("DefaultSetting")
    {
        CHECK_FALSE(settings.ClientNetwork.RequireInterthreadTransport);
    }

    SECTION("ExplicitFalse")
    {
        BakerTests::OverrideSetting(settings.ClientNetwork.RequireInterthreadTransport, false);
    }

    SECTION("ExplicitFalseUdpPreference")
    {
        BakerTests::OverrideSetting(settings.ClientNetwork.RequireInterthreadTransport, false);
        BakerTests::OverrideSetting(settings.ClientNetwork.UseUdp, true);
    }

    size_t connect_call_count {0};
    optional<ClientConnection::ConnectResult> connect_result {};
    ClientConnection client {&settings, ClientConnection::ResourceMode::Platform};

    client.SetConnectHandler([&](ClientConnection::ConnectResult result) {
        connect_call_count++;
        connect_result = result;
    });

    client.Connect();

    // Only the immediate state counts: the OS outcome of the attempt arrives only once it is pumped
    CHECK(connect_call_count == 0);
    CHECK_FALSE(connect_result.has_value());
    CHECK(client.IsConnecting());
    CHECK_FALSE(client.IsConnected());

    client.Disconnect();
    CHECK(connect_call_count == 1);
}

TEST_CASE("ClientConnectionDisconnectsOnMalformedCompressedInput")
{
    auto settings {MakeClientNetworkSettings()};
    auto port {TestClientPort.fetch_add(1)};
    BakerTests::ApplyTestChannelKeys(settings);
    BakerTests::OverrideSetting(settings.Network.ServerPort, port);
    BakerTests::OverrideSetting(settings.Network.DisableZlibCompression, false);

    // The garbage has to arrive inside a valid channel, or the channel rejects it before any decompression
    SecureChannelIdentity server_identity {ParseSecureChannelKey(BakerTests::TEST_CHANNEL_SECRET_KEY, "Test")};
    SecureChannel server_channel {server_identity};
    InterthreadDataCallback server_send_to_client {};
    size_t client_disconnect_count {0};

    REQUIRE(AddInterthreadListener(port, [&](InterthreadClientEnd client) -> InterthreadDataCallback {
        server_send_to_client = std::move(client.Receive);

        return [&](const_span<uint8_t> buf) {
            if (buf.empty()) {
                client_disconnect_count++;
            }
            else {
                vector<uint8_t> plaintext {};
                server_channel.Receive(buf, plaintext);
            }
        };
    }));

    auto cleanup {scope_exit([port]() noexcept { safe_call([port] { (void)RemoveInterthreadListener(port); }); })};

    optional<ClientConnection::ConnectResult> connect_result {};
    ClientConnection client {&settings, ClientConnection::ResourceMode::Platform};
    client.SetConnectHandler([&](ClientConnection::ConnectResult result) { connect_result = result; });
    client.Connect();
    REQUIRE(server_send_to_client);

    CHECK_NOTHROW(client.Process());
    REQUIRE(server_channel.IsEstablished());

    vector<uint8_t> answer_and_invalid {};
    server_channel.Seal(vector<uint8_t> {0x00, 0x00}, answer_and_invalid);
    server_send_to_client(answer_and_invalid);

    CHECK_NOTHROW(client.Process());
    CHECK_FALSE(client.IsConnecting());
    CHECK_FALSE(client.IsConnected());
    CHECK(connect_result == ClientConnection::ConnectResult::Failed);
    CHECK(client_disconnect_count == 1);
}

TEST_CASE("NetworkClientWrapperDisconnectsAndRethrowsOnImplExceptions")
{
    auto settings {MakeClientNetworkSettings()};
    ThrowingNetworkClientConnection conn {settings};

    SECTION("CheckStatusWhileConnecting")
    {
        conn.SetConnectingState();
        conn.ThrowOnCheck();

        CHECK_THROWS(conn.CheckStatus(false));
        CHECK_FALSE(conn.IsConnecting());
        CHECK_FALSE(conn.IsConnected());
        CHECK(conn.GetDisconnectCount() == 1);
    }

    SECTION("SendDataWhileConnected")
    {
        conn.SetConnectedState();
        conn.ThrowOnSend();

        CHECK_THROWS(conn.SendData(vector<uint8_t> {7, 8, 9}));
        CHECK_FALSE(conn.IsConnecting());
        CHECK_FALSE(conn.IsConnected());
        CHECK(conn.GetDisconnectCount() == 1);
        CHECK(conn.GetBytesSend() == 0);
    }

    SECTION("ReceiveDataWhileConnected")
    {
        conn.SetConnectedState();
        conn.ThrowOnReceive();

        CHECK_THROWS(conn.ReceiveData());
        CHECK_FALSE(conn.IsConnecting());
        CHECK_FALSE(conn.IsConnected());
        CHECK(conn.GetDisconnectCount() == 1);
        CHECK(conn.GetBytesReceived() == 0);
    }
}

TEST_CASE("NetworkClientSocketsTalksToARealServer")
{
    // The socket transports were previously assumed untestable, but a server on a loopback port is enough:
    // the client dials 127.0.0.1 and the whole connect / send / receive / disconnect path runs for real
    REQUIRE(net_sockets::startup());

    auto server_settings {MakeClientNetworkSettings()};
    auto client_settings {MakeClientNetworkSettings()};

    std::mutex accepted_locker {};
    vector<shared_ptr<NetworkServerConnection>> accepted {};

    uint16_t port {0};
    string startup_error {};
    auto start_server {[&]() -> unique_ptr<NetworkServer> {
        for (int32_t attempt {0}; attempt != 64; ++attempt) {
            port = TestClientPort.fetch_add(1);
            BakerTests::OverrideSetting(server_settings.Network.ServerPort, port);

            try {
                return NetworkServer::StartAsioServer(&server_settings, [&](shared_ptr<NetworkServerConnection> conn) {
                    std::scoped_lock locker {accepted_locker};
                    accepted.emplace_back(std::move(conn));
                });
            }
            catch (const std::exception& ex) {
                startup_error = ex.what();
            }
        }

        throw std::runtime_error(startup_error.empty() ? "NetworkServer ASIO start failed" : startup_error.c_str());
    }};

    unique_ptr<NetworkServer> server {start_server()};

    // Declaration order would destroy these after the io_context their asio objects reference, so they are
    // released here while it is still alive
    auto shutdown_server {scope_exit([&]() noexcept {
        safe_call([&] {
            std::scoped_lock locker {accepted_locker};
            accepted.clear();
        });

        safe_call([&server] { server->Shutdown(); });
    })};

    BakerTests::OverrideSetting(client_settings.ClientNetwork.ServerHost, string {"127.0.0.1"});
    BakerTests::OverrideSetting(client_settings.Network.ServerPort, port);

    auto conn {NetworkClientConnection::CreateSocketsConnection(&client_settings)};

    // The connect is asynchronous and completes on writability, so the write-side status is what settles it
    bool connected {false};

    for (int32_t i {0}; i < 500 && !connected; i++) {
        (void)conn->CheckStatus(true);
        connected = conn->IsConnected();

        if (!connected) {
            std::this_thread::sleep_for(std::chrono::milliseconds {10});
        }
    }

    CHECK(connected);

    if (connected) {
        shared_ptr<NetworkServerConnection> server_conn {};

        for (int32_t i {0}; i < 500 && !server_conn; i++) {
            {
                std::scoped_lock locker {accepted_locker};

                if (!accepted.empty()) {
                    server_conn = accepted.front();
                }
            }

            if (!server_conn) {
                std::this_thread::sleep_for(std::chrono::milliseconds {10});
            }
        }

        REQUIRE(static_cast<bool>(server_conn));
        CHECK_FALSE(server_conn->GetHost().empty());

        vector<uint8_t> outgoing {9, 8, 7, 6};
        CHECK(conn->SendData(outgoing) == outgoing.size());
        CHECK(conn->GetBytesSend() >= outgoing.size());

        // The accepted connection reports the payload through its async receive callback, and the same
        // callback set carries the downstream payload back; the callbacks can only be installed once
        std::atomic_size_t server_received {};
        vector<uint8_t> downstream {1, 1, 2, 3, 5, 8};
        std::atomic_bool downstream_sent {};
        server_conn->SetAsyncCallbacks(
            [&downstream, &downstream_sent]() -> vector<uint8_t> {
                if (downstream_sent.exchange(true)) {
                    return {};
                }

                return downstream;
            },
            [&server_received](const_span<uint8_t> buf) { server_received.fetch_add(buf.size()); }, []() {});

        for (int32_t i {0}; i < 500 && server_received.load() == 0; i++) {
            server_conn->Dispatch();
            std::this_thread::sleep_for(std::chrono::milliseconds {10});
        }

        CHECK(server_received.load() > 0);

        // The downstream payload travels back on the same socket, so the client receive path runs for real
        size_t client_received {0};

        for (int32_t i {0}; i < 500 && client_received == 0; i++) {
            server_conn->Dispatch();

            if (conn->CheckStatus(false)) {
                client_received = conn->ReceiveData().size();
            }

            if (client_received == 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds {10});
            }
        }

        CHECK(client_received > 0);
        CHECK(conn->GetBytesReceived() > 0);

        server_conn->Disconnect();
    }

    conn->Disconnect();
    CHECK_FALSE(conn->IsConnected());
}

TEST_CASE("NetworkServerUdpRequiresAValidCookieBeforeAdmission")
{
    REQUIRE(net_sockets::startup());

    auto server_settings {MakeClientNetworkSettings()};
    std::atomic<size_t> accepted_connections {0};
    uint16_t port {0};
    string startup_error {};
    auto start_server {[&]() -> unique_ptr<NetworkServer> {
        for (int32_t attempt {0}; attempt != 64; ++attempt) {
            port = TestClientPort.fetch_add(1);
            BakerTests::OverrideSetting(server_settings.Network.ServerPort, port);

            try {
                return NetworkServer::StartUdpSocketsServer(&server_settings, [&](shared_ptr<NetworkServerConnection>) { accepted_connections++; });
            }
            catch (const std::exception& ex) {
                startup_error = ex.what();
            }
        }

        throw std::runtime_error(startup_error.empty() ? "NetworkServer UDP start failed" : startup_error.c_str());
    }};

    unique_ptr<NetworkServer> server {start_server()};
    auto shutdown_server {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};

    udp_socket client_socket {};
    REQUIRE(client_socket.bind("127.0.0.1", 0, false));

    array<uint8_t, 256> packet_buffer {};
    auto receive_packet {[&](UdpPacketInfo& packet) {
        if (!client_socket.can_read(std::chrono::seconds {2})) {
            return false;
        }

        string host {};
        uint16_t source_port {0};
        int32_t received {client_socket.receive_from(packet_buffer, host, source_port)};

        return received > 0 && TryParseUdpPacket(make_const_span(packet_buffer.data(), numeric_cast<size_t>(received)), packet);
    }};

    constexpr uint32_t client_salt {0xDEADBEEFU};
    auto initial_connect {MakeUdpConnectPacket(client_salt)};
    REQUIRE(client_socket.send_to("127.0.0.1", port, initial_connect) == numeric_cast<int32_t>(initial_connect.size()));

    UdpPacketInfo challenge {};
    REQUIRE(receive_packet(challenge));
    REQUIRE(challenge.Type == UdpPacketType::Challenge);
    CHECK(challenge.Value == client_salt);
    CHECK(accepted_connections.load() == 0);

    vector<uint8_t> valid_cookie {challenge.Payload.begin(), challenge.Payload.end()};
    vector<uint8_t> forged_cookie {valid_cookie};
    forged_cookie.front() ^= uint8_t {0x01};
    auto forged_connect {MakeUdpConnectPacket(client_salt, forged_cookie)};
    REQUIRE(client_socket.send_to("127.0.0.1", port, forged_connect) == numeric_cast<int32_t>(forged_connect.size()));

    UdpPacketInfo renewed_challenge {};
    REQUIRE(receive_packet(renewed_challenge));
    REQUIRE(renewed_challenge.Type == UdpPacketType::Challenge);
    CHECK(accepted_connections.load() == 0);

    // The parsed payload views the shared receive buffer, which the next receive overwrites
    vector<uint8_t> renewed_cookie {renewed_challenge.Payload.begin(), renewed_challenge.Payload.end()};

    // A cookie is bound to the endpoint it was issued to, so another source cannot replay it
    udp_socket other_socket {};
    REQUIRE(other_socket.bind("127.0.0.1", 0, false));
    auto replayed_connect {MakeUdpConnectPacket(client_salt, valid_cookie)};
    REQUIRE(other_socket.send_to("127.0.0.1", port, replayed_connect) == numeric_cast<int32_t>(replayed_connect.size()));
    REQUIRE(other_socket.can_read(std::chrono::seconds {2}));

    string replay_host {};
    uint16_t replay_port {0};
    int32_t replay_received {other_socket.receive_from(packet_buffer, replay_host, replay_port)};
    REQUIRE(replay_received > 0);

    UdpPacketInfo replay_reply {};
    REQUIRE(TryParseUdpPacket(make_const_span(packet_buffer.data(), numeric_cast<size_t>(replay_received)), replay_reply));
    CHECK(replay_reply.Type == UdpPacketType::Challenge);
    CHECK(accepted_connections.load() == 0);

    auto validated_connect {MakeUdpConnectPacket(client_salt, renewed_cookie)};
    REQUIRE(client_socket.send_to("127.0.0.1", port, validated_connect) == numeric_cast<int32_t>(validated_connect.size()));

    UdpPacketInfo accept {};
    REQUIRE(receive_packet(accept));
    CHECK(accept.Type == UdpPacketType::Accept);
    CHECK(accept.Value == client_salt);
    CHECK(accept.SessionId != 0U);
    CHECK(accepted_connections.load() == 1);
}

// The thread works with the sessions of the server, so a server that nobody has shut down waits for it all the same
TEST_CASE("NetworkServerUdpThatNobodyShutsDownWaitsForItsThread")
{
    REQUIRE(net_sockets::startup());

    auto server_settings {MakeClientNetworkSettings()};
    std::promise<void> entered_promise {};
    auto entered {entered_promise.get_future()};
    std::atomic_bool left {};
    uint16_t port {0};
    string startup_error {};
    unique_nptr<NetworkServer> server {};

    // The server goes while its thread is still in here
    auto accept {[&](shared_ptr<NetworkServerConnection>) {
        entered_promise.set_value();
        std::this_thread::sleep_for(std::chrono::milliseconds {200});
        left = true;
    }};

    for (int32_t attempt {0}; attempt != 64 && !server; ++attempt) {
        port = TestClientPort.fetch_add(1);
        BakerTests::OverrideSetting(server_settings.Network.ServerPort, port);

        try {
            server = NetworkServer::StartUdpSocketsServer(&server_settings, accept);
        }
        catch (const std::exception& ex) {
            startup_error = ex.what();
        }
    }

    CAPTURE(startup_error);
    REQUIRE(server);

    udp_socket client_socket {};
    REQUIRE(client_socket.bind("127.0.0.1", 0, false));

    constexpr uint32_t client_salt {0xDEADBEEFU};
    auto initial_connect {MakeUdpConnectPacket(client_salt)};
    REQUIRE(client_socket.send_to("127.0.0.1", port, initial_connect) == numeric_cast<int32_t>(initial_connect.size()));
    REQUIRE(client_socket.can_read(std::chrono::seconds {2}));

    array<uint8_t, 256> packet_buffer {};
    string host {};
    uint16_t source_port {0};
    int32_t received {client_socket.receive_from(packet_buffer, host, source_port)};
    REQUIRE(received > 0);

    UdpPacketInfo challenge {};
    REQUIRE(TryParseUdpPacket(make_const_span(packet_buffer.data(), numeric_cast<size_t>(received)), challenge));
    REQUIRE(challenge.Type == UdpPacketType::Challenge);

    auto validated_connect {MakeUdpConnectPacket(client_salt, challenge.Payload)};
    REQUIRE(client_socket.send_to("127.0.0.1", port, validated_connect) == numeric_cast<int32_t>(validated_connect.size()));
    REQUIRE(entered.wait_for(std::chrono::seconds {5}) == std::future_status::ready);

    server.reset();
    CHECK(left);
}

TEST_CASE("NetworkClientUdpSocketsTalksToARealServer")
{
    REQUIRE(net_sockets::startup());

    auto server_settings {MakeClientNetworkSettings()};
    auto client_settings {MakeClientNetworkSettings()};

    std::mutex accepted_locker {};
    vector<shared_ptr<NetworkServerConnection>> accepted {};

    uint16_t port {0};
    string startup_error {};
    auto start_server {[&]() -> unique_ptr<NetworkServer> {
        for (int32_t attempt {0}; attempt != 64; ++attempt) {
            port = TestClientPort.fetch_add(1);
            BakerTests::OverrideSetting(server_settings.Network.ServerPort, port);

            try {
                return NetworkServer::StartUdpSocketsServer(&server_settings, [&](shared_ptr<NetworkServerConnection> conn) {
                    std::scoped_lock locker {accepted_locker};
                    accepted.emplace_back(std::move(conn));
                });
            }
            catch (const std::exception& ex) {
                startup_error = ex.what();
            }
        }

        throw std::runtime_error(startup_error.empty() ? "NetworkServer UDP start failed" : startup_error.c_str());
    }};

    unique_ptr<NetworkServer> server {start_server()};

    // Declaration order would destroy these after the io_context their asio objects reference, so they are
    // released here while it is still alive
    auto shutdown_server {scope_exit([&]() noexcept {
        safe_call([&] {
            std::scoped_lock locker {accepted_locker};
            accepted.clear();
        });

        safe_call([&server] { server->Shutdown(); });
    })};

    BakerTests::OverrideSetting(client_settings.ClientNetwork.ServerHost, string {"127.0.0.1"});
    BakerTests::OverrideSetting(client_settings.Network.ServerPort, port);

    auto conn {NetworkClientConnection::CreateUdpSocketsConnection(&client_settings)};

    // The UDP transport performs its own handshake, so it needs pumping on both sides before it settles
    bool connected {false};

    for (int32_t i {0}; i < 800 && !connected; i++) {
        (void)conn->CheckStatus(false);
        connected = conn->IsConnected();

        if (!connected) {
            std::this_thread::sleep_for(std::chrono::milliseconds {10});
        }
    }

    REQUIRE(connected);

    vector<uint8_t> outgoing {1, 2, 3, 4, 5};
    CHECK(conn->SendData(outgoing) == outgoing.size());

    conn->Disconnect();
    CHECK_FALSE(conn->IsConnected());
}

// The sender gets new data right after it has answered that there is none, and nobody dispatches the connection again
TEST_CASE("NetworkServerUdpSendsDataThatComesWhileTheSenderIsAsked")
{
    REQUIRE(net_sockets::startup());

    auto server_settings {MakeClientNetworkSettings()};
    auto client_settings {MakeClientNetworkSettings()};
    std::atomic_int asked_count {};
    uint16_t port {0};
    unique_nptr<NetworkServer> server {};

    for (int32_t attempt {0}; attempt != 64 && !server; ++attempt) {
        port = TestClientPort.fetch_add(1);
        BakerTests::OverrideSetting(server_settings.Network.ServerPort, port);

        try {
            server = NetworkServer::StartUdpSocketsServer(&server_settings, [&asked_count](shared_ptr<NetworkServerConnection> conn) {
                ptr<NetworkServerConnection> connection {conn.get()};

                conn->SetAsyncCallbacks(
                    [&asked_count, connection]() mutable -> vector<uint8_t> {
                        switch (asked_count.fetch_add(1)) {
                        case 0:
                            connection->Dispatch();
                            return {};
                        case 1:
                            return {1, 2, 3};
                        default:
                            return {};
                        }
                    },
                    [](const_span<uint8_t>) {}, []() {});
            });
        }
        catch (const NetworkServerException& ex) {
            UNSCOPED_INFO(ex.what());
        }
    }

    REQUIRE(server);

    auto shutdown_server {scope_exit([&server]() noexcept { safe_call([&server] { server->Shutdown(); }); })};

    BakerTests::OverrideSetting(client_settings.ClientNetwork.ServerHost, string {"127.0.0.1"});
    BakerTests::OverrideSetting(client_settings.Network.ServerPort, port);

    auto conn {NetworkClientConnection::CreateUdpSocketsConnection(&client_settings)};
    vector<uint8_t> received {};

    for (int32_t i {0}; i < 800 && received.empty(); i++) {
        if (conn->CheckStatus(false)) {
            const_span<uint8_t> data {conn->ReceiveData()};
            received.assign(data.begin(), data.end());
        }
        else {
            std::this_thread::sleep_for(std::chrono::milliseconds {10});
        }
    }

    CHECK(received == vector<uint8_t>({1, 2, 3}));

    conn->Disconnect();
}

FO_END_NAMESPACE
