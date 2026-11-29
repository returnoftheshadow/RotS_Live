// The rots_net functions for Windows, which make their sockets' calls through Winsock and report
// errors through WSAGetLastError().

#include "rots_net.h"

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

bool startup()
{
    WSADATA winsock_data;
    const int startup_result = WSAStartup(MAKEWORD(2, 2), &winsock_data);
    if (startup_result != 0) {
        // WSAStartup reports its error as the return value; WSAGetLastError needs Winsock.
        WSASetLastError(startup_result);
        return false;
    }
    return true;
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
    return ::recv(socket_handle, static_cast<char*>(out_buffer), winsock_length(length), 0);
}

ssize_type write_socket(SocketType socket_handle, const void* buffer, size_t length)
{
    return ::send(socket_handle, static_cast<const char*>(buffer), winsock_length(length), 0);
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
