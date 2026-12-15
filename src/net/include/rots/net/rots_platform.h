#pragma once

// The platform macros and socket headers rots_net builds on, and the socket handle type.

// Exactly one of PREDEF_PLATFORM_LINUX, PREDEF_PLATFORM_APPLE and PREDEF_PLATFORM_WINDOWS is
// defined. Linux and Apple are separate platforms that share the POSIX API, so both also define
// PREDEF_PLATFORM_POSIX; code that needs only POSIX tests that instead of naming both.
#if defined(__APPLE__) && defined(__MACH__)
#define PREDEF_PLATFORM_APPLE
#elif defined(__linux__) || defined(unix) || defined(__unix) || defined(__unix__) || defined(__FreeBSD__)
#define PREDEF_PLATFORM_LINUX
#elif defined(_WIN32)
#define PREDEF_PLATFORM_WINDOWS
#else
#error "rots_platform.h does not recognise this platform"
#endif

#if defined(PREDEF_PLATFORM_LINUX) || defined(PREDEF_PLATFORM_APPLE)
#define PREDEF_PLATFORM_POSIX
#endif

#if defined(PREDEF_PLATFORM_POSIX)

#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/types.h>

using SocketType = int;

#else

// Winsock: the socket API rots_net.h wraps on Windows. winsock2.h must come before any
// <windows.h>, whose older winsock.h conflicts with it.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
// <windows.h> otherwise defines min and max as macros, which break every std::min/std::max.
#ifndef NOMINMAX
#define NOMINMAX
#endif
// Sizes fd_set, so it must precede winsock2.h. Winsock's default of 64 is below the 256 sockets
// the game's select() loop waits on: up to MAX_PLAYERS (255) connections plus the listening
// socket, which comm.cpp asserts fit. FD_SET silently drops sockets past the limit.
#ifndef FD_SETSIZE
#define FD_SETSIZE 256
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

using SocketType = SOCKET;

#endif
