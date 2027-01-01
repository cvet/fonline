// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "NetSockets.h"
#include "NetworkServer.h"

#if FO_HAVE_ASIO

#define ASIO_STANDALONE 1
#define ASIO_NO_DEPRECATED 1
#include "asio.hpp"

FO_BEGIN_NAMESPACE

auto GetAsioErrorText(const std::error_code& error) noexcept -> string
{
    if (error.category() == asio::error::get_system_category()) {
        return net_sockets::error_text(std::error_code {error.value(), std::system_category()});
    }

    return net_sockets::error_text(error);
}

class NetworkServerConnection_Asio final : public NetworkServerConnection
{
public:
    explicit NetworkServerConnection_Asio(ptr<ServerNetworkSettings> settings, unique_ptr<asio::ip::tcp::socket> socket);
    NetworkServerConnection_Asio(const NetworkServerConnection_Asio&) = delete;
    NetworkServerConnection_Asio(NetworkServerConnection_Asio&&) noexcept = delete;
    auto operator=(const NetworkServerConnection_Asio&) = delete;
    auto operator=(NetworkServerConnection_Asio&&) noexcept = delete;
    ~NetworkServerConnection_Asio() override;

    void StartAsyncRead();

private:
    [[nodiscard]] static auto ReadPeerAddress(const asio::ip::tcp::socket& socket) -> NetworkPeerAddress;

    void LogSocketOperationError(string_view operation, const std::error_code& error);
    void AsyncReadComplete(std::error_code error, size_t bytes);
    void NextAsyncRead();
    void SendNextBatch();
    void WriteSendBuf();
    void AsyncWriteComplete(std::error_code error, size_t bytes);
    void CloseSocket();

    void DispatchImpl() override;
    void DisconnectImpl() override;

    // Belongs to the io thread once reading starts; other threads only take its executor and queue work there
    asio::ip::tcp::socket _socket;
    vector<uint8_t> _inBufData {};
    // Belongs to the writer whose output is not stopped yet
    vector<uint8_t> _sendBuf {};
};

class NetworkServer_Asio : public NetworkServer
{
public:
    explicit NetworkServer_Asio(ptr<ServerNetworkSettings> settings, NewConnectionCallback callback);
    NetworkServer_Asio(const NetworkServer_Asio&) = delete;
    NetworkServer_Asio(NetworkServer_Asio&&) noexcept = delete;
    auto operator=(const NetworkServer_Asio&) = delete;
    auto operator=(NetworkServer_Asio&&) noexcept = delete;
    ~NetworkServer_Asio() override;

    void ShutdownImpl() override;

private:
    void Run();
    void AcceptNext();
    void AcceptConnection(std::error_code error, unique_ptr<asio::ip::tcp::socket> socket);
    void RetryAcceptLater();

    // Long enough not to spin while the system is out of descriptors, short enough for a player not to notice
    static constexpr std::chrono::milliseconds ACCEPT_RETRY_DELAY {500};

    ptr<ServerNetworkSettings> _settings;
    asio::io_context _context {};
    asio::ip::tcp::acceptor _acceptor;
    asio::steady_timer _acceptRetryTimer;
    bool _acceptFailing {};
    NewConnectionCallback _connectionCallback;
    thread _runThread {};
};

auto NetworkServer::StartAsioServer(ptr<ServerNetworkSettings> settings, NewConnectionCallback callback) -> unique_ptr<NetworkServer>
{
    FO_TRACE_ZONE(Network);

    logging::write("Listen TCP connections on port {}", settings->Network.ServerPort);

    try {
        return safe_alloc::make_unique<NetworkServer_Asio>(settings, std::move(callback));
    }
    catch (const std::system_error& ex) {
        throw NetworkServerException("Can't listen for TCP connections", settings->Network.ServerPort, GetAsioErrorText(ex.code()));
    }
}

NetworkServerConnection_Asio::NetworkServerConnection_Asio(ptr<ServerNetworkSettings> settings, unique_ptr<asio::ip::tcp::socket> socket) :
    NetworkServerConnection(settings, ReadPeerAddress(*socket)),
    _socket {std::move(*socket)}
{
    if (settings->Network.DisableTcpNagle) {
        std::error_code no_delay_error {};
        _socket.set_option(asio::ip::tcp::no_delay(true), no_delay_error);
        LogSocketOperationError("set TCP_NODELAY", no_delay_error);
    }

    _inBufData.resize(numeric_cast<size_t>(_settings->Network.NetBufferSize));
}

