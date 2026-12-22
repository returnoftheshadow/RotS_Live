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

// Reads one end's IPv4 address (getsockname or getpeername); false for any other kind of socket.
template <typename ReadAddress>
bool read_ipv4_address(ReadAddress read_address, SocketType socket_handle, in_addr_t* out_address)
{
    sockaddr_in address = {};
    socklen_t address_length = sizeof(address);
    if (read_address(socket_handle, reinterpret_cast<sockaddr*>(&address), &address_length) != 0
        || address.sin_family != AF_INET) {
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
    if (flags < 0 || fcntl(socket_handle, F_SETFL, flags | O_NONBLOCK) < 0) {
        perror("Fatal error making socket nonblocking");
        exit(1);
    }
}

ssize_type read_socket(SocketType socket_handle, void* out_buffer, size_t length)
{
    return ::read(socket_handle, out_buffer, length);
}

ssize_type write_socket(SocketType socket_handle, const void* buffer, size_t length)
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
    in_addr_t peer_address = 0;
    if (!read_ipv4_address(getsockname, socket_handle, &own_address)
        || !read_ipv4_address(getpeername, socket_handle, &peer_address)) {
        return false;
    }

    // An older kernel fills in less of the structure and says how much.
    tcp_info info = {};
    socklen_t info_length = sizeof(info);
    constexpr size_t NEEDED_LENGTH = offsetof(tcp_info, tcpi_total_retrans) + sizeof(info.tcpi_total_retrans);
    if (getsockopt(socket_handle, IPPROTO_TCP, TCP_INFO, &info, &info_length) != 0
        || info_length < NEEDED_LENGTH) {
        return false;
    }

    out_quality->round_trip_us = info.tcpi_rtt;
    out_quality->total_resent = info.tcpi_total_retrans;
    // 127.x.x.x is always this machine; so is a peer with this end's own address.
    out_quality->same_machine = own_address == peer_address || (ntohl(peer_address) >> 24) == 127;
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
