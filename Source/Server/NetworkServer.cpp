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

NetworkServerConnection::NetworkServerConnection(ptr<ServerNetworkSettings> settings, NetworkPeerAddress peer) :
    _settings {settings},
    _host {std::move(peer.Host)},
    _port {peer.Port}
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
        FO_LTA_NO_SCRIPTS DisconnectCallback disconnect_callback {std::move(_disconnectCallback)};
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

auto NetworkServerConnection::StartOutput() noexcept -> bool
{
    return _outputState.exchange(OutputState::Requested) == OutputState::Idle;
}

auto NetworkServerConnection::TakeOutput() -> vector<uint8_t>
{
    auto stop_guard {scope_fail([this]() noexcept { StopOutput(); })};

    while (true) {
        _outputState = OutputState::Busy;
        vector<uint8_t> batch {SendCallback()};

        if (!batch.empty()) {
            return batch;
        }

        OutputState expected {OutputState::Busy};

        if (_outputState.compare_exchange_strong(expected, OutputState::Idle)) {
            return {};
        }
    }
}

void NetworkServerConnection::StopOutput() noexcept
{
    _outputState = OutputState::Idle;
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

void NetworkServerConnection::RegisterDelivery(nanotime time) noexcept
{
    _lastDeliveryTime = time;
}

class DummyNetConnection : public NetworkServerConnection
{
public:
    explicit DummyNetConnection(ptr<ServerNetworkSettings> settings, NetworkServer::DummyConnectionState state) :
        NetworkServerConnection(settings, {.Host = "Dummy"})
    {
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