auto NetworkServerConnection_Asio::ReadPeerAddress(const asio::ip::tcp::socket& socket) -> NetworkPeerAddress
{
    std::error_code endpoint_error {};
    auto endpoint {socket.remote_endpoint(endpoint_error)};

    if (endpoint_error) {
        return {.Host = "Unknown"};
    }

    return {.Host = string {endpoint.address().to_string()}, .Port = endpoint.port()};
}

void NetworkServerConnection_Asio::LogSocketOperationError(string_view operation, const std::error_code& error)
{
    if (!error || error == asio::error::not_connected || error == asio::error::bad_descriptor || error == asio::error::operation_aborted) {
        return;
    }

    if (_port != 0) {
        logging::write(logging::type::warning, "TCP socket {} failed for {}:{}: {}", operation, _host, _port, GetAsioErrorText(error));
    }
    else {
        logging::write(logging::type::warning, "TCP socket {} failed for {}: {}", operation, _host, GetAsioErrorText(error));
    }
}

NetworkServerConnection_Asio::~NetworkServerConnection_Asio()
{
    try {
        if (_socket.is_open()) {
            _socket.close();
        }
    }
    catch (const std::exception& ex) {
        exceptions::report_and_continue(ex);
    }
}

void NetworkServerConnection_Asio::StartAsyncRead()
{
    NextAsyncRead();
}

void NetworkServerConnection_Asio::AsyncReadComplete(std::error_code error, size_t bytes)
{
    FO_TRACE_ZONE(Network);

    if (!error) {
        FO_STRONG_ASSERT(bytes <= _inBufData.size(), "Received byte count exceeds the receive buffer size");
        auto received_data {make_const_span(_inBufData.data(), bytes)};
        ReceiveCallback(received_data);
        NextAsyncRead();
    }
    else {
        Disconnect();
    }
}

void NetworkServerConnection_Asio::NextAsyncRead()
{
    auto read_handler {[lifetime = shared_from_this(), this](std::error_code error, size_t bytes) FO_DEFERRED {
        ignore_unused(lifetime);
        AsyncReadComplete(error, bytes);
    }};

    asio::async_read(_socket, asio::buffer(_inBufData), asio::transfer_at_least(1), read_handler);
}

void NetworkServerConnection_Asio::SendNextBatch()
{
    // The written batch is freed first: an empty one stops the output, and then the member may belong to another writer.
    // Each step stops the output for its own failure, since a second stop would take it from the next writer
    _sendBuf = vector<uint8_t> {};
    auto batch {TakeOutput()};

    if (batch.empty()) {
        return;
    }

    _sendBuf = std::move(batch);

    // Asio keeps the failure of a write that runs at once, so this one means that the write could not be queued
    auto output_guard {scope_fail([this]() noexcept { StopOutput(); })};

    asio::dispatch(_socket.get_executor(), [lifetime = shared_from_this(), this]() FO_DEFERRED {
        ignore_unused(lifetime);
        WriteSendBuf();
    });
}

void NetworkServerConnection_Asio::WriteSendBuf()
{
    auto output_guard {scope_fail([this]() noexcept { StopOutput(); })};

    auto write_handler {[lifetime = shared_from_this(), this](std::error_code error, size_t bytes) FO_DEFERRED {
        ignore_unused(lifetime);
        AsyncWriteComplete(error, bytes);
    }};

    // The system takes a large batch in parts as the peer frees its window, so each part shows a live peer
    auto write_progress {[lifetime = shared_from_this(), this](const std::error_code& error, size_t bytes) FO_DEFERRED -> size_t {
        ignore_unused(lifetime);

        if (!error && bytes != 0) {
            RegisterDelivery(nanotime::now());
        }

        return asio::transfer_all()(error, bytes);
    }};

    // A member, unlike the other transports: the write reads the bytes after this returns, and the output stays
    // busy until then, so the next assignment comes from AsyncWriteComplete
    asio::async_write(_socket, asio::buffer(_sendBuf.data(), _sendBuf.size()), write_progress, write_handler);
}

void NetworkServerConnection_Asio::AsyncWriteComplete(std::error_code error, size_t bytes)
{
    ignore_unused(bytes);

    if (!error) {
        SendNextBatch();
    }
    else {
        Disconnect();
    }
}

void NetworkServerConnection_Asio::DispatchImpl()
{
    if (StartOutput()) {
        SendNextBatch();
    }
}

