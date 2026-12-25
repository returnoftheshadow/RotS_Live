#pragma once

// Portable listener setup and socket operations over POSIX BSD sockets and Winsock.

#include "rots/net/rots_platform.h"

#include <cstddef>
#include <cstdint>

#if defined(PREDEF_PLATFORM_POSIX)
#include <sys/types.h>
#endif

namespace rots_net {

// Signed byte count returned by read_socket and write_socket: bytes moved, 0 on EOF, or -1 on error.
#if defined(PREDEF_PLATFORM_WINDOWS)
using ssize_type = SSIZE_T;
#else
using ssize_type = ssize_t;
#endif

// Sentinel handle representing "no socket" (-1 on POSIX, INVALID_SOCKET on Windows).
#if defined(PREDEF_PLATFORM_WINDOWS)
inline constexpr SocketType INVALID_SOCKET_HANDLE = INVALID_SOCKET;
#else
inline constexpr SocketType INVALID_SOCKET_HANDLE = -1;
#endif

// Returns true for any handle other than INVALID_SOCKET_HANDLE, including 0. Use this in place
// of a `< 0` test, which can never be true for Windows' unsigned handles.
constexpr bool is_valid_socket(SocketType socket_handle)
{
    return socket_handle != INVALID_SOCKET_HANDLE;
}

// Prepares the process for socket calls; call once before the first socket operation.
// Returns 0 on success, or the platform error code on failure (last_error() is unavailable then).
[[nodiscard]] int startup();

// Releases socket library state acquired by startup(); call once per successful startup() after
// the last socket call.
void shutdown();

// Closes socket_handle. Returns 0 on success, or -1 with last_error() set. Every close of a
// game socket goes through here, since Windows cannot close() a socket.
int close_socket(SocketType socket_handle);

// Switches socket_handle to nonblocking I/O. Reports to stderr and exits with status 1 on failure.
void set_nonblocking(SocketType socket_handle);

// Result of open_listener(): either a caller-owned listener socket or failure diagnostics.
struct ListenerResult {
    // Caller-owned listener socket on success, or INVALID_SOCKET_HANDLE on failure.
    SocketType handle = INVALID_SOCKET_HANDLE;
    // Static label of the failing socket step on failure, or nullptr on success.
    const char* operation = nullptr;
    // Platform error code captured immediately from the failing step, or 0 on success.
    int error = 0;
    // True when failure occurred at bind() (for example, a port conflict).
    bool bind_failed = false;
};

// Opens a nonblocking IPv4 TCP listener with linger disabled for network-order address and
// host-order port. Allows address reuse on POSIX and requests exclusive port ownership on Windows.
// Exits the process if nonblocking mode fails; on other failures closes any opened socket and
// returns the failing operation and its captured error.
[[nodiscard]] ListenerResult open_listener(std::uint32_t address, std::uint16_t port, int backlog);

// Accepts one pending client connection on listener. Returns a caller-owned client socket, or
// INVALID_SOCKET_HANDLE with last_error() set.
[[nodiscard]] SocketType accept(SocketType listener);

// Enables TCP_NODELAY so small writes are sent immediately. Returns false with last_error() set
// when the option cannot be enabled.
bool set_tcp_nodelay(SocketType socket_handle);

// Enables SO_KEEPALIVE to probe silent peers. Returns false with last_error() set when the option
// cannot be enabled.
bool set_keepalive(SocketType socket_handle);

// TCP connection quality metrics already tracked by the operating system.
struct ConnectionQuality {
    // Smoothed round-trip time to the peer, in microseconds.
    std::uint32_t round_trip_us = 0;
    // Total packets retransmitted since the connection opened.
    std::uint32_t total_resent = 0;
    // True when the peer resides on the same machine.
    bool same_machine = false;
};

// Reads TCP quality metrics into *out_quality without sending traffic to the peer. Returns false
// and zeroes *out_quality when socket_handle is not an open TCP connection, when out_quality is
// null, or on platforms that do not expose these metrics.
bool read_connection_quality(SocketType socket_handle, ConnectionQuality* out_quality);

// Reads up to length bytes into out_buffer. Returns bytes read, 0 on peer close, or -1 with
// last_error() set. May read fewer than length bytes (capped at INT_MAX per call on Windows).
ssize_type read_socket(SocketType socket_handle, void* out_buffer, std::size_t length);

// Writes up to length bytes from buffer. Returns bytes written, or -1 with last_error() set.
// May write fewer than length bytes (capped at INT_MAX per call on Windows).
ssize_type write_socket(SocketType socket_handle, const void* buffer, std::size_t length);

// Returns the thread-local error code of the most recent failed socket call; read it immediately
// after the failure before any other call can overwrite it.
int last_error();

// Returns true when error_code indicates a nonblocking operation would block.
bool error_is_would_block(int error_code);

// Returns true when error_code indicates a signal interrupted the call and it may be retried.
bool error_is_interrupted(int error_code);

// Resolves the host name of an IPv4 address in network byte order into out_host_buffer (null-
// terminated) and returns true on success. Returns false on lookup failure, missing name,
// insufficient host_buffer_length, or null/empty buffer (leaving buffer contents unspecified).
// May block on the network.
bool resolve_host_name(std::uint32_t ipv4_address_network_order, char* out_host_buffer,
    std::size_t host_buffer_length);

} // namespace rots_net
