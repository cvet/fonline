// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "NetworkServer.h"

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
#include "websocketpp/config/asio.hpp"
#include "websocketpp/server.hpp"
FO_DISABLE_WARNINGS_POP()
using web_sockets_tls = websocketpp::server<websocketpp::config::asio_tls>;
using web_sockets_no_tls = websocketpp::server<websocketpp::config::asio>;
using ssl_context = asio::ssl::context;

FO_BEGIN_NAMESPACE

template<bool Secured>
class NetworkServerConnection_WebSockets final : public NetworkServerConnection
{
    using web_server_t = std::conditional_t<Secured, web_sockets_tls, web_sockets_no_tls>;
    using connection_ptr = web_server_t::connection_ptr;
    using connection_weak_ptr = websocketpp::lib::weak_ptr<typename connection_ptr::element_type>;
    using message_ptr = web_server_t::message_ptr;

public:
    explicit NetworkServerConnection_WebSockets(ptr<ServerNetworkSettings> settings, connection_ptr connection);
    NetworkServerConnection_WebSockets(const NetworkServerConnection_WebSockets&) = delete;
    NetworkServerConnection_WebSockets(NetworkServerConnection_WebSockets&&) noexcept = delete;
    auto operator=(const NetworkServerConnection_WebSockets&) = delete;
    auto operator=(NetworkServerConnection_WebSockets&&) noexcept = delete;
    ~NetworkServerConnection_WebSockets() override;

    // Runs after the owning shared_ptr exists, because weak_from_this() is unusable in the constructor
    void Start();

private:
    [[nodiscard]] static auto ReadPeerAddress(const asio::ip::tcp::socket::lowest_layer_type& socket) -> NetworkPeerAddress;

    void LogSocketOperationError(string_view operation, const std::error_code& error);

    void OnMessage(const message_ptr& msg);
    auto OnPing(string_view payload) -> bool;
    void OnOutputWritten();
    void OnFail(const websocketpp::connection_hdl& hdl);
    void OnClose(const websocketpp::connection_hdl& hdl);
    void OnHttp(const websocketpp::connection_hdl& hdl);

    void DispatchImpl() override;
    void DisconnectImpl() override;
    void SendNextBatch();
    void EnqueueBatch(vector<uint8_t> batch);
    void EnqueueClose();

    // Weak because backend timers belong to the endpoint io_context; a wrapper retained past the endpoint must
    // not keep the backend connection alive
    connection_weak_ptr _connection {};

    // Only the io thread touches these
    bool _writePending {};
    bool _batchInFlight {};
    optional<string> _delayedPong {};
};

template<bool Secured>
class NetworkServer_WebSockets : public NetworkServer
{
    using web_server_t = std::conditional_t<Secured, web_sockets_tls, web_sockets_no_tls>;

public:
    explicit NetworkServer_WebSockets(ptr<ServerNetworkSettings> settings, NewConnectionCallback callback);
    NetworkServer_WebSockets(const NetworkServer_WebSockets&) = delete;
    NetworkServer_WebSockets(NetworkServer_WebSockets&&) noexcept = delete;
    auto operator=(const NetworkServer_WebSockets&) = delete;
    auto operator=(NetworkServer_WebSockets&&) noexcept = delete;
    ~NetworkServer_WebSockets() override;

    void ShutdownImpl() override;

private:
    void Run();
    void OnOpen(const websocketpp::connection_hdl& hdl);
    void OnFail(const websocketpp::connection_hdl& hdl);
    auto OnValidate(const websocketpp::connection_hdl& hdl) -> bool;
    auto OnTlsInit(const websocketpp::connection_hdl& hdl) -> websocketpp::lib::shared_ptr<ssl_context>;
    auto LoadTlsContext() const -> websocketpp::lib::shared_ptr<ssl_context>;

    ptr<ServerNetworkSettings> _settings;
    NewConnectionCallback _connectionCallback {};
    websocketpp::lib::shared_ptr<ssl_context> _tlsContext {};
    bool _tlsReloadFailed {};
    web_server_t _server {};
    thread _runThread {};
};

