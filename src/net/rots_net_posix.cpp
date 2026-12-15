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

namespace rots_net {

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
