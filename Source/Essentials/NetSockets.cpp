// FOnline Engine
// SPDX-License-Identifier: MIT

#include "NetSockets.h"

#include "SafeArithmetics.h"
#include "StackTrace.h"
#include "StringUtils.h"

#if FO_WINDOWS
#define WIN32_LEAN_AND_MEAN
#include <WinSock2.h>
#include <Windows.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif
#include "WinApiUndef.inc"

FO_BEGIN_NAMESPACE

#if FO_WINDOWS
using socket_buf_len_t = int32_t;
#else
using socket_buf_len_t = size_t;
#endif

constexpr socket_t INVALID_SOCKET_VALUE {static_cast<socket_t>(-1)};
constexpr int32_t SOCKET_ERROR_VALUE {static_cast<int32_t>(-1)};
#if FO_WINDOWS
// The SDK spells the command as an unsigned bit pattern, and ioctlsocket takes it as a signed one
constexpr long NON_BLOCKING_IO_COMMAND {static_cast<long>(FIONBIO)};
#endif

static void close_socket(socket_t sock) noexcept
{
    FO_TRACE_ZONE(Network);

#if FO_WINDOWS
    ::closesocket(sock);
#else
    ::close(sock);
#endif
}

static auto make_socket_holder(socket_t sock) -> unique_del_ptr<socket_t>
{
    auto socket_holder {safe_alloc::make_unique<socket_t>(sock)};
    return make_unique_del_ptr(socket_holder.release(), [](ptr<socket_t> p) {
        auto owned_socket {adopt_unique_ptr(p)};
        FO_VERIFY_AND_THROW(*owned_socket != INVALID_SOCKET_VALUE, "Socket handle is invalid");
        close_socket(*owned_socket);
    });
}

static auto wait_socket_ready(socket_t sock, bool check_read, bool check_write, timespan timeout) noexcept -> bool
{
    FO_TRACE_ZONE(Network);

    fd_set read_set {};
    fd_set write_set {};
    nptr<fd_set> read_ptr {nullptr};
    nptr<fd_set> write_ptr {nullptr};

    if (check_read) {
        FD_ZERO(&read_set);
        FD_SET(sock, &read_set);
        read_ptr = &read_set;
    }

    if (check_write) {
        FD_ZERO(&write_set);
        FD_SET(sock, &write_set);
        write_ptr = &write_set;
    }

    auto timeout_ms {std::max<int64_t>(timeout.milliseconds(), 0)};

    timeval timeout_tv {};
    timeout_tv.tv_sec = numeric_cast<decltype(timeout_tv.tv_sec)>(timeout_ms / 1000);
    timeout_tv.tv_usec = numeric_cast<decltype(timeout_tv.tv_usec)>((timeout_ms % 1000) * 1000);

#if FO_WINDOWS
    int32_t select_result {::select(0, read_ptr.get(), write_ptr.get(), nullptr, &timeout_tv)};
#else
    int32_t select_result {::select(numeric_cast<int32_t>(sock) + 1, read_ptr.get(), write_ptr.get(), nullptr, &timeout_tv)};
#endif

    if (select_result <= 0) {
        return false;
    }

    return (read_ptr && FD_ISSET(sock, &read_set)) || (write_ptr && FD_ISSET(sock, &write_set));
}

auto net_sockets::startup() noexcept -> bool
{
    FO_TRACE_ZONE(Network);

#if FO_WINDOWS
    WSADATA wsa {};
    return ::WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
#else
    return true;
#endif
}

auto net_sockets::resolve_ipv4(string_view host) noexcept -> optional<uint32_t>
{
    FO_TRACE_ZONE(Network);

    if (host.empty() || host == "0.0.0.0" || host == "*") {
        return numeric_cast<uint32_t>(htonl(INADDR_ANY));
    }

    if (host == "127.0.0.1" || host == "localhost") {
        return numeric_cast<uint32_t>(htonl(INADDR_LOOPBACK));
    }

    string host_name {string(host)};
    auto host_name_cstr {make_ptr(host_name.c_str())};
    uint32_t addr {numeric_cast<uint32_t>(::inet_addr(host_name_cstr.get()))};

    if (addr != INADDR_NONE) {
        return addr;
    }

    static std::mutex gethostbyname_locker {};
    std::scoped_lock locker {gethostbyname_locker};

    auto h {make_nptr(::gethostbyname(host_name_cstr.get()))}; // NOLINT(concurrency-mt-unsafe)

    if (!h) {
        return std::nullopt;
    }

    nptr<const char> resolved_addr {h->h_addr};

    if (!resolved_addr || h->h_length < numeric_cast<int32_t>(sizeof(addr))) {
        return std::nullopt;
    }

    memory::copy(&addr, resolved_addr, sizeof(addr));
    return addr;
}