auto NetworkServer::StartWebSocketsServer(ptr<ServerNetworkSettings> settings, NewConnectionCallback callback) -> unique_ptr<NetworkServer>
{
    FO_TRACE_ZONE(Network);

    uint16_t ws_port {numeric_cast<uint16_t>(settings->Network.WebSocketPort)};

    if (settings->Network.SecuredWebSockets) {
        logging::write("Listen WebSockets (with TLS) connections on port {}", ws_port);

        return safe_alloc::make_unique<NetworkServer_WebSockets<true>>(settings, std::move(callback));
    }
    else {
        logging::write("Listen WebSockets (no TLS) connections on port {}", ws_port);

        return safe_alloc::make_unique<NetworkServer_WebSockets<false>>(settings, std::move(callback));
    }
}

template<bool Secured>
NetworkServerConnection_WebSockets<Secured>::NetworkServerConnection_WebSockets(ptr<ServerNetworkSettings> settings, connection_ptr connection) :
    NetworkServerConnection(settings, ReadPeerAddress(connection->get_raw_socket())),
    _connection {connection}
{
    auto& raw_socket {connection->get_raw_socket()};

    if (settings->Network.DisableTcpNagle) {
        std::error_code no_delay_error {};
        raw_socket.set_option(asio::ip::tcp::no_delay(true), no_delay_error);
        LogSocketOperationError("set TCP_NODELAY", no_delay_error);
    }
}

template<bool Secured>
auto NetworkServerConnection_WebSockets<Secured>::ReadPeerAddress(const asio::ip::tcp::socket::lowest_layer_type& socket) -> NetworkPeerAddress
{
    std::error_code endpoint_error {};
    auto endpoint {socket.remote_endpoint(endpoint_error)};

    if (endpoint_error) {
        return {.Host = "Unknown"};
    }

    return {.Host = string {endpoint.address().to_string()}, .Port = endpoint.port()};
}

template<bool Secured>
void NetworkServerConnection_WebSockets<Secured>::Start()
{
    // The connection outlives this wrapper, so each handler locks the weak ref to keep it alive; a failed lock
    // means the wrapper is gone and the callback is a no-op
    auto connection {_connection.lock()};

    if (!connection) {
        return;
    }

    auto weak_self {weak_from_this()};

    connection->set_message_handler([weak_self, this](auto&&, auto&& msg) FO_DEFERRED {
        auto self {weak_self.lock()};

        if (self) {
            OnMessage(msg);
        }
    });

    connection->set_ping_handler([weak_self, this](auto&&, auto&& payload) FO_DEFERRED {
        auto self {weak_self.lock()};
        return self && OnPing(string_view(payload));
    });

    connection->set_output_drained_handler([weak_self, this](auto&&) FO_DEFERRED {
        auto self {weak_self.lock()};

        if (self) {
            OnOutputWritten();
        }
    });

    connection->set_fail_handler([weak_self, this](auto&& hdl) FO_DEFERRED {
        auto self {weak_self.lock()};

        if (self) {
            OnFail(hdl);
        }
    });

    connection->set_close_handler([weak_self, this](auto&& hdl) FO_DEFERRED {
        auto self {weak_self.lock()};

        if (self) {
            OnClose(hdl);
        }
    });

    connection->set_http_handler([weak_self, this](auto&& hdl) FO_DEFERRED {
        auto self {weak_self.lock()};

        if (self) {
            OnHttp(hdl);
        }
    });
}

template<bool Secured>
void NetworkServerConnection_WebSockets<Secured>::LogSocketOperationError(string_view operation, const std::error_code& error)
{
    if (!error || error == asio::error::not_connected || error == asio::error::bad_descriptor || error == asio::error::operation_aborted) {
        return;
    }

    if (_port != 0) {
        logging::write(logging::type::warning, "WebSocket socket {} failed for {}:{}: {}", operation, _host, _port, GetAsioErrorText(error));
    }
    else {
        logging::write(logging::type::warning, "WebSocket socket {} failed for {}: {}", operation, _host, GetAsioErrorText(error));
    }
}

template<bool Secured>
NetworkServerConnection_WebSockets<Secured>::~NetworkServerConnection_WebSockets()
{
    try {
        EnqueueClose();
    }
    catch (const std::exception& ex) {
        exceptions::report_and_continue(ex);
    }
}

