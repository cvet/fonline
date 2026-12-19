// FOnline Engine
// SPDX-License-Identifier: MIT

#include "NetworkServer.h"

FO_BEGIN_NAMESPACE

NetworkServer::NetworkServer() :
    _connectionRegistry {safe_alloc::make_shared<ConnectionRegistry>()}
{
}

void NetworkServer::Shutdown()
{
    FO_TRACE_ZONE(Network);

    optional<vector<shared_ptr<NetworkServerConnection>>> connections {_connectionRegistry->BeginShutdown()};
    if (!connections) {
        return;
    }

    for (auto& connection : *connections) {
        safe_call([&connection] { connection->Disconnect(); });
    }

    ShutdownImpl();
}

void NetworkServer::ValidateAdditionalPorts(ptr<ServerNetworkSettings> settings)
{
    int32_t port {settings->ServerNetwork.AdditionalPort};
    int32_t ws {settings->ServerNetwork.AdditionalWebSocketPort};

    if (port == 0) {
        FO_VERIFY_AND_THROW(ws == 0, "AdditionalWebSocketPort requires AdditionalPort", ws);
        return;
    }

    int32_t primary {settings->Network.ServerPort};
    FO_VERIFY_AND_THROW(port > 0 && port <= 65535 && port != primary, "AdditionalPort must be a distinct valid server port", port, primary);
    FO_VERIFY_AND_THROW(ws >= 0 && ws <= 65535, "Invalid AdditionalWebSocketPort", ws);

    if (settings->ServerNetwork.EnableUdp) {
        int32_t offset {settings->Network.UdpPortOffset};
        FO_VERIFY_AND_THROW(offset > -port && offset <= 65535 - port, "Additional UDP port is out of range", port, offset);
    }

#if !FO_HAVE_ASIO
    FO_VERIFY_AND_THROW(settings->ServerNetwork.EnableUdp || ws != 0, "AdditionalPort has no enabled transport");
#endif
#if FO_HAVE_WEB_SOCKETS
    int32_t primary_ws {settings->Network.WebSocketPort};
    FO_VERIFY_AND_THROW(port != primary_ws, "AdditionalPort conflicts with WebSocketPort", port);
    FO_VERIFY_AND_THROW(ws == 0 || (ws != port && ws != primary && ws != primary_ws), "AdditionalWebSocketPort conflicts with another listener", ws);
#else
    FO_VERIFY_AND_THROW(ws == 0, "AdditionalWebSocketPort requires WebSocket support", ws);
#endif
}

auto NetworkServer::ResolveServerPort(ptr<ServerNetworkSettings> settings, Endpoint endpoint) -> uint16_t
{
    if (endpoint == Endpoint::Primary) {
        return numeric_cast<uint16_t>(settings->Network.ServerPort);
    }

    ValidateAdditionalPorts(settings);
    FO_VERIFY_AND_THROW(settings->ServerNetwork.AdditionalPort != 0, "AdditionalPort is disabled");
    return numeric_cast<uint16_t>(settings->ServerNetwork.AdditionalPort);
}

auto NetworkServer::GetConnectionRegistry() const noexcept -> shared_ptr<ConnectionRegistry>
{
    return _connectionRegistry;
}

auto NetworkServer::TrackConnection(shared_ptr<NetworkServerConnection> connection) -> bool
{
    return _connectionRegistry->TrackConnection(std::move(connection));
}

auto NetworkServer::ConnectionRegistry::BeginShutdown() -> optional<vector<shared_ptr<NetworkServerConnection>>>
{
    scoped_lock locker {_connectionsLocker};

    if (_shutdownStarted) {
        return {};
    }

    vector<shared_ptr<NetworkServerConnection>> connections {};
    connections.reserve(_connections.size());

    for (const auto& weak_connection : _connections) {
        if (auto connection {weak_connection.lock()}) {
            connections.emplace_back(std::move(connection));
        }
    }

    _shutdownStarted = true;
    _connections.clear();
    return connections;
}

auto NetworkServer::ConnectionRegistry::TrackConnection(shared_ptr<NetworkServerConnection> connection) -> bool
{
    FO_VERIFY_AND_THROW(connection, "Missing accepted network connection");

    {
        scoped_lock locker {_connectionsLocker};

        if (!_shutdownStarted) {
            std::erase_if(_connections, [](const auto& tracked_connection) { return !tracked_connection.lock(); });
            _connections.emplace_back(connection);
            return true;
        }
    }

    connection->Disconnect();
    return false;
}

NetworkServerConnection::NetworkServerConnection(ptr<ServerNetworkSettings> settings) :
    NetworkServerConnection {settings, numeric_cast<uint16_t>(settings->Network.ServerPort)}
{
}

NetworkServerConnection::NetworkServerConnection(ptr<ServerNetworkSettings> settings, uint16_t server_port) :
    _settings {settings},
    _serverPort {server_port}
{
}