auto net_sockets::ipv4_to_string(uint32_t addr_net_order) noexcept -> string
{
    uint32_t addr_host_order {numeric_cast<uint32_t>(ntohl(addr_net_order))};

    return strex("{}.{}.{}.{}", //
        numeric_cast<uint8_t>((addr_host_order >> 24) & 0xFF), //
        numeric_cast<uint8_t>((addr_host_order >> 16) & 0xFF), //
        numeric_cast<uint8_t>((addr_host_order >> 8) & 0xFF), //
        numeric_cast<uint8_t>(addr_host_order & 0xFF))
        .str();
}

auto net_sockets::host_to_net_u16(uint16_t value) noexcept -> uint16_t
{
    return htons(value);
}

auto net_sockets::last_recv_was_would_block() noexcept -> bool
{
#if FO_WINDOWS
    return ::WSAGetLastError() == WSAEWOULDBLOCK;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK;
#endif
}

auto net_sockets::error_text(const std::error_code& error) noexcept -> string
{
    string_view description {};

#if FO_WINDOWS
    switch (error.value()) {
    case WSAEACCES:
        description = "Permission denied";
        break;
    case WSAEADDRINUSE:
        description = "Address already in use";
        break;
    case WSAEADDRNOTAVAIL:
        description = "Address not available";
        break;
    case WSAECONNABORTED:
        description = "Connection aborted";
        break;
    case WSAECONNREFUSED:
        description = "Connection refused";
        break;
    case WSAECONNRESET:
        description = "Connection reset";
        break;
    case WSAEHOSTUNREACH:
        description = "Host unreachable";
        break;
    case WSAENETDOWN:
        description = "Network is down";
        break;
    case WSAENETUNREACH:
        description = "Network unreachable";
        break;
    case WSAENOTCONN:
        description = "Socket is not connected";
        break;
    case WSAETIMEDOUT:
        description = "Operation timed out";
        break;
    case WSAEWOULDBLOCK:
        description = "Operation would block";
        break;
    default:
        break;
    }
#endif

    if (description.empty()) {
        auto condition {error.default_error_condition()};

        if (condition == std::errc::permission_denied) {
            description = "Permission denied";
        }
        else if (condition == std::errc::address_in_use) {
            description = "Address already in use";
        }
        else if (condition == std::errc::address_not_available) {
            description = "Address not available";
        }
        else if (condition == std::errc::connection_aborted) {
            description = "Connection aborted";
        }
        else if (condition == std::errc::connection_refused) {
            description = "Connection refused";
        }
        else if (condition == std::errc::connection_reset) {
            description = "Connection reset";
        }
        else if (condition == std::errc::host_unreachable) {
            description = "Host unreachable";
        }
        else if (condition == std::errc::network_down) {
            description = "Network is down";
        }
        else if (condition == std::errc::network_unreachable) {
            description = "Network unreachable";
        }
        else if (condition == std::errc::not_connected) {
            description = "Socket is not connected";
        }
        else if (condition == std::errc::operation_canceled) {
            description = "Operation canceled";
        }
        else if (condition == std::errc::timed_out) {
            description = "Operation timed out";
        }
        else if (condition == std::errc::operation_would_block) {
            description = "Operation would block";
        }
    }

    string_view category {error.category().name()};
    return description.empty() ? strex("Network error ({}:{})", category, error.value()) : strex("{} ({}:{})", description, category, error.value());
}

auto net_sockets::last_error_text() noexcept -> string
{
#if FO_WINDOWS
    return error_text(std::error_code {::WSAGetLastError(), std::system_category()});
#else
    return error_text(std::error_code {errno, std::system_category()});
#endif
}

tcp_socket::tcp_socket(socket_t sock) noexcept :
    _sock {make_socket_holder(sock)}
{
}

