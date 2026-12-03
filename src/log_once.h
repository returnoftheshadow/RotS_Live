#ifndef LOG_ONCE_H
#define LOG_ONCE_H

// logMudErrorOnce and logStdErrorOnce log an error the first time a call site runs, and never
// again in that run of the program. They suit failures that recur every pulse, where logging each
// time would flood the log. They only log; execution carries on.
//
//     if (character.profs == nullptr) {
//         logMudErrorOnce("the character has no profession data; CLASS is sent empty");
//         return value;
//     }
//
// The line reads "SYSERR: <message> (<file>:<line>, <function>)". The message is a printf
// format and its arguments, which are evaluated only on the call that logs. A message longer
// than MESSAGE_SIZE is cut short, so the location after it always fits.
//
// "Once" is per expansion of the macro: inside a function template, each instantiation logs
// once. Used inside a lambda, the function shows as operator(). When several threads reach a
// call site for the first time together, exactly one of them logs.

#include <array>
#include <atomic>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <string_view>

// Lets GCC and Clang check a call's arguments against its printf format; expands to nothing
// elsewhere.
#if defined(__GNUC__) || defined(__clang__)
#define LOG_ONCE_PRINTF_FORMAT(format_index, first_argument_index) \
    __attribute__((format(printf, format_index, first_argument_index)))
#else
#define LOG_ONCE_PRINTF_FORMAT(format_index, first_argument_index)
#endif

// The helpers below are called only through the macros, so no pointer they receive is null.
namespace log_once_detail {

// The capacity of a formatted line, NUL included. vmudlog keeps at most 2046 characters (it
// formats into one byte less than its 2048-byte buffer), so it never cuts a line this size.
inline constexpr std::size_t LINE_SIZE = 2047;

// The capacity of the caller's message, NUL included. It leaves the rest of LINE_SIZE for the
// "SYSERR: " label and the location.
inline constexpr std::size_t MESSAGE_SIZE = 1900;

// The file name at the end of path, so a log line names the source file without the build's
// directories.
inline const char* source_file_name(const char* path)
{
    const std::string_view path_view(path);
    const std::size_t separator_position = path_view.find_last_of("/\\");
    if (separator_position == std::string_view::npos) {
        return path;
    }
    return path + separator_position + 1;
}

// Writes "SYSERR: <message> (<file>:<line>, <function>)" into out_line, the message formatted
// from format and arguments.
inline void format_line(std::array<char, LINE_SIZE>& out_line, const char* file, int line,
    const char* function, const char* format, std::va_list arguments)
{
    std::array<char, MESSAGE_SIZE> message {};
    std::vsnprintf(message.data(), message.size(), format, arguments);

    const char* const file_name = source_file_name(file);
    std::snprintf(out_line.data(), out_line.size(), "SYSERR: %s (%s:%d, %s)", message.data(),
        file_name, line, function);
}

// Logs the line through vmudlog, which writes the server log and tells online immortals.
// Defined in log_once.cpp, part of the game.
void log_mud_error(const char* file, int line, const char* function, const char* format, ...)
    LOG_ONCE_PRINTF_FORMAT(4, 5);

// Writes the line to standard error, for code built or run without the game's log. Declared apart
// from its definition because GCC takes the format attribute only on a declaration.
inline void log_std_error(const char* file, int line, const char* function, const char* format,
    ...) LOG_ONCE_PRINTF_FORMAT(4, 5);

inline void log_std_error(const char* file, int line, const char* function, const char* format,
    ...)
{
    std::array<char, LINE_SIZE> log_line {};
    std::va_list arguments;
    va_start(arguments, format);
    format_line(log_line, file, line, function, format, arguments);
    va_end(arguments);

    std::fprintf(stderr, "%s\n", log_line.data());
}

} // namespace log_once_detail

// Each expansion is its own lambda, so its static flag belongs to that call site alone. __func__
// is passed in because inside the lambda it would name the lambda's call operator. The plain
// load lets a call site that has already logged skip the exchange; the flag guards only the log
// line, so relaxed ordering is enough.
#define LOG_ONCE_DETAIL_CALL(log_function, ...)                                                   \
    [&](const char* log_once_function) -> void {                                                  \
        static std::atomic<bool> log_once_done { false };                                         \
        if (!log_once_done.load(std::memory_order_relaxed)                                        \
            && !log_once_done.exchange(true, std::memory_order_relaxed)) {                        \
            log_function(__FILE__, __LINE__, log_once_function, __VA_ARGS__);                     \
        }                                                                                         \
    }(__func__)

// Logs an error through vmudlog the first time this call site runs.
#define logMudErrorOnce(...) LOG_ONCE_DETAIL_CALL(log_once_detail::log_mud_error, __VA_ARGS__)

// Logs an error to standard error the first time this call site runs, for code without the
// game's log.
#define logStdErrorOnce(...) LOG_ONCE_DETAIL_CALL(log_once_detail::log_std_error, __VA_ARGS__)

#endif /* LOG_ONCE_H */
