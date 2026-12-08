
#pragma once

// Platform detection, the socket headers and SocketType come from the socket library, so
// rots_net builds without the game's headers.
#include "net/rots_platform.h"

#if defined PREDEF_PLATFORM_POSIX

#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/param.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#endif

// Legacy CircleMUD alias for signed short int.
using sh_int = signed short int;
// Legacy CircleMUD alias for unsigned short int.
using ush_int = unsigned short int;

// Legacy CircleMUD alias for unsigned char.
using byte = unsigned char;
// Legacy CircleMUD alias for signed char.
using sbyte = signed char;
// Legacy CircleMUD alias for unsigned char, equivalent to byte.
using ubyte = unsigned char;

// Shell command invoked by legacy system()-based file copies (see shapemdl.cpp).
constexpr auto COPY_COMMAND = "cp";