auto tcp_socket::connect(string_view host, uint16_t port) noexcept -> bool
{
    FO_TRACE_ZONE(Network);

    close();

    socket_t sock {::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)};

    if (sock == INVALID_SOCKET_VALUE) {
        return false;
    }

    sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);

    auto resolved {net_sockets::resolve_ipv4(host)};

    if (!resolved.has_value()) {
        close_socket(sock);
        return false;
    }

    addr.sin_addr.s_addr = *resolved;
    auto addr_ptr {make_ptr(&addr).reinterpret_as<const sockaddr>()};

    if (::connect(sock, addr_ptr.get(), sizeof(addr)) == SOCKET_ERROR_VALUE) {
        close_socket(sock);
        return false;
    }

    _sock = make_socket_holder(sock);

    return true;
}

auto tcp_socket::connect_async(string_view host, uint16_t port) noexcept -> bool
{
    FO_TRACE_ZONE(Network);

    close();

    socket_t sock {::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)};

    if (sock == INVALID_SOCKET_VALUE) {
        return false;
    }

    sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);

    auto resolved {net_sockets::resolve_ipv4(host)};

    if (!resolved.has_value()) {
        close_socket(sock);
        return false;
    }

    addr.sin_addr.s_addr = *resolved;

    // Switch to non-blocking before kicking off connect so we can return immediately on EWOULDBLOCK/EINPROGRESS
#if FO_WINDOWS
    u_long mode {1};

    if (::ioctlsocket(sock, NON_BLOCKING_IO_COMMAND, &mode) != 0) {
        close_socket(sock);
        return false;
    }
#else
    int32_t flags {::fcntl(sock, F_GETFL, 0)};

    if (flags < 0 || ::fcntl(sock, F_SETFL, flags | O_NONBLOCK) != 0) {
        close_socket(sock);
        return false;
    }
#endif

    auto addr_ptr {make_ptr(&addr).reinterpret_as<const sockaddr>()};
    int32_t r {::connect(sock, addr_ptr.get(), sizeof(addr))};

    if (r == SOCKET_ERROR_VALUE) {
#if FO_WINDOWS
        if (::WSAGetLastError() != WSAEWOULDBLOCK) {
            close_socket(sock);
            return false;
        }
#else
        if (errno != EINPROGRESS) {
            close_socket(sock);
            return false;
        }
#endif
    }

    _sock = make_socket_holder(sock);

    return true;
}

auto tcp_socket::can_read(timespan timeout) const noexcept -> bool
{
    if (!is_valid()) {
        return false;
    }

    return wait_socket_ready(*_sock, true, false, timeout);
}

auto tcp_socket::can_write(timespan timeout) const noexcept -> bool
{
    if (!is_valid()) {
        return false;
    }

    return wait_socket_ready(*_sock, false, true, timeout);
}

auto tcp_socket::set_nodelay(bool enabled) noexcept -> bool
{
    if (!is_valid()) {
        return false;
    }

    int32_t optval {enabled ? 1 : 0};
    auto optval_data {make_ptr(&optval).reinterpret_as<const char>()};

    return ::setsockopt(*_sock, IPPROTO_TCP, TCP_NODELAY, optval_data.get(), sizeof(optval)) == 0;
}

auto tcp_socket::set_nonblocking(bool enabled) noexcept -> bool
{
    if (!is_valid()) {
        return false;
    }

#if FO_WINDOWS
    u_long mode {enabled ? 1u : 0u};

    return ::ioctlsocket(*_sock, NON_BLOCKING_IO_COMMAND, &mode) == 0;
#else
    int32_t flags {::fcntl(*_sock, F_GETFL, 0)};

    if (flags < 0) {
        return false;
    }

    int32_t new_flags {enabled ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK)};

    return ::fcntl(*_sock, F_SETFL, new_flags) == 0;
#endif
}

auto tcp_socket::peek_socket_error() const noexcept -> int32_t
{
    if (!is_valid()) {
        return -1;
    }

    int32_t error {0};
#if FO_WINDOWS
    int32_t len {sizeof(error)};
#else
    socklen_t len {sizeof(error)};
#endif

    auto error_data {make_ptr(&error).reinterpret_as<char>()};

    if (::getsockopt(*_sock, SOL_SOCKET, SO_ERROR, error_data.get(), &len) != 0) {
        return -1;
    }

    return error;
}

auto tcp_socket::send(const_span<uint8_t> data) const noexcept -> int32_t
{
    FO_TRACE_ZONE(Network);

    if (!is_valid() || data.empty()) {
        return 0;
    }

    return numeric_cast<int32_t>(::send(*_sock, make_ptr(data.data()).reinterpret_as<const char>().get(), numeric_cast<socket_buf_len_t>(data.size()), 0));
}