void NetworkServerConnection::SetAsyncCallbacks(AsyncSendCallback send, AsyncReceiveCallback receive, DisconnectCallback disconnect)
{
    FO_VERIFY_AND_THROW(send, "Missing required send callback");
    FO_VERIFY_AND_THROW(receive, "Missing required receive callback");
    FO_VERIFY_AND_THROW(disconnect, "Missing required disconnect callback");

    if (_isDisconnected) {
        return;
    }

    {
        scoped_lock locker {_sendLocker};

        FO_VERIFY_AND_THROW(!_sendCallback, "Send callback is already set");
        _sendCallback = std::move(send);
    }

    {
        scoped_lock locker {_receiveLocker};

        FO_VERIFY_AND_THROW(!_disconnectCallback, "Disconnect callback is already set");

        _disconnectCallback = std::move(disconnect);
        _receiveCallback = std::move(receive);

        if (!_initReceiveBuf.empty()) {
            _receiveCallback(_initReceiveBuf);
            _initReceiveBuf.clear();
            _initReceiveBuf.shrink_to_fit();
        }
    }
}

void NetworkServerConnection::Dispatch()
{
    if (_isDisconnected) {
        return;
    }

    DispatchImpl();
}

void NetworkServerConnection::RequestDisconnect()
{
    FO_TRACE_ZONE(Network);

    bool expected {false};

    if (_isDisconnected.compare_exchange_strong(expected, true)) {
        _transportCloseThread.store(std::this_thread::get_id());

        auto complete {scope_exit([this]() noexcept {
            _transportCloseComplete.store(true);
            _transportCloseThread.store(std::thread::id {});
        })};

        DisconnectImpl();
    }
}

void NetworkServerConnection::Disconnect()
{
    FO_TRACE_ZONE(Network);

    // A transport may synchronously re-enter from DisconnectImpl while a callback is still running.
    // The outer close owns notification; destructors separately quiesce through DropAsyncCallbacks
    if (_transportCloseThread.load() == std::this_thread::get_id()) {
        return;
    }

    RequestDisconnect();

    {
        scoped_lock locker {_sendLocker};

        _sendCallback = {};
    }

    // Taken on every call, not only the first: the owning ServerConnection disconnects from its own
    // destructor, and waiting here is what lets a running callback finish before its owner is gone
    scoped_lock locker {_receiveLocker};

    _receiveCallback = {};

    // A previous transport-only request leaves notification for the next ordinary disconnect.
    // Nested closure must finish before its pending callback can be consumed
    if (_transportCloseComplete.load()) {
        DisconnectCallback disconnect_callback {std::move(_disconnectCallback)};
        _disconnectCallback = {};

        if (disconnect_callback) {
            disconnect_callback();
        }
    }
}

void NetworkServerConnection::DropAsyncCallbacks()
{
    {
        scoped_lock locker {_sendLocker};

        _sendCallback = {};
    }

    // Disconnect notifications run under this lock, so an in-flight report finishes before its owner goes
    scoped_lock locker {_receiveLocker};

    _receiveCallback = {};
    _disconnectCallback = {};
}

auto NetworkServerConnection::SendCallback() -> vector<uint8_t>
{
    // Held across the call, not just around the lookup: the sender may be destroyed by another thread,
    // and Disconnect() drops this callback under the same lock
    scoped_lock locker {_sendLocker};

    if (!_sendCallback) {
        return {};
    }

    return _sendCallback();
}

void NetworkServerConnection::ReceiveCallback(const_span<uint8_t> buf)
{
    scoped_lock locker {_receiveLocker};

    if (_receiveCallback) {
        _receiveCallback(buf);
    }
    else {
        _initReceiveBuf.insert(_initReceiveBuf.end(), buf.begin(), buf.end());
    }
}

class DummyNetConnection : public NetworkServerConnection
{
public:
    explicit DummyNetConnection(ptr<ServerNetworkSettings> settings, NetworkServer::DummyConnectionState state) :
        NetworkServerConnection(settings)
    {
        _host = "Dummy";

        if (state == NetworkServer::DummyConnectionState::Disconnected) {
            Disconnect();
        }
    }
    DummyNetConnection(const DummyNetConnection&) = delete;
    DummyNetConnection(DummyNetConnection&&) noexcept = delete;
    auto operator=(const DummyNetConnection&) = delete;
    auto operator=(DummyNetConnection&&) noexcept = delete;
    ~DummyNetConnection() override = default;

protected:
    void DispatchImpl() override { }

    void DisconnectImpl() override { }
};

auto NetworkServer::CreateDummyConnection(ptr<ServerNetworkSettings> settings, DummyConnectionState state) -> shared_ptr<NetworkServerConnection>
{
    return safe_alloc::make_shared<DummyNetConnection>(settings, state);
}

FO_END_NAMESPACE