template<bool Secured>
void NetworkServerConnection_WebSockets<Secured>::OnMessage(const message_ptr& msg)
{
    FO_TRACE_ZONE(Network);

    const auto& payload {msg->get_payload()};

    if (!payload.empty()) {
        ReceiveCallback(make_const_span(payload));
    }
}

template<bool Secured>
auto NetworkServerConnection_WebSockets<Secured>::OnPing(string_view payload) -> bool
{
    // The backend queues replies without a limit, while RFC 6455 lets an endpoint answer only the latest ping
    if (_writePending) {
        _delayedPong = string(payload);
        return false;
    }

    _writePending = true;
    return true;
}

template<bool Secured>
void NetworkServerConnection_WebSockets<Secured>::OnOutputWritten()
{
    FO_TRACE_ZONE(Network);

    _writePending = false;

    if (_delayedPong) {
        string payload {std::move(*_delayedPong)};
        _delayedPong.reset();

        if (auto connection {_connection.lock()}) {
            std::error_code pong_error {};
            connection->pong(std::string(payload), pong_error);
            _writePending = !pong_error;
        }
    }

    if (_batchInFlight) {
        _batchInFlight = false;
        SendNextBatch();
    }
}

template<bool Secured>
void NetworkServerConnection_WebSockets<Secured>::OnFail(const websocketpp::connection_hdl& hdl)
{
    ignore_unused(hdl);

    Disconnect();
}

template<bool Secured>
void NetworkServerConnection_WebSockets<Secured>::OnClose(const websocketpp::connection_hdl& hdl)
{
    ignore_unused(hdl);

    Disconnect();
}

template<bool Secured>
void NetworkServerConnection_WebSockets<Secured>::OnHttp(const websocketpp::connection_hdl& hdl)
{
    ignore_unused(hdl);

    // Prevent use this feature
    Disconnect();
}

template<bool Secured>
void NetworkServerConnection_WebSockets<Secured>::DispatchImpl()
{
    if (StartOutput()) {
        SendNextBatch();
    }
}

template<bool Secured>
void NetworkServerConnection_WebSockets<Secured>::DisconnectImpl()
{
    EnqueueClose();
}

template<bool Secured>
void NetworkServerConnection_WebSockets<Secured>::SendNextBatch()
{
    auto batch {TakeOutput()};

    if (!batch.empty()) {
        // A failed take has stopped the output itself, and a second stop would take it from the next writer
        auto output_guard {scope_fail([this]() noexcept { StopOutput(); })};

        EnqueueBatch(std::move(batch));
    }
}

template<bool Secured>
void NetworkServerConnection_WebSockets<Secured>::EnqueueBatch(vector<uint8_t> batch)
{
    auto connection {_connection.lock()};

    if (!connection) {
        return;
    }

    // The batch is sent even when the wrapper is already gone: a close queued after it must not overtake the last message
    asio::post(connection->get_raw_socket().get_executor(), [weak_connection = _connection, weak_self = weak_from_this(), this, batch = std::move(batch)]() FO_DEFERRED {
        auto live_connection {weak_connection.lock()};

        if (!live_connection) {
            return;
        }

        auto self {weak_self.lock()};

        if (self) {
            _writePending = true;
            _batchInFlight = true;
        }

        auto error {live_connection->send(batch.data(), batch.size(), websocketpp::frame::opcode::binary)};

        if (error && self && !IsDisconnected()) {
            logging::write(logging::type::warning, "WebSocket send failed to {}:{}: {}", _host, _port, GetAsioErrorText(error));
            Disconnect();
        }
    });
}

template<bool Secured>
void NetworkServerConnection_WebSockets<Secured>::EnqueueClose()
{
    auto connection {_connection.lock()};

    if (!connection) {
        return;
    }

    // terminate() writes the connection close state without the lock close() takes, so the close is queued onto the
    // single io thread that runs terminate(); the closure takes the weak connection only, never this or a strong ref
    asio::post(connection->get_raw_socket().get_executor(), [weak_connection = _connection] {
        if (auto live_connection {weak_connection.lock()}) {
            std::error_code close_error {};
            live_connection->close(websocketpp::close::status::going_away, "", close_error);
            ignore_unused(close_error);
        }
    });
}