auto tcp_socket::receive(span<uint8_t> data) const noexcept -> int32_t
{
    FO_TRACE_ZONE(Network);

    if (!is_valid() || data.empty()) {
        return 0;
    }

    return numeric_cast<int32_t>(::recv(*_sock, make_ptr(data.data()).reinterpret_as<char>().get(), numeric_cast<socket_buf_len_t>(data.size()), 0));
}

void tcp_socket::close() noexcept
{
    _sock.reset();
}

auto tcp_server::listen(string_view bind_host, uint16_t port, int32_t backlog, bool reuse_addr) noexcept -> bool
{
    FO_TRACE_ZONE(Network);

    close();

    socket_t sock {::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)};

    if (sock == INVALID_SOCKET_VALUE) {
        return false;
    }

    // POSIX keeps the port of a recently closed connection in TIME_WAIT; on Windows the same option would
    // let another socket share the port, and rebinding over TIME_WAIT already works there
#if !FO_WINDOWS && !FO_WEB
    if (reuse_addr) {
        constexpr int32_t opt {1};
        auto opt_data {make_ptr(&opt).reinterpret_as<const char>()};

        if (::setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, opt_data.get(), sizeof(opt)) == SOCKET_ERROR_VALUE) {
            close_socket(sock);
            return false;
        }
    }
#else
    ignore_unused(reuse_addr);
#endif

    sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);

    auto resolved {net_sockets::resolve_ipv4(bind_host)};

    if (!resolved.has_value()) {
        close_socket(sock);
        return false;
    }

    addr.sin_addr.s_addr = *resolved;

    auto addr_ptr {make_ptr(&addr).reinterpret_as<const sockaddr>()};

    if (::bind(sock, addr_ptr.get(), sizeof(addr)) == SOCKET_ERROR_VALUE) {
        close_socket(sock);
        return false;
    }

    if (::listen(sock, backlog > 0 ? backlog : 1) == SOCKET_ERROR_VALUE) {
        close_socket(sock);
        return false;
    }

    _listen_sock = make_socket_holder(sock);

    return true;
}

auto tcp_server::local_port() const noexcept -> uint16_t
{
    if (!is_valid()) {
        return 0;
    }

    sockaddr_in addr {};
#if FO_WINDOWS
    int32_t addr_len {sizeof(addr)};
#else
    socklen_t addr_len {sizeof(addr)};
#endif
    auto addr_len_ptr {make_ptr(&addr_len)};
    auto addr_ptr {make_ptr(&addr).reinterpret_as<sockaddr>()};

    if (::getsockname(*_listen_sock, addr_ptr.get(), addr_len_ptr.get()) == SOCKET_ERROR_VALUE) {
        return 0;
    }

    return ntohs(addr.sin_port);
}

auto tcp_server::can_accept(timespan timeout) const noexcept -> bool
{
    if (!is_valid()) {
        return false;
    }

    return wait_socket_ready(*_listen_sock, true, false, timeout);
}

auto tcp_server::accept() noexcept -> tcp_socket
{
    FO_TRACE_ZONE(Network);

    if (!is_valid()) {
        return {};
    }

    sockaddr_in addr {};
#if FO_WINDOWS
    int32_t addr_len {sizeof(addr)};
#else
    socklen_t addr_len {sizeof(addr)};
#endif
    auto addr_len_ptr {make_ptr(&addr_len)};
    auto addr_ptr {make_ptr(&addr).reinterpret_as<sockaddr>()};
    socket_t client_sock {::accept(*_listen_sock, addr_ptr.get(), addr_len_ptr.get())};

    if (client_sock == INVALID_SOCKET_VALUE) {
        return {};
    }

    return tcp_socket {client_sock};
}

void tcp_server::close() noexcept
{
    _listen_sock.reset();
}

auto udp_socket::bind(string_view bind_host, uint16_t port, bool reuse_addr) noexcept -> bool
{
    FO_TRACE_ZONE(Network);

    close();

    socket_t sock {::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)};

    if (sock == INVALID_SOCKET_VALUE) {
        return false;
    }

#if !FO_WEB
    if (reuse_addr) {
        constexpr int32_t opt {1};
        auto opt_data {make_ptr(&opt).reinterpret_as<const char>()};

        if (::setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, opt_data.get(), sizeof(opt)) == SOCKET_ERROR_VALUE) {
            close_socket(sock);
            return false;
        }
    }
#else
    ignore_unused(reuse_addr);
