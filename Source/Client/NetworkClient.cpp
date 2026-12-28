// FOnline Engine
// SPDX-License-Identifier: MIT

#include "NetworkClient.h"

FO_BEGIN_NAMESPACE

NetworkClientConnection::NetworkClientConnection(ptr<ClientNetworkSettings> settings) :
    _settings {settings}
{
    _incomeBuf.resize(numeric_cast<size_t>(_settings->Network.NetBufferSize));
    _isConnecting = true;
}

auto NetworkClientConnection::CheckStatus(bool for_write) -> bool
{
    if (!_isConnecting && !_isConnected) {
        return false;
    }

    try {
        return CheckStatusImpl(for_write);
    }
    catch (...) {
        Disconnect();
        throw;
    }
}

auto NetworkClientConnection::SendData(const_span<uint8_t> buf) -> size_t
{
    if (!_isConnecting && !_isConnected) {
        return 0;
    }

    try {
        size_t send_len {SendDataImpl(buf)};
        _bytesSend += send_len;
        return send_len;
    }
    catch (...) {
        Disconnect();
        throw;
    }
}

auto NetworkClientConnection::ReceiveData() -> const_span<uint8_t>
{
    if (!_isConnecting && !_isConnected) {
        return {};
    }

    try {
        size_t recv_len {ReceiveDataImpl(_incomeBuf)};
        _bytesReceived += recv_len;

        if (recv_len == 0) {
            return {};
        }

        FO_VERIFY_AND_THROW(recv_len <= _incomeBuf.size(), "Received byte count exceeds the income buffer size");

        return {_incomeBuf.data(), recv_len};
    }
    catch (...) {
        Disconnect();
        throw;
    }
}

auto NetworkClientConnection::CollectStream(vector<uint8_t>& buf, function<size_t(span<uint8_t>)> read_next) -> size_t
{
    size_t whole_len {0};

    while (whole_len < STREAM_PASS_LIMIT) {
        if (whole_len == buf.size()) {
            buf.resize(buf.size() * 2);
        }

        size_t free_len {buf.size() - whole_len};
        size_t len {read_next(make_span(buf.data() + whole_len, free_len))};
        FO_VERIFY_AND_THROW(len <= free_len, "Stream reader returned more bytes than the buffer can hold", len, free_len);

        if (len == 0) {
            break;
        }

        whole_len += len;
    }

    return whole_len;
}

void NetworkClientConnection::Disconnect() noexcept
{
    if (!_isConnecting && !_isConnected) {
        return;
    }

    if (_isConnecting) {
        logging::write(logging::type::warning, "Can't connect to the server");

        _isConnecting = false;
    }

    if (_isConnected) {
        logging::write("Disconnect from the server");

        _isConnected = false;
    }

    DisconnectImpl();
}

FO_END_NAMESPACE
