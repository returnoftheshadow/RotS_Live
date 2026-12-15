// The rots_net functions every platform implements the same way. rots_platform.h, through
// rots_net.h, includes each platform's socket headers.

#include "rots/net/rots_net.h"

#include <algorithm>
#include <limits>

namespace rots_net {

namespace {

    // Sets one int-valued socket option to 1. Winsock declares the value as const char*;
    // POSIX takes const void*, which the same pointer converts to.
    bool enable_socket_option(SocketType socket_handle, int level, int option_name)
    {
        const int enabled = 1;
        const char* option_value = reinterpret_cast<const char*>(&enabled);
        return setsockopt(socket_handle, level, option_name, option_value, sizeof(enabled)) == 0;
    }

} // namespace

ListenerResult open_listener(std::uint32_t address, std::uint16_t port, int backlog)
{
    const SocketType listener = socket(AF_INET, SOCK_STREAM, 0);
    if (!is_valid_socket(listener)) {
        return { INVALID_SOCKET_HANDLE, "Init-socket", last_error() };
    }
    const auto fail = [listener](const char* operation, bool bind_failed = false) {
        const int error = last_error();
        close_socket(listener);
        return ListenerResult { INVALID_SOCKET_HANDLE, operation, error, bind_failed };
    };
#if defined(PREDEF_PLATFORM_WINDOWS)
    // Winsock's SO_REUSEADDR would allow another listener on an occupied port.
    if (!enable_socket_option(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE)) {
        return fail("setsockopt EXCLUSIVEADDRUSE");
    }
#else
    if (!enable_socket_option(listener, SOL_SOCKET, SO_REUSEADDR)) {
        return fail("setsockopt REUSEADDR");
    }
#endif
    const linger disabled {};
    if (setsockopt(listener, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&disabled), sizeof(disabled)) != 0) {
        return fail("setsockopt LINGER");
    }
    sockaddr_in endpoint {};
    endpoint.sin_family = AF_INET;
    endpoint.sin_port = htons(port);
    endpoint.sin_addr.s_addr = address;
    if (bind(listener, reinterpret_cast<const sockaddr*>(&endpoint), sizeof(endpoint)) != 0) {
        return fail("bind", true);
    }
    set_nonblocking(listener);
#if defined(PREDEF_PLATFORM_WINDOWS)
    if (listen(listener, backlog) != 0) {
        return fail("listen");
    }
#else
    // Preserve the deployed startup policy until the host failure path changes separately.
    (void)listen(listener, backlog);
#endif
    return { listener };
}

SocketType accept(SocketType listener)
{
    return ::accept(listener, nullptr, nullptr);
}

bool set_tcp_nodelay(SocketType socket_handle)
{
    return enable_socket_option(socket_handle, IPPROTO_TCP, TCP_NODELAY);
}

bool set_keepalive(SocketType socket_handle)
{
    return enable_socket_option(socket_handle, SOL_SOCKET, SO_KEEPALIVE);
}

bool resolve_host_name(uint32_t ipv4_address_network_order, char* out_host_buffer,
    size_t host_buffer_length)
{
    if (out_host_buffer == nullptr || host_buffer_length == 0) {
        return false;
    }

    sockaddr_in address {};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = ipv4_address_network_order;

    // getnameinfo writes into the caller's buffer, where gethostbyaddr returns a shared static
    // result. NI_NAMEREQD makes a nameless address a failure instead of returning its numeric
    // form. A buffer longer than socklen_t can describe is still offered only that much.
    const size_t max_length = static_cast<size_t>(std::numeric_limits<socklen_t>::max());
    const socklen_t offered_length = static_cast<socklen_t>(std::min(host_buffer_length, max_length));
    const int lookup_result = getnameinfo(reinterpret_cast<const sockaddr*>(&address),
        sizeof(address), out_host_buffer, offered_length, nullptr, 0, NI_NAMEREQD);
    return lookup_result == 0;
}

} // namespace rots_net
