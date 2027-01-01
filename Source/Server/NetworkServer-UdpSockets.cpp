// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "NetworkServer.h"

#include "NetSockets.h"
#include "NetworkUdp.h"

FO_BEGIN_NAMESPACE

static constexpr int32_t MAX_UDP_PACKETS_PER_TICK {256};
static constexpr size_t MAX_UDP_SESSIONS {4096};
static constexpr size_t MAX_UDP_SESSIONS_PER_HOST {256};
static constexpr int64_t UDP_CONNECT_COOKIE_BUCKET_SECONDS {10};

class NetworkServer_UdpSockets;

class NetworkServerConnection_UdpSockets final : public NetworkServerConnection
{
public:
    explicit NetworkServerConnection_UdpSockets(ptr<ServerNetworkSettings> settings, string host, uint16_t port, uint32_t session_id);
    NetworkServerConnection_UdpSockets(const NetworkServerConnection_UdpSockets&) = delete;
    NetworkServerConnection_UdpSockets(NetworkServerConnection_UdpSockets&&) noexcept = delete;
    auto operator=(const NetworkServerConnection_UdpSockets&) = delete;
    auto operator=(NetworkServerConnection_UdpSockets&&) noexcept = delete;
    ~NetworkServerConnection_UdpSockets() override = default;

    [[nodiscard]] auto GetSessionId() const noexcept -> uint32_t;
    [[nodiscard]] auto HasPendingDisconnect() const noexcept -> bool;

    void HandlePacket(const UdpPacketInfo& packet, nanotime now);
    void TickSend(udp_socket& socket, nanotime now);

protected:
    void DispatchImpl() override;
    void DisconnectImpl() override;

private:
    void SendPackets(udp_socket& socket, const vector<vector<uint8_t>>& packets);

    UdpOrderedChannel _channel;
    std::atomic_bool _disconnectRequested {};
    std::atomic_bool _sendRequested {true};
    vector<uint8_t> _pendingOutput {};
    size_t _pendingOutputPos {}; // Bytes before it are already in the channel
    vector<uint8_t> _readyData {};
};

class NetworkServer_UdpSockets final : public NetworkServer
{
public:
    explicit NetworkServer_UdpSockets(ptr<ServerNetworkSettings> settings, NewConnectionCallback callback);
    NetworkServer_UdpSockets(const NetworkServer_UdpSockets&) = delete;
    NetworkServer_UdpSockets(NetworkServer_UdpSockets&&) noexcept = delete;
    auto operator=(const NetworkServer_UdpSockets&) = delete;
    auto operator=(NetworkServer_UdpSockets&&) noexcept = delete;
    ~NetworkServer_UdpSockets() override;

    void ShutdownImpl() override;

private:
    uint32_t GenerateSessionId() FO_TSA_REQUIRES(_connectionsLocker);
    auto MakeEndpointKey(string_view host, uint16_t port) const -> string;
    auto MakeConnectCookie(string_view host, uint16_t port, uint32_t client_salt, int64_t time_bucket) const -> array<uint8_t, UDP_CONNECT_COOKIE_SIZE>;
    auto IsConnectCookieValid(string_view host, uint16_t port, uint32_t client_salt, const_span<uint8_t> cookie, nanotime now) const -> bool;
    bool CanCreateSession(string_view host) FO_TSA_REQUIRES(_connectionsLocker);
    void Run();
    void ProcessIncomingPackets();
    void HandleConnectPacket(string host, uint16_t port, const UdpPacketInfo& packet);
    void TickConnections(nanotime now);

    ptr<ServerNetworkSettings> _settings;
    NewConnectionCallback _connectionCallback {};
    udp_socket _socket {};
    std::atomic_bool _stopped {};
    thread _runThread {};
    mutex _connectionsLocker {};
    random_generator _randomGenerator FO_TSA_GUARDED_BY(_connectionsLocker) {};
    crypto::key_bytes _cookieSecret {};
    unordered_map<uint32_t, shared_ptr<NetworkServerConnection_UdpSockets>> _sessions FO_TSA_GUARDED_BY(_connectionsLocker) {};
    unordered_map<string, uint32_t> _endpointToSession FO_TSA_GUARDED_BY(_connectionsLocker) {};
    vector<uint8_t> _packetBuf {};
};

