// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "NetBuffer.h"
#include "Settings.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(NetworkServerException);

#if FO_HAVE_ASIO
auto GetAsioErrorText(const std::error_code& error) noexcept -> string;
#endif

class NetworkServerConnection : public enable_shared_from_this<NetworkServerConnection>
{
public:
    using AsyncSendCallback = function<vector<uint8_t>()>;
    using AsyncReceiveCallback = function<void(const_span<uint8_t>)>;
    using DisconnectCallback = function<void()>;

    NetworkServerConnection(const NetworkServerConnection&) = delete;
    NetworkServerConnection(NetworkServerConnection&&) noexcept = delete;
    auto operator=(const NetworkServerConnection&) = delete;
    auto operator=(NetworkServerConnection&&) noexcept = delete;
    virtual ~NetworkServerConnection() = default;

    [[nodiscard]] virtual auto GetHost() const noexcept -> string_view { return _host; }
    [[nodiscard]] virtual auto GetPort() const noexcept -> uint16_t { return _port; }
    [[nodiscard]] auto GetServerPort() const noexcept -> uint16_t { return _serverPort; }
    [[nodiscard]] virtual auto NeedsPingWatchdog() const noexcept -> bool { return true; }
    [[nodiscard]] auto GetConnectionTime() const noexcept -> nanotime { return _connectionTime; }
    [[nodiscard]] auto IsDisconnected() const noexcept -> bool { return _isDisconnected; }

    void SetAsyncCallbacks(AsyncSendCallback send, AsyncReceiveCallback receive, DisconnectCallback disconnect);
    void Dispatch();
    // Requests transport closure without quiescing callbacks; owners still call Disconnect/DropAsyncCallbacks before destruction
    void RequestDisconnect();
    void Disconnect();
    void DropAsyncCallbacks();

protected:
    explicit NetworkServerConnection(ptr<ServerNetworkSettings> settings);
    NetworkServerConnection(ptr<ServerNetworkSettings> settings, uint16_t server_port);

    virtual void DispatchImpl() = 0;
    virtual void DisconnectImpl() = 0;

    auto SendCallback() -> vector<uint8_t>;
    void ReceiveCallback(const_span<uint8_t> buf);

    ptr<ServerNetworkSettings> _settings;
    string _host {};
    uint16_t _port {};

private:
    uint16_t _serverPort;
    nanotime _connectionTime {nanotime::now()};
    mutex _sendLocker {};
    AsyncSendCallback _sendCallback FO_TSA_GUARDED_BY(_sendLocker) {};
    mutex _receiveLocker {};
    AsyncReceiveCallback _receiveCallback FO_TSA_GUARDED_BY(_receiveLocker) {};
    vector<uint8_t> _initReceiveBuf FO_TSA_GUARDED_BY(_receiveLocker) {};
    DisconnectCallback _disconnectCallback FO_TSA_GUARDED_BY(_receiveLocker) {};
    std::atomic_bool _isDisconnected {};
    std::atomic_bool _transportCloseComplete {};
    std::atomic<std::thread::id> _transportCloseThread {};
};

class NetworkServer
{
public:
    using NewConnectionCallback = function<void(shared_ptr<NetworkServerConnection>)>;

    enum class Endpoint : uint8_t
    {
        Primary,
        Additional,
    };

    class UdpSessionBudget final
    {
    public:
        auto TryAcquire(string_view host, int32_t max_connections) -> bool;
        void Release(string_view host) noexcept;

    private:
        mutex _locker {};
        size_t _sessions FO_TSA_GUARDED_BY(_locker) {};
        unordered_map<string, size_t> _byHost FO_TSA_GUARDED_BY(_locker) {};
    };

    enum class DummyConnectionState : uint8_t
    {
        Connected,
        Disconnected,
    };

    NetworkServer();
    NetworkServer(const NetworkServer&) = delete;
    NetworkServer(NetworkServer&&) noexcept = delete;
    auto operator=(const NetworkServer&) = delete;
    auto operator=(NetworkServer&&) noexcept = delete;
    virtual ~NetworkServer() = default;

    void Shutdown();

    static void ValidateAdditionalPorts(ptr<ServerNetworkSettings> settings);
    static auto StartInterthreadServer(ptr<ServerNetworkSettings> settings, NewConnectionCallback callback) -> unique_ptr<NetworkServer>;
    static auto StartUdpSocketsServer(ptr<ServerNetworkSettings> settings, NewConnectionCallback callback, Endpoint endpoint = Endpoint::Primary, shared_ptr<UdpSessionBudget> budget = {}) -> unique_ptr<NetworkServer>;
#if FO_HAVE_ASIO
    static auto StartAsioServer(ptr<ServerNetworkSettings> settings, NewConnectionCallback callback, Endpoint endpoint = Endpoint::Primary) -> unique_ptr<NetworkServer>;
#endif
#if FO_HAVE_WEB_SOCKETS
    static auto StartWebSocketsServer(ptr<ServerNetworkSettings> settings, NewConnectionCallback callback, Endpoint endpoint = Endpoint::Primary) -> unique_ptr<NetworkServer>;
#endif

    static auto CreateDummyConnection(ptr<ServerNetworkSettings> settings, DummyConnectionState state = DummyConnectionState::Disconnected) -> shared_ptr<NetworkServerConnection>;

protected:
    class ConnectionRegistry final
    {
    public:
        auto BeginShutdown() -> optional<vector<shared_ptr<NetworkServerConnection>>>;
        auto TrackConnection(shared_ptr<NetworkServerConnection> connection) -> bool;

    private:
        mutex _connectionsLocker {};
        vector<weak_ptr<NetworkServerConnection>> _connections FO_TSA_GUARDED_BY(_connectionsLocker) {};
        bool _shutdownStarted FO_TSA_GUARDED_BY(_connectionsLocker) {};
    };

    static auto ResolveServerPort(ptr<ServerNetworkSettings> settings, Endpoint endpoint) -> uint16_t;
    auto GetConnectionRegistry() const noexcept -> shared_ptr<ConnectionRegistry>;
    auto TrackConnection(shared_ptr<NetworkServerConnection> connection) -> bool;
    virtual void ShutdownImpl() = 0;

private:
    shared_ptr<ConnectionRegistry> _connectionRegistry {};
};

FO_END_NAMESPACE
