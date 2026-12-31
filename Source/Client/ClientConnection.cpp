// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ClientConnection.h"

#include "Updater.h"

#if FO_NATIVE_SCRIPTING
#include "NativeScripting.h"
#endif

FO_BEGIN_NAMESPACE

ClientConnection::ClientConnection(ptr<ClientNetworkSettings> settings, ResourceMode resource_mode) :
    _settings {settings},
    _resourceMode {resource_mode},
    _netIn(numeric_cast<size_t>(_settings->Network.NetBufferSize)),
    _netOut(numeric_cast<size_t>(_settings->Network.NetBufferSize)),
    _downlinkDelay {std::chrono::milliseconds {_settings->Network.LinkDelayWindowMs}, std::chrono::milliseconds {_settings->Network.LinkDelayLateMs}, std::chrono::milliseconds {_settings->Network.LinkDelayRebaseMs}}
{
    _connectCallback = [](auto&&) FO_DEFERRED { };
    _disconnectCallback = []() FO_DEFERRED { };

    AddMessageHandler(NetMessage::Disconnect, [this]() FO_DEFERRED { Disconnect(); });
    AddMessageHandler(NetMessage::Ping, [this]() FO_DEFERRED { Net_OnPing(); });
    AddMessageHandler(NetMessage::HandshakeAnswer, [this]() FO_DEFERRED { Net_OnHandshakeAnswer(); });
}

void ClientConnection::SetConnectHandler(ConnectCallback handler)
{
    _connectCallback = handler ? std::move(handler) : [](auto&&) FO_DEFERRED { };
}

void ClientConnection::SetDisconnectHandler(DisconnectCallback handler)
{
    _disconnectCallback = handler ? std::move(handler) : []() FO_DEFERRED { };
}

void ClientConnection::AddMessageHandler(NetMessage msg, MessageCallback handler)
{
    FO_VERIFY_AND_THROW(_handlers.count(msg) == 0, "Duplicate client network message handler registration", msg, _handlers.size());

    _handlers.emplace(msg, std::move(handler));
}

void ClientConnection::QueueRemoteCall(hstring name, nptr<const uint8_t> data, size_t size)
{
    int32_t encoded_size {numeric_cast<int32_t>(size)};

    _netOut.StartMsg(NetMessage::RemoteCall);
    auto abort_on_error {scope_fail([this]() noexcept { _netOut.AbortMsg(); })};

    _netOut.Write<hstring>(name);
    _netOut.Write<int32_t>(encoded_size);
    _netOut.Push(data, size);
    _netOut.EndMsg();
}

void ClientConnection::CreateNetworkConnection(bool use_udp)
{
    auto connection {use_udp ? NetworkClientConnection::CreateUdpSocketsConnection(_settings) : NetworkClientConnection::CreateSocketsConnection(_settings)};

    _connectingOverUdp = use_udp;
    _connectingOverInterthread = false;
    _netConnection = std::move(connection);
}

void ClientConnection::Connect()
{
    FO_TRACE_ZONE(Network);

    FO_VERIFY_AND_THROW(!_netConnection, "Net connection is already set");

    try {
        // First try interthread communication
        auto port {numeric_cast<uint16_t>(_settings->Network.ServerPort)};

        if (HasInterthreadListener(port)) {
            _netConnection = NetworkClientConnection::CreateInterthreadConnection(_settings);
            _connectingOverInterthread = true;
            _connectingOverUdp = false;
            _udpFallbackTried = false;
        }
        else if (_settings->ClientNetwork.RequireInterthreadTransport) {
            throw ClientConnectionException("Required interthread listener is unavailable", port);
        }
        else if (_settings->ClientNetwork.UseUdp && build_condition<!FO_WEB>()) {
            try {
                CreateNetworkConnection(true);
                _udpFallbackTried = false;
            }
            catch (const std::exception& ex) {
                exceptions::report_and_continue(ex);
                _udpFallbackTried = true;
                CreateNetworkConnection(false);
            }
        }
        else {
            CreateNetworkConnection(false);
            _udpFallbackTried = false;
        }
    }
    catch (const ClientConnectionException& ex) {
        logging::write(logging::type::warning, "Connecting error: {}", ex.what());
        _connectCallback(ConnectResult::Failed);
    }
    catch (const NetworkClientException& ex) {
        logging::write(logging::type::warning, "Connection error: {}", ex.what());
        _connectCallback(ConnectResult::Failed);
    }
    catch (const NetBufferException& ex) {
        logging::write(logging::type::warning, "Connecting error: {}", ex.what());
        _connectCallback(ConnectResult::Failed);
    }
    catch (...) {
        safe_call([this] { _connectCallback(ConnectResult::Failed); });
        throw;
    }
}

