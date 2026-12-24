#pragma once

// Platform detection macros, platform socket headers, and the SocketType handle alias.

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
// Raises Winsock's fd_set capacity from its default of 64 to 256 before including winsock2.h;
// FD_SET silently drops descriptors past the limit.
#ifndef FD_SETSIZE
#define FD_SETSIZE 256
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

using SocketType = SOCKET;

#endif