#endif

    sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);

    auto resolved {net_sockets::resolve_ipv4(bind_host)};

    if (!resolved.has_value()) {
        close_socket(sock);
        return false;
    }

    addr.sin_addr.s_addr = *resolved;

    auto addr_ptr {make_ptr(&addr).reinterpret_as<const sockaddr>()};

    if (::bind(sock, addr_ptr.get(), sizeof(addr)) == SOCKET_ERROR_VALUE) {
        close_socket(sock);
        return false;
    }

    _sock = make_socket_holder(sock);

    return true;
}

auto udp_socket::can_read(timespan timeout) const noexcept -> bool
{
    if (!is_valid()) {
        return false;
    }

    return wait_socket_ready(*_sock, true, false, timeout);
}

auto udp_socket::can_write(timespan timeout) const noexcept -> bool
{
    if (!is_valid()) {
        return false;
    }

    return wait_socket_ready(*_sock, false, true, timeout);
}

auto udp_socket::set_broadcast(bool enabled) noexcept -> bool
{
    if (!is_valid()) {
        return false;
    }

#if !FO_WEB
    int32_t opt {enabled ? 1 : 0};
    auto opt_data {make_ptr(&opt).reinterpret_as<const char>()};
    return ::setsockopt(*_sock, SOL_SOCKET, SO_BROADCAST, opt_data.get(), sizeof(opt)) != SOCKET_ERROR_VALUE;
#else
    ignore_unused(enabled);
    return false;
#endif
}

auto udp_socket::set_buffer_size(size_t size) noexcept -> bool
{
    if (!is_valid()) {
        return false;
    }

#if !FO_WEB
    int32_t opt {numeric_cast<int32_t>(std::min(size, numeric_cast<size_t>(std::numeric_limits<int32_t>::max())))};
    auto opt_data {make_ptr(&opt).reinterpret_as<const char>()};
    bool receive_set {::setsockopt(*_sock, SOL_SOCKET, SO_RCVBUF, opt_data.get(), sizeof(opt)) != SOCKET_ERROR_VALUE};
    bool send_set {::setsockopt(*_sock, SOL_SOCKET, SO_SNDBUF, opt_data.get(), sizeof(opt)) != SOCKET_ERROR_VALUE};
    return receive_set && send_set;
#else
    ignore_unused(size);
    return false;
#endif
}

auto udp_socket::send_to(string_view host, uint16_t port, const_span<uint8_t> data) const noexcept -> int32_t
{
    FO_TRACE_ZONE(Network);

    if (!is_valid() || data.empty()) {
        return 0;
    }

    sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);

    auto resolved {net_sockets::resolve_ipv4(host)};

    if (!resolved.has_value()) {
        return 0;
    }

    addr.sin_addr.s_addr = *resolved;

    auto addr_ptr {make_ptr(&addr).reinterpret_as<const sockaddr>()};
    return numeric_cast<int32_t>(::sendto(*_sock, make_ptr(data.data()).reinterpret_as<const char>().get(), numeric_cast<socket_buf_len_t>(data.size()), 0, addr_ptr.get(), sizeof(addr)));
}

auto udp_socket::receive_from(span<uint8_t> data, string& out_host, uint16_t& out_port) const noexcept -> int32_t
{
    FO_TRACE_ZONE(Network);

    out_host.clear();
    out_port = 0;

    if (!is_valid() || data.empty()) {
        return 0;
    }

    sockaddr_in addr {};
#if FO_WINDOWS
    int32_t addr_len {sizeof(addr)};
#else
    socklen_t addr_len {sizeof(addr)};
#endif
    auto addr_len_ptr {make_ptr(&addr_len)};
    auto addr_ptr {make_ptr(&addr).reinterpret_as<sockaddr>()};
    int32_t result {numeric_cast<int32_t>(::recvfrom(*_sock, make_ptr(data.data()).reinterpret_as<char>().get(), numeric_cast<socket_buf_len_t>(data.size()), 0, addr_ptr.get(), addr_len_ptr.get()))};

    if (result <= 0) {
        return result;
    }

    uint32_t ip {ntohl(addr.sin_addr.s_addr)};
    out_host = strex("{}.{}.{}.{}", (ip >> 24U) & 0xFFU, (ip >> 16U) & 0xFFU, (ip >> 8U) & 0xFFU, ip & 0xFFU);
    out_port = ntohs(addr.sin_port);
    return result;
}

void udp_socket::close() noexcept
{
    _sock.reset();
}

FO_END_NAMESPACE