void ClientConnection::Process()
{
    try {
        ProcessConnection();
    }
    catch (const ClientConnectionException& ex) {
        logging::write(logging::type::warning, "Connection error: {}", ex.what());
        Disconnect();
    }
    catch (const NetworkClientException& ex) {
        logging::write(logging::type::warning, "Connection error: {}", ex.what());

        if (!TryFallbackToTcp()) {
            Disconnect();
        }
    }
    catch (const NetBufferException& ex) {
        logging::write(logging::type::warning, "Connection error: {}", ex.what());
        Disconnect();
    }
    catch (const DecompressException& ex) {
        logging::write(logging::type::warning, "Connection error: {}", ex.what());
        Disconnect();
    }
    catch (const NoiseException& ex) {
        logging::write(logging::type::warning, "Secure channel error: {}", ex.what());
        Disconnect();
    }
    catch (...) {
        safe_call([this] { Disconnect(); });
        throw;
    }
}

void ClientConnection::ProcessConnection()
{
    FO_TRACE_ZONE(Network);

    if (!_netConnection) {
        return;
    }

    // Wait for connecting result
    if (_netConnection->IsConnecting()) {
        _netConnection->CheckStatus(true);

        // Connecting status may change
        if (_netConnection->IsConnecting()) {
            return;
        }
    }

    // Handle connecting result
    if (!_connectingHandled) {
        _connectingHandled = true;

        // The handshake message follows once the channel stands, from ReceiveData
        if (_netConnection->IsConnected()) {
            StartSecureChannel();
        }
        else if (TryFallbackToTcp()) {
            return;
        }
        else {
            Disconnect();
            return;
        }
    }

    _netConnection->CheckStatus(false);
    _netConnection->CheckStatus(true);

    // Receive and send data
    if (ReceiveData()) {
        _lastReceiveTime = nanotime::now();
    }

    // A server that vanished without closing the connection never answers again, and UDP or a half-open TCP link has
    // no other way to tell. Any arriving data proves it alive, so a large portion ahead of the answer is no silence
    bool awaits_answer {_pingTime || (_channel && !_channel->IsEstablished())};

    if (awaits_answer && _settings->ClientNetwork.PingTimeoutMs != 0 && !is_run_in_debugger()) {
        nanotime silent_since {std::max(_pingTime, _lastReceiveTime)};

        if (nanotime::now() - silent_since >= std::chrono::milliseconds {_settings->ClientNetwork.PingTimeoutMs}) {
            logging::write(logging::type::warning, "Connection lost: the server has sent nothing for {} ms", (nanotime::now() - silent_since).to_ms<int32_t>());
            Disconnect();
            return;
        }
    }

    if (!IsInboundLagged()) {
        while (_netIn.NeedProcess()) {
            // Map arrival can outlast the peer's ping interval. Only pings are independent of the pending map state
            if (_inboundDeadline && nanotime::now() >= _inboundDeadline.value() && (!_wasHandshake || !_netIn.PromoteQueuedPing())) {
                break;
            }

            auto msg {_netIn.ReadMsg()};

#if FO_DEBUG
            _msgHistory.push_front(msg);

            if (_msgHistory.size() > NET_MESSAGE_HISTORY_LIMIT) {
                _msgHistory.pop_back();
            }
#endif

            if (_settings->ClientNetwork.LogMessages) {
                _msgCount++;
                logging::write("{}) Input net message {}", _msgCount, msg);
            }

            auto it {_handlers.find(msg)};

            if (it != _handlers.end()) {
                if (it->second) {
                    it->second();
                }
            }
            else {
                throw ClientConnectionException("No handler for message", msg);
            }

            // State may change during message processing
            if (!_netConnection) {
                return;
            }
        }
    }

    bool handshake_sent {_channel && _channel->IsEstablished()};

    if (handshake_sent && _netOut.IsEmpty() && !_pingTime && _settings->ClientNetwork.PingPeriodMs != 0 && nanotime::now() >= _pingCallTime) {
        _netOut.StartMsg(NetMessage::Ping);
        _netOut.Write(false);
        _netOut.Write(nanotime::now().milliseconds());
        _netOut.EndMsg();
        _pingTime = nanotime::now();
    }

    if (!IsOutboundLagged()) {
        SendData();
    }

    // Handle disconnect
    if (!_netConnection->IsConnected()) {
        Disconnect();
    }
}

void ClientConnection::Disconnect()
{
    FO_TRACE_ZONE(Network);

    if (!_netConnection) {
        return;
    }

    _netConnection->Disconnect();
    _netConnection.reset();

    _connectingOverUdp = false;
    _connectingOverInterthread = false;
    _connectingHandled = false;
    _udpFallbackTried = false;
    ResetConnectionState();

    if (!_wasHandshake) {
        _connectCallback(ConnectResult::Failed);
    }
    else {
        _wasHandshake = false;
        _disconnectCallback();
    }
}