auto NetworkServer::StartUdpSocketsServer(ptr<ServerNetworkSettings> settings, NewConnectionCallback callback) -> unique_ptr<NetworkServer>
{
    FO_TRACE_ZONE(Network);

    logging::write("Listen UDP connections on port {}", settings->Network.ServerPort + settings->Network.UdpPortOffset);

    if (settings->ServerNetwork.RejectUdpConnections) {
        logging::write(logging::type::warning, "UDP connect packets are rejected, clients will fall back to TCP after timeout");
    }

    return safe_alloc::make_unique<NetworkServer_UdpSockets>(settings, std::move(callback));
}

static auto MakeUdpTransportOptions(const ServerNetworkSettings& settings) -> UdpTransportOptions
{
    UdpTransportOptions options {};
    options.MaxPayload = numeric_cast<size_t>(std::max(settings.Network.UdpPacketSize, 256));
    options.MaxPendingBytes = std::max(numeric_cast<size_t>(std::max(settings.Network.UdpWindowSize, 0)), options.MaxPayload);
    options.ResendMargin = std::chrono::milliseconds {settings.Network.UdpResendMargin};
    options.MaxResendTimeout = std::chrono::milliseconds {settings.Network.UdpMaxResendTimeout};
    options.ConnectRetry = std::chrono::milliseconds {std::max(settings.Network.UdpConnectRetry, 1)};
    options.Redundancy = numeric_cast<uint32_t>(std::max(settings.Network.UdpRedundancy, 0));
    options.MaxReorderAhead = numeric_cast<uint32_t>(std::max(settings.ServerNetwork.MaxUdpReorderAhead, 0));
    return options;
}

NetworkServerConnection_UdpSockets::NetworkServerConnection_UdpSockets(ptr<ServerNetworkSettings> settings, string host, uint16_t port, uint32_t session_id) :
    NetworkServerConnection(settings, {.Host = std::move(host), .Port = port}),
    _channel(MakeUdpTransportOptions(*settings))
{
    _channel.SetSessionId(session_id);
}

auto NetworkServerConnection_UdpSockets::GetSessionId() const noexcept -> uint32_t
{
    return _channel.GetSessionId();
}

auto NetworkServerConnection_UdpSockets::HasPendingDisconnect() const noexcept -> bool
{
    return _disconnectRequested;
}

void NetworkServerConnection_UdpSockets::HandlePacket(const UdpPacketInfo& packet, nanotime now)
{
    if (packet.Type == UdpPacketType::Disconnect) {
        Disconnect();
        return;
    }

    size_t unconfirmed_bytes {_channel.GetPendingBytes()};
    _channel.HandleIncomingPayload(packet, now);

    if (_channel.GetPendingBytes() < unconfirmed_bytes) {
        RegisterDelivery(now);
    }

    if (_channel.HasReadyData()) {
        _channel.ExtractReadyData(_readyData);

        if (!_readyData.empty()) {
            ReceiveCallback(_readyData);
        }
    }
}

void NetworkServerConnection_UdpSockets::TickSend(udp_socket& socket, nanotime now)
{
    vector<vector<uint8_t>> packets {};

    if (_disconnectRequested) {
        if (socket.can_write()) {
            auto packet {_channel.MakeDisconnectPacket()};
            (void)socket.send_to(_host, _port, packet);
            _disconnectRequested = false;
        }

        return;
    }

    // The request ends before the data is taken, so a dispatch that comes meanwhile brings the next tick back here
    if (_sendRequested.exchange(false)) {
        auto retry_guard {scope_fail([this]() noexcept { _sendRequested = true; })};
        auto buf {SendCallback()};

        if (!buf.empty()) {
            _pendingOutput.erase(_pendingOutput.begin(), _pendingOutput.begin() + numeric_cast<ptrdiff_t>(_pendingOutputPos));
            _pendingOutputPos = 0;
            _pendingOutput.insert(_pendingOutput.end(), buf.begin(), buf.end());
        }
    }

    if (!_pendingOutput.empty() || _channel.NeedSend(now)) {
        _pendingOutputPos += _channel.PrepareOutput(make_const_span(_pendingOutput).subspan(_pendingOutputPos), packets, now);

        // The window lets a large update portion out in small parts, and moving its rest every time would cost more than sending
        if (_pendingOutputPos == _pendingOutput.size()) {
            _pendingOutput.clear();
            _pendingOutputPos = 0;
        }
    }

    SendPackets(socket, packets);
}