template<bool Secured>
NetworkServer_WebSockets<Secured>::NetworkServer_WebSockets(ptr<ServerNetworkSettings> settings, NewConnectionCallback callback) :
    _settings {settings}
{
    if constexpr (Secured) {
        if (_settings->ServerNetwork.WssPrivateKeyPath.empty()) {
            throw GenericException("ServerNetwork.WssPrivateKeyPath is not set");
        }
        if (_settings->ServerNetwork.WssCertificatePath.empty()) {
            throw GenericException("ServerNetwork.WssCertificatePath is not set");
        }
    }

    _connectionCallback = std::move(callback);

    _server.init_asio();
    _server.clear_access_channels(websocketpp::log::alevel::all);
    _server.clear_error_channels(websocketpp::log::elevel::all);
    _server.set_access_channels(websocketpp::log::alevel::access_core);
    // The library otherwise keeps up to 32 MB of a request body that no handshake has
    _server.set_max_http_body_size(0);
    _server.set_open_handler([this](auto&& hdl) FO_DEFERRED { OnOpen(hdl); });
    _server.set_fail_handler([this](auto&& hdl) FO_DEFERRED { OnFail(hdl); });
    _server.set_validate_handler([this](auto&& hdl) FO_DEFERRED { return OnValidate(hdl); });

    if constexpr (Secured) {
        _server.set_tls_init_handler([this](auto&& hdl) FO_DEFERRED { return OnTlsInit(hdl); });
    }

#if !FO_WINDOWS
    // POSIX holds a closed connection's port in TIME_WAIT, so a restart rebinds only with SO_REUSEADDR (a live listener still refuses).
    // Windows keeps the default because there the option lets a second process share a live listener's port
    _server.set_reuse_addr(true);
#endif

    websocketpp::lib::error_code listen_error {};
    _server.listen(asio::ip::tcp::v6(), numeric_cast<uint16_t>(settings->Network.WebSocketPort), listen_error);

    if (listen_error) {
        throw NetworkServerException("Can't listen for WebSocket connections", settings->Network.WebSocketPort, GetAsioErrorText(listen_error));
    }

    _server.start_accept();

    _runThread = run_thread("Network-WebSockets", [this] { Run(); });
}

template<bool Secured>
NetworkServer_WebSockets<Secured>::~NetworkServer_WebSockets()
{
    // The thread works with the fields of the server, so a server that nobody has shut down stops it here
    safe_call([this] {
        if (_runThread.joinable()) {
            _server.stop();
            _runThread.join();
        }
    });
}

template<bool Secured>
void NetworkServer_WebSockets<Secured>::ShutdownImpl()
{
    FO_TRACE_ZONE(Network);

    _server.stop();
    _runThread.join();

    // The object lives on with its context as long as its owner needs it, while its port is free from here
    websocketpp::lib::error_code close_error {};
    _server.stop_listening(close_error);

    if (close_error) {
        logging::write(logging::type::warning, "WebSocket listener close failed: {}", GetAsioErrorText(close_error));
    }
}

template<bool Secured>
void NetworkServer_WebSockets<Secured>::Run()
{
    while (true) {
        try {
            _server.run();
            break;
        }
        catch (const std::exception& ex) {
            exceptions::report_and_continue(ex);
        }
    }
}

template<bool Secured>
void NetworkServer_WebSockets<Secured>::OnOpen(const websocketpp::connection_hdl& hdl)
{
    FO_TRACE_ZONE(Network);

    try {
        auto connection {_server.get_con_from_hdl(hdl)};

        try {
            auto ws_connection {safe_alloc::make_shared<NetworkServerConnection_WebSockets<Secured>>(_settings, connection)};
            ws_connection->Start();

            if (TrackConnection(ws_connection)) {
                _connectionCallback(std::move(ws_connection));
            }
        }
        catch (const std::exception& ex) {
            exceptions::report_and_continue(ex);

            asio::error_code terminate_error {};
            connection->terminate(terminate_error);
        }
    }
    catch (const std::exception& ex) {
        exceptions::report_and_continue(ex);
    }
}