void ClientConnection::FlushPendingData()
{
    SendData();
}

auto ClientConnection::TryFallbackToTcp() -> bool
{
    if (!_connectingOverUdp || _udpFallbackTried) {
        return false;
    }

    logging::write(logging::type::warning, "UDP connect failed, fallback to TCP for server '{}:{}'", _settings->ClientNetwork.ServerHost, _settings->Network.ServerPort);

    _udpFallbackTried = true;
    _connectingHandled = false;
    ResetConnectionState();
    CreateNetworkConnection(false);
    return true;
}

void ClientConnection::StartSecureChannel()
{
    FO_TRACE_ZONE(Network);

    vector<crypto::key_bytes> server_keys {};
    server_keys.reserve(_settings->ClientNetwork.ChannelServerKeys.size());

    for (const string& server_key : _settings->ClientNetwork.ChannelServerKeys) {
        server_keys.emplace_back(ParseSecureChannelKey(server_key, SettingNames::ClientNetwork_ChannelServerKeys));
    }

    _channel.emplace(server_keys);

    // The transport answering is the last sign of life until the channel handshake is answered
    _lastReceiveTime = nanotime::now();
}

void ClientConnection::ResetConnectionState() noexcept
{
    // Every connection starts its own channel and compressed stream, so nothing buffered for the last one survives
    _channel.reset();
    _channelPlaintext.clear();
    _sealedOut.clear();
    _pingTime = nanotime::zero;
    _pingCallTime = nanotime::zero;
    _downlinkDelay.Reset();
    _lastReceiveTime = nanotime::zero;
    _artificialInboundLagTime.reset();
    _artificialOutboundLagTime.reset();
    _inboundDeadline.reset();
    _netIn.ResetBuf();
    _netOut.ResetBuf();
    _decompressor.reset();
}

void ClientConnection::SendData()
{
    FO_TRACE_ZONE(Network);

    // Until the transport connects there is no channel, and nothing may leave unsealed
    if (!_channel) {
        return;
    }

    _channel->TakeHandshakeOutput(_sealedOut);

    if (_channel->IsEstablished() && !_netOut.IsEmpty()) {
        auto plain_buf {_netOut.GetData()};
        _channel->Seal(plain_buf, _sealedOut);
        _netOut.DiscardWriteBuf(plain_buf.size());
    }

    while (!_sealedOut.empty()) {
        FO_VERIFY_AND_THROW(_netConnection, "Network connection is not established");

        if (!_netConnection->CheckStatus(true)) {
            break;
        }

        size_t actual_send {_netConnection->SendData(_sealedOut)};

        _sealedOut.erase(_sealedOut.begin(), _sealedOut.begin() + numeric_cast<ptrdiff_t>(actual_send));
        _bytesSend += actual_send;
    }
}

// Symmetric by design: only the outbound half makes the server's copy of the world trail the client's,
// and neither half throttles throughput

auto ClientConnection::IsInboundLagged() -> bool
{
    return IsArtificialLagPending(_artificialInboundLagTime, _netIn.NeedProcess());
}

auto ClientConnection::IsOutboundLagged() -> bool
{
    bool has_data {!_netOut.IsEmpty() || !_sealedOut.empty() || (_channel && _channel->HasHandshakeOutput())};
    return IsArtificialLagPending(_artificialOutboundLagTime, has_data);
}

auto ClientConnection::IsArtificialLagPending(optional<nanotime>& deadline, bool has_data) -> bool
{
    // A negative value builds a distribution whose lower bound exceeds its upper bound, which is undefined
    // rather than merely odd, and the zero early-out below does not screen it
    FO_VERIFY_AND_THROW(_settings->ClientNetwork.ArtificialLagMs >= 0 && _settings->ClientNetwork.ArtificialLagJitterMs >= 0, "Artificial lag settings must not be negative", _settings->ClientNetwork.ArtificialLagMs, _settings->ClientNetwork.ArtificialLagJitterMs);

    if ((_settings->ClientNetwork.ArtificialLagMs == 0 && _settings->ClientNetwork.ArtificialLagJitterMs == 0) || !has_data) {
        deadline.reset();
        return false;
    }

    if (!deadline.has_value()) {
        // Both settings are free-form milliseconds, so accumulate wide enough that their sum cannot
        // overflow before the duration is built
        int64_t lag_ms {_randomGenerator.next_between(_settings->ClientNetwork.ArtificialLagMs / 2, _settings->ClientNetwork.ArtificialLagMs)};

        if (_settings->ClientNetwork.ArtificialLagJitterMs != 0) {
            lag_ms += _randomGenerator.next_between(0, _settings->ClientNetwork.ArtificialLagJitterMs);
        }

        deadline = nanotime::now() + std::chrono::milliseconds {lag_ms};
    }

    if (nanotime::now() >= deadline.value()) {
        deadline.reset();
        return false;
    }

    return true;
}

