// The rots_net functions for POSIX platforms, Linux and Apple, which make their sockets'
// calls through libc and report errors in errno.

#include "rots/net/rots_net.h"

#if !defined(PREDEF_PLATFORM_POSIX)
#error "rots_net_posix.cpp is built only for POSIX platforms; see src/CMakeLists.txt"
#endif

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <unistd.h>

#if defined(__linux__)
#include <cstddef>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#endif

namespace rots_net {

#if defined(__linux__)
namespace {

    // Reads one end's IPv4 address via getsockname or getpeername; returns false for non-IPv4 sockets.
    template <typename ReadAddress>
    bool read_ipv4_address(ReadAddress read_address, SocketType socket_handle, in_addr_t* out_address)
    {
        sockaddr_in address = { };
        socklen_t address_length = sizeof(address);
        const int result = read_address(socket_handle, reinterpret_cast<sockaddr*>(&address), &address_length);
        if (result != 0 || address.sin_family != AF_INET) {
            return false;
        }

        *out_address = address.sin_addr.s_addr;
        return true;
    }

} // namespace
#endif

int startup()
{
    return 0;
}

void shutdown()
{
}

int close_socket(SocketType socket_handle)
{
    return ::close(socket_handle);
}

void set_nonblocking(SocketType socket_handle)
{
    const int flags = fcntl(socket_handle, F_GETFL, 0);
    if (flags < 0) {
        std::perror("Fatal error making socket nonblocking");
        std::exit(1);
    }

    const int set_result = fcntl(socket_handle, F_SETFL, flags | O_NONBLOCK);
    if (set_result < 0) {
        std::perror("Fatal error making socket nonblocking");
        std::exit(1);
    }
}

ssize_type read_socket(SocketType socket_handle, void* out_buffer, std::size_t length)
{
    return ::read(socket_handle, out_buffer, length);
}

ssize_type write_socket(SocketType socket_handle, const void* buffer, std::size_t length)
{
    return ::write(socket_handle, buffer, length);
}

bool read_connection_quality(SocketType socket_handle, ConnectionQuality* out_quality)
{
    if (out_quality == nullptr) {
        return false;
    }
    *out_quality = ConnectionQuality {};

#if defined(__linux__)
    in_addr_t own_address = 0;
    const bool read_own = read_ipv4_address(getsockname, socket_handle, &own_address);
    if (!read_own) {
        return false;
    }

    in_addr_t peer_address = 0;
    const bool read_peer = read_ipv4_address(getpeername, socket_handle, &peer_address);
    if (!read_peer) {
        return false;
    }

    // Older kernels may populate a shorter tcp_info prefix and report the written length.
    tcp_info info = {};
    socklen_t info_length = sizeof(info);
    constexpr std::size_t NEEDED_LENGTH = offsetof(tcp_info, tcpi_total_retrans) + sizeof(info.tcpi_total_retrans);
    const int option_result = getsockopt(socket_handle, IPPROTO_TCP, TCP_INFO, &info, &info_length);
    if (option_result != 0 || info_length < NEEDED_LENGTH) {
        return false;
    }

    out_quality->round_trip_us = info.tcpi_rtt;
    out_quality->total_resent = info.tcpi_total_retrans;
    // 127.x.x.x and connections matching our own bound address are always local to this machine.
    const std::uint32_t peer_host_order = ntohl(peer_address);
    out_quality->same_machine = (own_address == peer_address) || ((peer_host_order >> 24) == 127);
    return true;
#else
    (void)socket_handle;
    return false;
#endif
}

int last_error()
{
    return errno;
}

bool error_is_would_block(int error_code)
{
    // POSIX lets EAGAIN and EWOULDBLOCK be distinct values; either means "try again later".
    return error_code == EWOULDBLOCK || error_code == EAGAIN;
}

bool error_is_interrupted(int error_code)
{
    return error_code == EINTR;
}

} // namespace rots_net
