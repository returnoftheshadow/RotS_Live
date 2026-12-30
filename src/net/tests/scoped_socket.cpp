#include "scoped_socket.h"

namespace socket_test_support {

ScopedSocket::ScopedSocket(SocketType socket_handle)
    : m_handle(socket_handle)
{
}

ScopedSocket::~ScopedSocket()
{
    if (is_valid()) {
        rots_net::close_socket(m_handle);
    }
}

} // namespace socket_test_support
