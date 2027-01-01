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

struct NetworkPeerAddress
{
    string Host {};
    uint16_t Port {};
};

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
    [[nodiscard]] virtual auto NeedsPingWatchdog() const noexcept -> bool { return true; }
    [[nodiscard]] auto GetConnectionTime() const noexcept -> nanotime { return _connectionTime; }
    [[nodiscard]] auto GetLastDeliveryTime() const noexcept -> nanotime { return _lastDeliveryTime; }
    [[nodiscard]] auto IsDisconnected() const noexcept -> bool { return _isDisconnected; }

    void SetAsyncCallbacks(FO_LTA_NO_SCRIPTS AsyncSendCallback send, FO_LTA_NO_SCRIPTS AsyncReceiveCallback receive, FO_LTA_NO_SCRIPTS DisconnectCallback disconnect);
    void Dispatch();
    // Requests transport closure without quiescing callbacks; owners still call Disconnect/DropAsyncCallbacks before destruction
    void RequestDisconnect();
    void Disconnect();
    void DropAsyncCallbacks();

protected:
    explicit NetworkServerConnection(ptr<ServerNetworkSettings> settings, NetworkPeerAddress peer = {});

    virtual void DispatchImpl() = 0;
    virtual void DisconnectImpl() = 0;

    auto SendCallback() -> vector<uint8_t>;
    void ReceiveCallback(const_span<uint8_t> buf);
    void RegisterDelivery(nanotime time) noexcept;

    // One writer at a time takes the output; a dispatch that finds it busy only asks that writer to look once more
    [[nodiscard]] auto StartOutput() noexcept -> bool;
    // An empty result also stops the output, so the next dispatch may start it on another thread
    [[nodiscard]] auto TakeOutput() -> vector<uint8_t>;
    void StopOutput() noexcept;

    const ptr<const ServerNetworkSettings> _settings;
    const string _host;
    const uint16_t _port;

private:
    // Busy covers one batch from the moment it is taken until it is written; Requested also remembers a dispatch
    // that came meanwhile, so data appended after the last take is not left behind
    enum class OutputState : uint8_t
    {
        Idle,
        Busy,
        Requested,
    };

    const nanotime _connectionTime {nanotime::now()};
    std::atomic<nanotime> _lastDeliveryTime {};
    mutex _sendLocker {};
    FO_LTA_NO_SCRIPTS AsyncSendCallback _sendCallback FO_TSA_GUARDED_BY(_sendLocker) {};
    std::atomic<OutputState> _outputState {};
    mutex _receiveLocker {};
    FO_LTA_NO_SCRIPTS AsyncReceiveCallback _receiveCallback FO_TSA_GUARDED_BY(_receiveLocker) {};
    vector<uint8_t> _initReceiveBuf FO_TSA_GUARDED_BY(_receiveLocker) {};
    FO_LTA_NO_SCRIPTS DisconnectCallback _disconnectCallback FO_TSA_GUARDED_BY(_receiveLocker) {};
    std::atomic_bool _isDisconnected {};
    std::atomic_bool _transportCloseComplete {};
    std::atomic<std::thread::id> _transportCloseThread {};
};

class NetworkServer
{
public:
    using NewConnectionCallback = function<void(shared_ptr<NetworkServerConnection>)>;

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

    static auto StartInterthreadServer(ptr<ServerNetworkSettings> settings, NewConnectionCallback callback) -> unique_ptr<NetworkServer>;
    static auto StartUdpSocketsServer(ptr<ServerNetworkSettings> settings, NewConnectionCallback callback) -> unique_ptr<NetworkServer>;
#if FO_HAVE_ASIO
    static auto StartAsioServer(ptr<ServerNetworkSettings> settings, NewConnectionCallback callback) -> unique_ptr<NetworkServer>;
#endif
#if FO_HAVE_WEB_SOCKETS
    static auto StartWebSocketsServer(ptr<ServerNetworkSettings> settings, NewConnectionCallback callback) -> unique_ptr<NetworkServer>;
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

    auto GetConnectionRegistry() const noexcept -> shared_ptr<ConnectionRegistry>;
    auto TrackConnection(shared_ptr<NetworkServerConnection> connection) -> bool;
    virtual void ShutdownImpl() = 0;

private:
    shared_ptr<ConnectionRegistry> _connectionRegistry {};
};

FO_END_NAMESPACE
