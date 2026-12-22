// The rots_net functions for Windows, which make their sockets' calls through Winsock and report
// errors through WSAGetLastError().

#include "rots/net/rots_net.h"

#if !defined(PREDEF_PLATFORM_WINDOWS)
#error "rots_net_winsock.cpp is built only for Windows; see src/CMakeLists.txt"
#endif

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace rots_net {

namespace {

    // recv and send take an int length; a longer request moves INT_MAX bytes and the caller's
    // loop sends the rest.
    int winsock_length(size_t length)
    {
        const size_t max_length = static_cast<size_t>(std::numeric_limits<int>::max());
        return static_cast<int>(std::min(length, max_length));
    }

} // namespace

int startup()
{
    WSADATA winsock_data;
    // WSAStartup returns its error code; WSAGetLastError and WSASetLastError both need Winsock
    // to have started, so the code goes straight back to the caller.
    return WSAStartup(MAKEWORD(2, 2), &winsock_data);
}

void shutdown()
{
    WSACleanup();
}

int close_socket(SocketType socket_handle)
{
    return ::closesocket(socket_handle);
}

void set_nonblocking(SocketType socket_handle)
{
    u_long nonblocking_mode = 1;
    if (ioctlsocket(socket_handle, FIONBIO, &nonblocking_mode) != 0) {
        fprintf(stderr, "Fatal error making socket %llu nonblocking: Winsock error %d\n",
            static_cast<unsigned long long>(socket_handle), WSAGetLastError());
        exit(1);
    }
}

ssize_type read_socket(SocketType socket_handle, void* out_buffer, size_t length)
{
    const int request_length = winsock_length(length);
    return ::recv(socket_handle, static_cast<char*>(out_buffer), request_length, 0);
}

ssize_type write_socket(SocketType socket_handle, const void* buffer, size_t length)
{
    const int request_length = winsock_length(length);
    return ::send(socket_handle, static_cast<const char*>(buffer), request_length, 0);
}

bool read_connection_quality(SocketType, ConnectionQuality* out_quality)
{
    if (out_quality != nullptr) {
        *out_quality = ConnectionQuality {};
    }
    return false;
}

int last_error()
{
    return WSAGetLastError();
}

bool error_is_would_block(int error_code)
{
    return error_code == WSAEWOULDBLOCK;
}

bool error_is_interrupted(int error_code)
{
    return error_code == WSAEINTR;
}

} // namespace rots_net
