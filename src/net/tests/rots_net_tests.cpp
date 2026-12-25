#include "rots/net/rots_net.h"

#include "socket_test_support.h"
#include "scoped_socket.h"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

#if defined(PREDEF_PLATFORM_POSIX)
#include <fcntl.h>
#endif
#if defined(__linux__)
#include <arpa/inet.h>
#include <netinet/tcp.h>
#endif

namespace {

using socket_test_support::DELIVERY_WAIT;
using socket_test_support::LoopbackConnection;

// 127.0.0.1 in network byte order, as resolve_host_name takes it.
uint32_t loopback_address()
{
    return htonl(INADDR_LOOPBACK);
}

// Reads one int-valued socket option; -1 when it cannot be read.
int read_int_option(SocketType socket_handle, int level, int option_name)
{
    int value = 0;
    socklen_t value_length = sizeof(value);
    if (getsockopt(socket_handle, level, option_name, reinterpret_cast<char*>(&value), &value_length) != 0) {
        return -1;
    }
    return value;
}

// Reads from `socket_handle` until `expected_length` bytes have arrived, the peer closes, or no
// more bytes come within DELIVERY_WAIT.
std::string read_bytes(SocketType socket_handle, size_t expected_length)
{
    std::string received;
    char buffer[64];
    while (received.size() < expected_length
        && socket_test_support::wait_for_readable(socket_handle, DELIVERY_WAIT)) {
        const rots_net::ssize_type bytes_read = rots_net::read_socket(socket_handle, buffer, sizeof(buffer));
        if (bytes_read <= 0) {
            break;
        }
        received.append(buffer, static_cast<size_t>(bytes_read));
    }
    return received;
}

TEST(RotsNet, ListenerWouldBlockUntilAClientConnectsAndTransfersOwnership)
{
    using socket_test_support::ScopedSocket;
    const rots_net::ListenerResult opened = rots_net::open_listener(loopback_address(), 0, 3);
    ScopedSocket listener(opened.handle);
    ASSERT_TRUE(listener.is_valid()) << opened.operation << " error " << opened.error;
    EXPECT_EQ(nullptr, opened.operation);
    EXPECT_EQ(0, opened.error);
    EXPECT_FALSE(opened.bind_failed);
#if defined(PREDEF_PLATFORM_POSIX)
    const int flags = fcntl(listener.get(), F_GETFL, 0);
    ASSERT_GE(flags, 0);
    ASSERT_NE(0, flags & O_NONBLOCK);
    EXPECT_GT(read_int_option(listener.get(), SOL_SOCKET, SO_REUSEADDR), 0);
#endif
    linger option {};
    socklen_t option_length = sizeof(option);
    ASSERT_EQ(0, getsockopt(listener.get(), SOL_SOCKET, SO_LINGER, reinterpret_cast<char*>(&option), &option_length));
    EXPECT_EQ(0, option.l_onoff);
    const SocketType empty = rots_net::accept(listener.get());
    const int error = rots_net::last_error();
    EXPECT_FALSE(rots_net::is_valid_socket(empty));
    EXPECT_TRUE(rots_net::error_is_would_block(error));

    sockaddr_in endpoint {};
    socklen_t length = sizeof(endpoint);
    ASSERT_EQ(0, getsockname(listener.get(), reinterpret_cast<sockaddr*>(&endpoint), &length));
    EXPECT_EQ(loopback_address(), endpoint.sin_addr.s_addr);
    const std::uint16_t port = ntohs(endpoint.sin_port);
    const SocketType client_handle = socket_test_support::connect_loopback_client(port);
    ScopedSocket client(client_handle);
    ASSERT_TRUE(client.is_valid());
    ASSERT_TRUE(socket_test_support::wait_for_readable(listener.get(), DELIVERY_WAIT));
    const SocketType accepted_handle = rots_net::accept(listener.get());
    ScopedSocket accepted(accepted_handle);
    ASSERT_TRUE(accepted.is_valid());
    ASSERT_EQ(4, rots_net::write_socket(client.get(), "test", 4));
    EXPECT_EQ("test", read_bytes(accepted.get(), 4));
}

TEST(RotsNet, ListenerReportsOccupiedPortWithoutClosingTheOriginalSocket)
{
    const rots_net::ListenerResult original = rots_net::open_listener(loopback_address(), 0, 1);
    socket_test_support::ScopedSocket listener(original.handle);
    ASSERT_TRUE(listener.is_valid());
    sockaddr_in endpoint {};
    socklen_t length = sizeof(endpoint);
    ASSERT_EQ(0, getsockname(listener.get(), reinterpret_cast<sockaddr*>(&endpoint), &length));
    const std::uint16_t port = ntohs(endpoint.sin_port);
    const rots_net::ListenerResult duplicate = rots_net::open_listener(loopback_address(), port, 1);
    socket_test_support::ScopedSocket rejected(duplicate.handle);
    EXPECT_FALSE(rejected.is_valid());
    EXPECT_TRUE(duplicate.bind_failed);
    EXPECT_STREQ("bind", duplicate.operation);
    EXPECT_NE(0, duplicate.error);
    const SocketType client_handle = socket_test_support::connect_loopback_client(port);
    socket_test_support::ScopedSocket client(client_handle);
    EXPECT_TRUE(client.is_valid());
}

TEST(RotsNet, TheInvalidHandleIsNotAValidSocket)
{
    EXPECT_FALSE(rots_net::is_valid_socket(rots_net::INVALID_SOCKET_HANDLE));
}

TEST(RotsNet, HandleZeroIsAValidSocket)
{
    EXPECT_TRUE(rots_net::is_valid_socket(static_cast<SocketType>(0)));
}

TEST(RotsNet, StartupSucceedsAgainWhileTheSocketLibraryIsInUse)
{
    // The test main has already started the library once.
    ASSERT_EQ(rots_net::startup(), 0);
    rots_net::shutdown();

    LoopbackConnection connection;
    EXPECT_TRUE(connection.is_open());
}

TEST(RotsNet, BytesWrittenAtTheClientAreReadAtTheAcceptedEnd)
{
    LoopbackConnection connection;
    ASSERT_TRUE(connection.is_open());

    const std::string message = "rots_net round trip";
    ASSERT_EQ(rots_net::write_socket(connection.client(), message.data(), message.size()),
        static_cast<rots_net::ssize_type>(message.size()));

    EXPECT_EQ(read_bytes(connection.accepted(), message.size()), message);
}

TEST(RotsNet, BytesWrittenAtTheAcceptedEndAreReadAtTheClient)
{
    LoopbackConnection connection;
    ASSERT_TRUE(connection.is_open());

    const std::string reply = "reply";
    ASSERT_EQ(rots_net::write_socket(connection.accepted(), reply.data(), reply.size()),
        static_cast<rots_net::ssize_type>(reply.size()));

    EXPECT_EQ(read_bytes(connection.client(), reply.size()), reply);
}

TEST(RotsNet, ANonblockingReadWithNothingToReadWouldBlock)
{
    LoopbackConnection connection;
    ASSERT_TRUE(connection.is_open());
    rots_net::set_nonblocking(connection.accepted());

    char buffer[16];
    const rots_net::ssize_type bytes_read = rots_net::read_socket(connection.accepted(), buffer, sizeof(buffer));
    const int error_code = rots_net::last_error();

    EXPECT_EQ(bytes_read, -1);
    EXPECT_TRUE(rots_net::error_is_would_block(error_code)) << error_code;
    EXPECT_FALSE(rots_net::error_is_interrupted(error_code)) << error_code;
}

TEST(RotsNet, ANonblockingSocketStillDeliversBytesThatHaveArrived)
{
    LoopbackConnection connection;
    ASSERT_TRUE(connection.is_open());
    rots_net::set_nonblocking(connection.accepted());

    const std::string message = "look";
    ASSERT_EQ(rots_net::write_socket(connection.client(), message.data(), message.size()),
        static_cast<rots_net::ssize_type>(message.size()));

    EXPECT_EQ(read_bytes(connection.accepted(), message.size()), message);
}

TEST(RotsNet, AReadReturnsZeroOnceThePeerHasClosed)
{
    LoopbackConnection connection;
    ASSERT_TRUE(connection.is_open());
    connection.close_accepted();

    ASSERT_TRUE(socket_test_support::wait_for_readable(connection.client(), DELIVERY_WAIT));
    char buffer[16];
    EXPECT_EQ(rots_net::read_socket(connection.client(), buffer, sizeof(buffer)), 0);
}

TEST(RotsNet, ClosingAnOpenSocketSucceeds)
{
    uint16_t port = 0;
    const SocketType listener = socket_test_support::open_loopback_listener(port);
    ASSERT_TRUE(rots_net::is_valid_socket(listener));

    EXPECT_EQ(rots_net::close_socket(listener), 0);
}

TEST(RotsNet, ClosingTheInvalidHandleFails)
{
    EXPECT_EQ(rots_net::close_socket(rots_net::INVALID_SOCKET_HANDLE), -1);
    const int error_code = rots_net::last_error();
    EXPECT_NE(error_code, 0);
    EXPECT_FALSE(rots_net::error_is_would_block(error_code)) << error_code;
}

TEST(RotsNet, SetTcpNodelayTurnsTheOptionOn)
{
    LoopbackConnection connection;
    ASSERT_TRUE(connection.is_open());
    ASSERT_EQ(read_int_option(connection.accepted(), IPPROTO_TCP, TCP_NODELAY), 0);

    EXPECT_TRUE(rots_net::set_tcp_nodelay(connection.accepted()));

    EXPECT_NE(read_int_option(connection.accepted(), IPPROTO_TCP, TCP_NODELAY), 0);
}

TEST(RotsNet, SetKeepaliveTurnsTheOptionOn)
{
    LoopbackConnection connection;
    ASSERT_TRUE(connection.is_open());
    ASSERT_EQ(read_int_option(connection.accepted(), SOL_SOCKET, SO_KEEPALIVE), 0);

    EXPECT_TRUE(rots_net::set_keepalive(connection.accepted()));

    EXPECT_NE(read_int_option(connection.accepted(), SOL_SOCKET, SO_KEEPALIVE), 0);
}

TEST(RotsNet, SocketOptionsCannotBeSetOnTheInvalidHandle)
{
    EXPECT_FALSE(rots_net::set_tcp_nodelay(rots_net::INVALID_SOCKET_HANDLE));
    EXPECT_FALSE(rots_net::set_keepalive(rots_net::INVALID_SOCKET_HANDLE));
}

TEST(RotsNet, AWouldBlockErrorIsNotAnInterruption)
{
    socket_test_support::set_would_block_error();
    const int error_code = rots_net::last_error();

    EXPECT_TRUE(rots_net::error_is_would_block(error_code));
    EXPECT_FALSE(rots_net::error_is_interrupted(error_code));
}

TEST(RotsNet, AnInterruptionIsNotAWouldBlockError)
{
    socket_test_support::set_interrupted_error();
    const int error_code = rots_net::last_error();

    EXPECT_TRUE(rots_net::error_is_interrupted(error_code));
    EXPECT_FALSE(rots_net::error_is_would_block(error_code));
}

TEST(RotsNet, AConnectionResetIsNeitherWouldBlockNorAnInterruption)
{
    socket_test_support::set_connection_reset_error();
    const int error_code = rots_net::last_error();

    EXPECT_FALSE(rots_net::error_is_would_block(error_code));
    EXPECT_FALSE(rots_net::error_is_interrupted(error_code));
}

TEST(RotsNet, ResolveHostNameNamesTheLoopbackAddress)
{
    char host_name[256];
    std::memset(host_name, 'x', sizeof(host_name));
    const uint32_t address = loopback_address();

    ASSERT_TRUE(rots_net::resolve_host_name(address, host_name, sizeof(host_name)));

    const void* terminator = std::memchr(host_name, '\0', sizeof(host_name));
    ASSERT_NE(terminator, nullptr);
    EXPECT_GT(std::strlen(host_name), 0u);
}

TEST(RotsNet, ResolveHostNameFailsWithoutAUsableBuffer)
{
    char host_name[1] = { 'x' };
    const uint32_t address = loopback_address();

    EXPECT_FALSE(rots_net::resolve_host_name(address, host_name, 0));
    EXPECT_FALSE(rots_net::resolve_host_name(address, nullptr, 16));
    EXPECT_EQ(host_name[0], 'x');
}

TEST(RotsNet, ResolveHostNameFailsWhenTheNameLeavesNoRoomForItsTerminator)
{
    char full_name[256];
    const uint32_t address = loopback_address();
    ASSERT_TRUE(rots_net::resolve_host_name(address, full_name, sizeof(full_name)));
    const size_t name_length = std::strlen(full_name);
    ASSERT_GT(name_length, 0u);

    // Room for every character of the name, but not the null after it.
    std::string short_buffer(name_length, 'x');
    EXPECT_FALSE(rots_net::resolve_host_name(address, short_buffer.data(), short_buffer.size()));
}

#if defined(__linux__)
// Printed by the tests that need a real answer to TCP_INFO.
constexpr char NO_TCP_INFO[] = "This emulator answers TCP_INFO with 4 bytes, so there is nothing to read.";

// Returns true when TCP_INFO succeeds but gives exactly 4 bytes, as under qemu-i386, which runs the
// 32-bit tests in Docker on an ARM Mac.
bool is_tcp_info_cut_to_an_int(SocketType socket_handle)
{
    tcp_info info = { };
    socklen_t info_length = sizeof(info);
    const int option_result = getsockopt(socket_handle, IPPROTO_TCP, TCP_INFO, &info, &info_length);
    return option_result == 0 && info_length == 4;
}

// Returns true in a GitHub Actions job, where these tests must run. A container started by a job
// does not see this variable.
bool is_ci_job()
{
    return std::getenv("GITHUB_ACTIONS") != nullptr;
}
#endif

TEST(RotsNetQuality, AConnectionToThisMachineIsReadAndMarked)
{
    LoopbackConnection connection;
    ASSERT_TRUE(connection.is_open());

    rots_net::ConnectionQuality quality;
    const bool was_read = rots_net::read_connection_quality(connection.accepted(), &quality);

#if defined(__linux__)
    if (is_tcp_info_cut_to_an_int(connection.accepted())) {
        EXPECT_FALSE(was_read);
        ASSERT_FALSE(is_ci_job()) << NO_TCP_INFO;
        GTEST_SKIP() << NO_TCP_INFO;
    }

    ASSERT_TRUE(was_read);
    EXPECT_TRUE(quality.same_machine);
    EXPECT_LT(quality.round_trip_us, 1000000u);
    EXPECT_EQ(quality.total_resent, 0u);
#else
    EXPECT_FALSE(was_read);
#endif
}

#if defined(__linux__)
// Every 127.x.x.x address is this machine, not only the one at the other end.
TEST(RotsNetQuality, AnyLoopbackAddressIsThisMachine)
{
    using socket_test_support::ScopedSocket;
    std::uint16_t port = 0;
    const SocketType listener_handle = socket_test_support::open_loopback_listener(port);
    ScopedSocket listener(listener_handle);
    ASSERT_TRUE(listener.is_valid());

    const SocketType client_handle = socket(AF_INET, SOCK_STREAM, 0);
    ScopedSocket client(client_handle);
    ASSERT_TRUE(client.is_valid());

    sockaddr_in from = {};
    from.sin_family = AF_INET;
    from.sin_addr.s_addr = inet_addr("127.0.0.2");
    ASSERT_EQ(bind(client.get(), reinterpret_cast<sockaddr*>(&from), sizeof(from)), 0);

    sockaddr_in to = {};
    to.sin_family = AF_INET;
    to.sin_port = htons(port);
    to.sin_addr.s_addr = loopback_address();
    ASSERT_EQ(connect(client.get(), reinterpret_cast<sockaddr*>(&to), sizeof(to)), 0);

    const SocketType accepted_handle = rots_net::accept(listener.get());
    ScopedSocket accepted(accepted_handle);
    ASSERT_TRUE(accepted.is_valid());

    rots_net::ConnectionQuality quality;
    const bool was_read = rots_net::read_connection_quality(accepted.get(), &quality);
    const bool is_cut_short = is_tcp_info_cut_to_an_int(accepted.get());

    if (is_cut_short) {
        EXPECT_FALSE(was_read);
        ASSERT_FALSE(is_ci_job()) << NO_TCP_INFO;
        GTEST_SKIP() << NO_TCP_INFO;
    }

    EXPECT_TRUE(was_read);
    EXPECT_TRUE(quality.same_machine);
}
#endif

TEST(RotsNetQuality, WhatIsNotAnOpenConnectionReadsFalseAndZero)
{
    uint16_t port = 0;
    const SocketType listener = socket_test_support::open_loopback_listener(port);
    LoopbackConnection connection;
    ASSERT_TRUE(connection.is_open());
    const SocketType closed = connection.accepted();
    connection.close_accepted();

    const std::array<SocketType, 3> invalid_handles = {
        rots_net::INVALID_SOCKET_HANDLE, closed, listener
    };
    for (const SocketType handle : invalid_handles) {
        rots_net::ConnectionQuality quality = { 7, 7, true };
        EXPECT_FALSE(rots_net::read_connection_quality(handle, &quality)) << handle;
        EXPECT_EQ(quality.round_trip_us, 0u);
        EXPECT_EQ(quality.total_resent, 0u);
        EXPECT_FALSE(quality.same_machine);
    }
    rots_net::close_socket(listener);
}

TEST(RotsNetQuality, AMissingResultIsRefused)
{
    LoopbackConnection connection;
    ASSERT_TRUE(connection.is_open());
    EXPECT_FALSE(rots_net::read_connection_quality(connection.accepted(), nullptr));
}

} // namespace