template<bool Secured>
void NetworkServer_WebSockets<Secured>::OnFail(const websocketpp::connection_hdl& hdl)
{
    auto&& connection {_server.get_con_from_hdl(hdl)};
    const auto& ec {connection->get_ec()};
    auto remote_endpoint {connection->get_remote_endpoint()};
    logging::write(logging::type::warning, "WebSocket handshake failed from {}: {}", string_view(remote_endpoint), GetAsioErrorText(ec));
}

template<bool Secured>
auto NetworkServer_WebSockets<Secured>::OnValidate(const websocketpp::connection_hdl& hdl) -> bool
{
    auto&& connection {_server.get_con_from_hdl(hdl)};

    // The library also speaks the drafts that preceded RFC 6455, the oldest of which ignores the message size limit
    if (connection->get_request_header("Sec-WebSocket-Version") != "13") {
        connection->set_status(websocketpp::http::status_code::upgrade_required);
        connection->replace_header("Sec-WebSocket-Version", "13");

        auto remote_endpoint {connection->get_remote_endpoint()};
        logging::write(logging::type::warning, "WebSocket handshake rejected from {}: unsupported protocol version", string_view(remote_endpoint));
        return false;
    }

    if (_settings->ServerNetwork.MaxBufferedInputSize > 0) {
        connection->set_max_message_size(numeric_cast<size_t>(_settings->ServerNetwork.MaxBufferedInputSize));
    }

    websocketpp::lib::error_code subprotocol_error {};
    connection->select_subprotocol("binary", subprotocol_error);

    if (subprotocol_error) {
        // A client that did not request the subprotocol is rejected here: a throw would unwind the whole io loop
        auto remote_endpoint {connection->get_remote_endpoint()};
        logging::write(logging::type::warning, "WebSocket handshake rejected from {}: {}", string_view(remote_endpoint), GetAsioErrorText(subprotocol_error));
        return false;
    }

    return true;
}

template<bool Secured>
auto NetworkServer_WebSockets<Secured>::OnTlsInit(const websocketpp::connection_hdl& hdl) -> websocketpp::lib::shared_ptr<ssl_context>
{
    FO_TRACE_ZONE(Network);

    ignore_unused(hdl);

    // The files are read for every connection, so a renewed certificate needs no restart. A renewal replaces them one
    // after the other, and a throw from here would end the listener, so a pair that fails to load keeps the previous one
    try {
        _tlsContext = LoadTlsContext();

        if (_tlsReloadFailed) {
            _tlsReloadFailed = false;
            logging::write("WebSocket certificate is loaded again");
        }
    }
    catch (const std::system_error& ex) {
        if (!_tlsContext) {
            throw;
        }

        if (!_tlsReloadFailed) {
            _tlsReloadFailed = true;
            logging::write(logging::type::warning, "WebSocket certificate can't be loaded, the previous one stays in use: {}", GetAsioErrorText(ex.code()));
        }
    }

    return _tlsContext;
}

template<bool Secured>
auto NetworkServer_WebSockets<Secured>::LoadTlsContext() const -> websocketpp::lib::shared_ptr<ssl_context>
{
    websocketpp::lib::shared_ptr<ssl_context> ctx {websocketpp::lib::make_shared<ssl_context>(ssl_context::tls_server)};
    ctx->set_options(ssl_context::default_workarounds | ssl_context::no_sslv2 | ssl_context::no_sslv3 | ssl_context::no_tlsv1 | ssl_context::no_tlsv1_1 | ssl_context::single_dh_use);
    SSL_CTX_set_ecdh_auto(ctx->native_handle(), 1);
    ctx->use_certificate_chain_file(std::string(_settings->ServerNetwork.WssCertificatePath));
    ctx->use_private_key_file(std::string(_settings->ServerNetwork.WssPrivateKeyPath), ssl_context::pem);

    // A key of another type is stored beside the certificate instead of being compared with it
    if (SSL_CTX_check_private_key(ctx->native_handle()) != 1) {
        throw std::system_error(numeric_cast<int32_t>(ERR_get_error()), asio::error::get_ssl_category());
    }

    return ctx;
}

FO_END_NAMESPACE

#endif