void NetworkServerConnection_UdpSockets::DispatchImpl()
{
    _sendRequested = true;
}

void NetworkServerConnection_UdpSockets::DisconnectImpl()
{
    _disconnectRequested = true;
    _sendRequested = false;
}

void NetworkServerConnection_UdpSockets::SendPackets(udp_socket& socket, const vector<vector<uint8_t>>& packets)
{
    for (const auto& packet : packets) {
        if (packet.empty()) {
            continue;
        }

        if (!socket.can_write()) {
            break;
        }

        (void)socket.send_to(_host, _port, packet);
    }
}

NetworkServer_UdpSockets::NetworkServer_UdpSockets(ptr<ServerNetworkSettings> settings, NewConnectionCallback callback) :
    _settings {settings},
    _connectionCallback {std::move(callback)},
    _cookieSecret {crypto::generate_secret_key()}
{
    // Invalid resend bounds fail the server start rather than every later connection
    ValidateUdpTransportOptions(MakeUdpTransportOptions(*_settings));

    if (!net_sockets::startup()) {
        throw NetworkServerException("Socket startup failed for UDP transport");
    }
    if (!_socket.bind("0.0.0.0", numeric_cast<uint16_t>(_settings->Network.ServerPort + _settings->Network.UdpPortOffset))) {
        throw NetworkServerException("Can't bind UDP server socket");
    }

    // One socket carries the packets of every session, so a default buffer drops them between two passes
    if (!_socket.set_buffer_size(MakeUdpTransportOptions(*_settings).MaxPendingBytes * 2)) {
        logging::write(logging::type::warning, "Can't enlarge UDP server socket buffers");
    }

    auto packet_capacity {numeric_cast<size_t>(std::max(_settings->Network.UdpPacketSize, 0)) * 2};
    auto net_capacity {numeric_cast<size_t>(std::max(_settings->Network.NetBufferSize, 0))};
    _packetBuf.resize(std::max(packet_capacity, net_capacity));
    _runThread = run_thread("Network-Udp", [this] { Run(); });
}

NetworkServer_UdpSockets::~NetworkServer_UdpSockets()
{
    // The thread works with the fields of the server, so a server that nobody has shut down stops it here
    safe_call([this] {
        if (_runThread.joinable()) {
            _stopped = true;
            _runThread.join();
        }
    });

    crypto::wipe(_cookieSecret);
}

void NetworkServer_UdpSockets::ShutdownImpl()
{
    FO_TRACE_ZONE(Network);

    _stopped = true;

    // Run() polls _stopped on the send-update tick, so it leaves without its socket being closed under it.
    // Joining first keeps close() from racing the can_read() the loop still performs on that handle
    if (_runThread.joinable()) {
        _runThread.join();
    }

    _socket.close();
}

uint32_t NetworkServer_UdpSockets::GenerateSessionId()
{
    return (numeric_cast<uint32_t>(_randomGenerator.next_between(1, 255)) << 24) | //
        (numeric_cast<uint32_t>(_randomGenerator.next_between(1, 255)) << 16) | //
        (numeric_cast<uint32_t>(_randomGenerator.next_between(1, 255)) << 8) | //
        (numeric_cast<uint32_t>(_randomGenerator.next_between(1, 255)) << 0);
}

auto NetworkServer_UdpSockets::MakeEndpointKey(string_view host, uint16_t port) const -> string
{
    return strex("{}:{}", host, port);
}

