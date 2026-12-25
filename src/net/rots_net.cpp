// Platform-shared socket operations built on the platform socket headers.

#include "rots/net/rots_net.h"

#include <algorithm>
#include <limits>

namespace rots_net {

namespace {

    // Classifies whether a listener setup failure occurred at bind().
    enum class ListenerFailure {
        GENERAL,
        BIND
    };

    // Sets one int-valued socket option to 1. Winsock declares the value as const char*;
    // POSIX takes const void*, which the same pointer converts to.
    bool enable_socket_option(SocketType socket_handle, int level, int option_name)
    {
        const int enabled = 1;
        const char* const option_value = reinterpret_cast<const char*>(&enabled);
        const int result = setsockopt(socket_handle, level, option_name, option_value, sizeof(enabled));
        return result == 0;
    }

} // namespace

ListenerResult open_listener(std::uint32_t address, std::uint16_t port, int backlog)
{
    const SocketType listener = socket(AF_INET, SOCK_STREAM, 0);
    if (!is_valid_socket(listener)) {
        const int error = last_error();
        return { INVALID_SOCKET_HANDLE, "Init-socket", error };
    }

    const auto fail = [listener](const char* operation,
                          ListenerFailure failure = ListenerFailure::GENERAL) -> ListenerResult {
        const int error = last_error();
        close_socket(listener);
        const bool bind_failed = (failure == ListenerFailure::BIND);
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
    const char* const linger_value = reinterpret_cast<const char*>(&disabled);
    const int linger_result = setsockopt(listener, SOL_SOCKET, SO_LINGER, linger_value, sizeof(disabled));
    if (linger_result != 0) {
        return fail("setsockopt LINGER");
    }

    sockaddr_in endpoint {};
    endpoint.sin_family = AF_INET;
    endpoint.sin_port = htons(port);
    endpoint.sin_addr.s_addr = address;
    const sockaddr* const endpoint_address = reinterpret_cast<const sockaddr*>(&endpoint);
    const int bind_result = bind(listener, endpoint_address, sizeof(endpoint));
    if (bind_result != 0) {
        return fail("bind", ListenerFailure::BIND);
    }

    set_nonblocking(listener);
    const int listen_result = listen(listener, backlog);
    if (listen_result != 0) {
        return fail("listen");
    }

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

bool resolve_host_name(std::uint32_t ipv4_address_network_order, char* out_host_buffer,
    std::size_t host_buffer_length)
{
    if (out_host_buffer == nullptr || host_buffer_length == 0) {
        return false;
    }

    sockaddr_in address {};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = ipv4_address_network_order;

    // getnameinfo writes into the caller's buffer without shared static state, and NI_NAMEREQD
    // rejects nameless addresses instead of returning numeric strings.
    const std::size_t max_length = static_cast<std::size_t>(std::numeric_limits<socklen_t>::max());
    const std::size_t clamped_length = std::min(host_buffer_length, max_length);
    const socklen_t offered_length = static_cast<socklen_t>(clamped_length);
    const sockaddr* const socket_address = reinterpret_cast<const sockaddr*>(&address);
    const int lookup_result = getnameinfo(
        socket_address, sizeof(address), out_host_buffer, offered_length, nullptr, 0, NI_NAMEREQD);
    return lookup_result == 0;
}

} // namespace rots_net