auto ClientConnection::ReceiveData() -> bool
{
    FO_TRACE_ZONE(Network);

    FO_VERIFY_AND_THROW(_netConnection, "Network connection is not established");
    FO_VERIFY_AND_THROW(_channel, "Secure channel is not started on a connected transport");

    if (!_netConnection->CheckStatus(false)) {
        return false;
    }

    auto recv_buf {_netConnection->ReceiveData()};
    FO_VERIFY_AND_THROW(!recv_buf.empty(), "Client connection reported readable network data but returned an empty receive buffer", _bytesReceived, _bytesRealReceived);
    _bytesReceived += recv_buf.size();

    _netIn.ShrinkReadBuf();

    bool was_established {_channel->IsEstablished()};

    _channelPlaintext.clear();
    _channel->Receive(recv_buf, _channelPlaintext);

    // The server answers nothing before the handshake message, so it goes out the moment the channel stands
    if (!was_established && _channel->IsEstablished()) {
        Net_SendHandshake();
    }

    // Handshake frames and a partial frame leave nothing for the stream yet
    if (_channelPlaintext.empty()) {
        return true;
    }

    if (!_settings->Network.DisableZlibCompression) {
        _decompressor.decompress(_channelPlaintext, _unpackedReceivedBuf);
        _netIn.AddData(_unpackedReceivedBuf);
        _bytesRealReceived += _unpackedReceivedBuf.size();
    }
    else {
        _netIn.AddData(_channelPlaintext);
        _bytesRealReceived += _channelPlaintext.size();
    }

    return true;
}

void ClientConnection::SetMetadataVersion(string_view version)
{
    _metadataVersion = version;
}

void ClientConnection::Net_SendHandshake()
{
    uint32_t updater_version {FO_UPDATER_VERSION};
    // Embedded game clients mount the common distribution; updater connections still request platform payloads
    string_view binary_update_target_name {_resourceMode == ResourceMode::CommonForInterthread && _connectingOverInterthread ? string_view {} : GetCurrentBinaryUpdateTargetName()};

    _netOut.StartMsg(NetMessage::Handshake);
    _netOut.Write(_settings->Network.CompatibilityVersion);
    _netOut.Write(_metadataVersion);
    _netOut.Write(updater_version);
    _netOut.Write(binary_update_target_name);
    _netOut.EndMsg();
}

void ClientConnection::Net_OnHandshakeAnswer()
{
    FO_TRACE_ZONE(Network);

    bool compatibility_outdated {_netIn.Read<bool>()};
    bool updater_outdated {_netIn.Read<bool>()};
    bool metadata_outdated {_netIn.Read<bool>()};
    _serverMetadataVersion = _netIn.Read<string>();

#if FO_NATIVE_SCRIPTING
    // Native code linked into the client can't arrive with the resources, so another bake outdates the client itself
    if (!compatibility_outdated && IsNativeScriptLibraryOutdated(GetLinkedNativeScriptLibrary("Client"), _serverMetadataVersion)) {
        logging::write(logging::type::warning, "Linked native script library comes from another bake than the server metadata {}", _serverMetadataVersion);
        compatibility_outdated = true;
    }
#endif

    _wasHandshake = true;

    // The server session exists from here on, and a TCP connection would be another one
    _connectingOverUdp = false;

    if (updater_outdated) {
        _connectCallback(ConnectResult::UpdaterOutdated);
    }
    else if (compatibility_outdated) {
        _connectCallback(ConnectResult::CompatibilityOutdated);
    }
    else if (metadata_outdated) {
        _connectCallback(ConnectResult::MetadataOutdated);
    }
    else {
        _connectCallback(ConnectResult::Success);
    }
}

void ClientConnection::Net_OnPing()
{
    FO_TRACE_ZONE(Network);

    bool answer {_netIn.Read<bool>()};
    auto sender_ms {_netIn.Read<int64_t>()};

    // A ping keeps the link's usual transit current while no critter moves in sight
    (void)_downlinkDelay.AddSample(sender_ms, nanotime::now());

    if (answer) {
        nanotime time {nanotime::now()};
        _ping = (time - _pingTime).to_ms<int32_t>();
        _pingTime = nanotime::zero;
        _pingCallTime = time + std::chrono::milliseconds(_settings->ClientNetwork.PingPeriodMs);
    }
    else {
        _netOut.StartMsg(NetMessage::Ping);
        _netOut.Write(true);
        _netOut.Write(nanotime::now().milliseconds());
        _netOut.EndMsg();
    }
}

auto ClientConnection::RegisterSenderTime(int64_t sender_ms, nanotime receive_time) -> timespan
{
    return _downlinkDelay.AddSample(sender_ms, receive_time);
}

FO_END_NAMESPACE