auto NetworkServer_UdpSockets::MakeConnectCookie(string_view host, uint16_t port, uint32_t client_salt, int64_t time_bucket) const -> array<uint8_t, UDP_CONNECT_COOKIE_SIZE>
{
    constexpr string_view cookie_context {"FOnline UDP connect cookie"};
    uint32_t host_size {numeric_cast<uint32_t>(host.size())};
    const_span<uint8_t> context_bytes {reinterpret_cast<const uint8_t*>(cookie_context.data()), cookie_context.size()};
    const_span<uint8_t> host_size_bytes {reinterpret_cast<const uint8_t*>(&host_size), sizeof(host_size)};
    const_span<uint8_t> host_bytes {reinterpret_cast<const uint8_t*>(host.data()), host.size()};
    const_span<uint8_t> port_bytes {reinterpret_cast<const uint8_t*>(&port), sizeof(port)};
    const_span<uint8_t> salt_bytes {reinterpret_cast<const uint8_t*>(&client_salt), sizeof(client_salt)};
    const_span<uint8_t> bucket_bytes {reinterpret_cast<const uint8_t*>(&time_bucket), sizeof(time_bucket)};
    crypto::hash_bytes digest {crypto::hmac(_cookieSecret, {context_bytes, host_size_bytes, host_bytes, port_bytes, salt_bytes, bucket_bytes})};
    array<uint8_t, UDP_CONNECT_COOKIE_SIZE> cookie {};
    std::copy_n(digest.begin(), cookie.size(), cookie.begin());
    return cookie;
}

auto NetworkServer_UdpSockets::IsConnectCookieValid(string_view host, uint16_t port, uint32_t client_salt, const_span<uint8_t> cookie, nanotime now) const -> bool
{
    if (cookie.size() != UDP_CONNECT_COOKIE_SIZE) {
        return false;
    }

    crypto::key_bytes supplied_cookie {};
    std::copy(cookie.begin(), cookie.end(), supplied_cookie.begin());
    int64_t current_bucket {now.seconds() / UDP_CONNECT_COOKIE_BUCKET_SECONDS};

    for (int64_t age {0}; age != 2; ++age) {
        int64_t time_bucket {current_bucket - age};

        if (time_bucket < 0) {
            continue;
        }

        auto cookie_value {MakeConnectCookie(host, port, client_salt, time_bucket)};
        crypto::key_bytes expected_cookie {};
        std::copy(cookie_value.begin(), cookie_value.end(), expected_cookie.begin());

        if (crypto::is_equal(expected_cookie, supplied_cookie)) {
            return true;
        }
    }

    return false;
}

auto NetworkServer_UdpSockets::CanCreateSession(string_view host) -> bool
{
    size_t max_sessions {MAX_UDP_SESSIONS};

    if (_settings->ServerNetwork.MaxConnections > 0) {
        max_sessions = std::min(max_sessions, numeric_cast<size_t>(_settings->ServerNetwork.MaxConnections));
    }

    if (_sessions.size() >= max_sessions) {
        return false;
    }

    size_t host_sessions {};

    for (const auto& [_, connection] : _sessions) {
        if (connection->GetHost() == host) {
            host_sessions++;

            if (host_sessions >= MAX_UDP_SESSIONS_PER_HOST) {
                return false;
            }
        }
    }

    return true;
}

void NetworkServer_UdpSockets::Run()
{
    auto tick {std::chrono::milliseconds {std::max(_settings->Network.UdpSendUpdateInterval, 1)}};

    while (!_stopped) {
        try {
            if (_socket.can_read(tick)) {
                ProcessIncomingPackets();
            }

            TickConnections(nanotime::now());
        }
        catch (const std::exception& ex) {
            exceptions::report_and_continue(ex);
        }
    }
}

void NetworkServer_UdpSockets::ProcessIncomingPackets()
{
    FO_TRACE_ZONE(Network);

    for (int32_t processed_packets {0}; processed_packets != MAX_UDP_PACKETS_PER_TICK && _socket.can_read(); ++processed_packets) {
        string host {};
        uint16_t port {0};
        auto packet_buf {make_span(_packetBuf)};
        int32_t received {_socket.receive_from(packet_buf, host, port)};

        if (received <= 0) {
            break;
        }

        UdpPacketInfo packet {};
        FO_STRONG_ASSERT(numeric_cast<size_t>(received) <= _packetBuf.size(), "Received byte count exceeds the packet buffer size");
        auto received_packet {make_const_span(_packetBuf.data(), numeric_cast<size_t>(received))};

        if (!TryParseUdpPacket(received_packet, packet)) {
            continue;
        }

        if (packet.Type == UdpPacketType::Connect) {
            if (_settings->ServerNetwork.RejectUdpConnections) {
                logging::write("Reject UDP connect packet from {}:{}", host, port);
                continue;
            }

            HandleConnectPacket(std::move(host), port, packet);
            continue;
        }

        shared_ptr<NetworkServerConnection_UdpSockets> connection {};

        {
            scoped_lock locker {_connectionsLocker};

            auto it {_sessions.find(packet.SessionId)};

            if (it != _sessions.end()) {
                connection = it->second;
            }
        }

        if (connection && connection->GetHost() == host && connection->GetPort() == port) {
            connection->HandlePacket(packet, nanotime::now());
        }
    }
}