void NetworkServerConnection_Asio::DisconnectImpl()
{
    // Queued behind a batch that was dispatched before, so its bytes still reach the socket first
    asio::dispatch(_socket.get_executor(), [lifetime = shared_from_this(), this]() FO_DEFERRED {
        ignore_unused(lifetime);
        CloseSocket();
    });
}

void NetworkServerConnection_Asio::CloseSocket()
{
    std::error_code shutdown_error {};
    _socket.shutdown(asio::ip::tcp::socket::shutdown_both, shutdown_error);
    LogSocketOperationError("shutdown", shutdown_error);

    std::error_code close_error {};
    _socket.close(close_error);
    LogSocketOperationError("close", close_error);
}

NetworkServer_Asio::NetworkServer_Asio(ptr<ServerNetworkSettings> settings, NewConnectionCallback callback) :
    _settings {settings},
    _acceptor(_context, asio::ip::tcp::endpoint(asio::ip::tcp::v6(), numeric_cast<uint16_t>(settings->Network.ServerPort))),
    _acceptRetryTimer {_context},
    _connectionCallback {std::move(callback)}
{
    AcceptNext();
    _runThread = run_thread("Network-Asio", [this] { Run(); });
}

NetworkServer_Asio::~NetworkServer_Asio()
{
    // The thread works with the fields of the server, so a server that nobody has shut down stops it here
    safe_call([this] {
        if (_runThread.joinable()) {
            _context.stop();
            _runThread.join();
        }
    });
}

void NetworkServer_Asio::ShutdownImpl()
{
    FO_TRACE_ZONE(Network);

    // Queued behind the closes of the connections that shutdown has just disconnected
    asio::post(_context, [this] { _context.stop(); });
    _runThread.join();

    // The object lives on with its context for the sockets that are still owned, while its port is free from here
    std::error_code close_error {};
    _acceptor.close(close_error);

    if (close_error) {
        logging::write(logging::type::warning, "TCP listener close failed: {}", GetAsioErrorText(close_error));
    }
}

void NetworkServer_Asio::Run()
{
    while (true) {
        try {
            _context.run();
            break;
        }
        catch (const std::exception& ex) {
            exceptions::report_and_continue(ex);
        }
    }
}

void NetworkServer_Asio::AcceptNext()
{
    auto socket {safe_alloc::make_unique<asio::ip::tcp::socket>(_context)};
    auto socket_ptr {socket.as_ptr()};
    _acceptor.async_accept(*socket_ptr, [this, socket = std::move(socket)](std::error_code error) mutable FO_DEFERRED { AcceptConnection(error, std::move(socket)); });
}

void NetworkServer_Asio::AcceptConnection(std::error_code error, unique_ptr<asio::ip::tcp::socket> socket)
{
    FO_TRACE_ZONE(Network);

    auto rearm_accept {[this] {
        if (!_context.stopped()) {
            AcceptNext();
        }
    }};

    if (!error) {
        if (_acceptFailing) {
            _acceptFailing = false;
            logging::write("TCP connections are accepted again");
        }

        try {
            auto connection {safe_alloc::make_shared<NetworkServerConnection_Asio>(_settings, std::move(socket))};
            connection->StartAsyncRead(); // shared_from_this() is not available in constructor so StartRead/NextAsyncRead is called after

            if (TrackConnection(connection)) {
                _connectionCallback(std::move(connection));
            }
        }
        catch (const std::exception&) {
            auto exception {std::current_exception()};
            safe_call(rearm_accept);

            run_thread("Network-Asio-Reporter", [exception = std::move(exception)] {
                try {
                    std::rethrow_exception(exception);
                }
                catch (const std::exception& ex) {
                    exceptions::report_and_continue(ex);
                }
                catch (...) {
                    FO_UNKNOWN_EXCEPTION();
                }
            }).detach();

            return;
        }

        rearm_accept();
    }
    else if (error != asio::error::operation_aborted) {
        if (!_acceptFailing) {
            _acceptFailing = true;
            logging::write(logging::type::warning, "Accept error: {}", GetAsioErrorText(error));
        }

        RetryAcceptLater();
    }
}

void NetworkServer_Asio::RetryAcceptLater()
{
    _acceptRetryTimer.expires_after(ACCEPT_RETRY_DELAY);
    _acceptRetryTimer.async_wait([this](std::error_code error) FO_DEFERRED {
        if (!error) {
            AcceptNext();
        }
    });
}

FO_END_NAMESPACE

#endif
