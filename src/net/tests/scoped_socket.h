#pragma once

#include "rots/net/rots_net.h"

namespace socket_test_support {

// Owns one socket handle and closes it when destroyed, so a test that stops at a failed ASSERT
// still closes the sockets it opened.
class ScopedSocket {
public:
    // Takes ownership of socket_handle, which may be INVALID_SOCKET_HANDLE.
    explicit ScopedSocket(SocketType socket_handle);
    // Closes the owned socket handle if it is valid.
    ~ScopedSocket();

    ScopedSocket(const ScopedSocket&) = delete;
    ScopedSocket& operator=(const ScopedSocket&) = delete;

    // The owned handle; INVALID_SOCKET_HANDLE when there is none.
    SocketType get() const { return m_handle; }

    // True while the socket owns a handle other than INVALID_SOCKET_HANDLE.
    bool is_valid() const { return rots_net::is_valid_socket(m_handle); }

private:
    // The handle closed on destruction; INVALID_SOCKET_HANDLE when there is nothing to close.
    const SocketType m_handle;
};

} // namespace socket_test_support