void NetworkServer_UdpSockets::HandleConnectPacket(string host, uint16_t port, const UdpPacketInfo& packet)
{
    FO_TRACE_ZONE(Network);

    nanotime now {nanotime::now()};

    if (!IsConnectCookieValid(host, port, packet.Value, packet.Payload, now)) {
        int64_t time_bucket {now.seconds() / UDP_CONNECT_COOKIE_BUCKET_SECONDS};
        auto cookie {MakeConnectCookie(host, port, packet.Value, time_bucket)};
        auto challenge_packet {MakeUdpChallengePacket(packet.Value, cookie)};
        (void)_socket.send_to(host, port, challenge_packet);
        return;
    }

    shared_ptr<NetworkServerConnection_UdpSockets> connection {};
    bool is_new_connection {false};
    string endpoint_key {MakeEndpointKey(host, port)};

    {
        scoped_lock locker {_connectionsLocker};

        auto endpoint_it {_endpointToSession.find(endpoint_key)};

        if (endpoint_it != _endpointToSession.end()) {
            auto session_it {_sessions.find(endpoint_it->second)};

            if (session_it != _sessions.end()) {
                connection = session_it->second;
            }
        }

        if (!connection) {
            if (!CanCreateSession(host)) {
                return;
            }

            uint32_t session_id {GenerateSessionId()};

            while (session_id == 0 || _sessions.count(session_id) != 0) {
                session_id = GenerateSessionId();
            }

            connection = safe_alloc::make_shared<NetworkServerConnection_UdpSockets>(_settings, host, port, session_id);
            is_new_connection = true;
        }
    }

    if (is_new_connection) {
        if (!TrackConnection(connection)) {
            return;
        }

        _connectionCallback(connection);

        if (connection->IsDisconnected()) {
            return;
        }

        {
            scoped_lock locker {_connectionsLocker};

            auto [session_it, session_inserted] {_sessions.emplace(connection->GetSessionId(), connection)};
            FO_STRONG_ASSERT(session_inserted, "UDP session id was reused before insertion", session_it->first);
            auto [endpoint_it, endpoint_inserted] {_endpointToSession.emplace(std::move(endpoint_key), connection->GetSessionId())};
            FO_STRONG_ASSERT(endpoint_inserted, "UDP endpoint was reused before insertion", endpoint_it->first);
        }
    }

    auto accept_packet {MakeUdpAcceptPacket(connection->GetSessionId(), packet.Value)};
    (void)_socket.send_to(connection->GetHost(), connection->GetPort(), accept_packet);
}

void NetworkServer_UdpSockets::TickConnections(nanotime now)
{
    FO_TRACE_ZONE(Network);

    vector<shared_ptr<NetworkServerConnection_UdpSockets>> connections {};

    {
        scoped_lock locker {_connectionsLocker};

        for (const auto& [_, connection] : _sessions) {
            connections.emplace_back(connection);
        }
    }

    for (auto& connection : connections) {
        if (!connection->IsDisconnected() || connection->HasPendingDisconnect()) {
            connection->TickSend(_socket, now);
        }
    }

    scoped_lock locker {_connectionsLocker};

    for (auto it {_sessions.begin()}; it != _sessions.end();) {
        if (!it->second->IsDisconnected() || it->second->HasPendingDisconnect()) {
            ++it;
            continue;
        }

        _endpointToSession.erase(MakeEndpointKey(it->second->GetHost(), it->second->GetPort()));
        it = _sessions.erase(it);
    }
}

FO_END_NAMESPACE
