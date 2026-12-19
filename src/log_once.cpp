#include "log_once.h"

#include "utils.h"

#include <array>
#include <cstdarg>

namespace log_once_detail {

void log_mud_error(const char* file, int line, const char* function, const char* format, ...)
{
    std::array<char, LINE_SIZE> log_line {};
    std::va_list arguments;
    va_start(arguments, format);
    format_line(log_line, file, line, function, format, arguments);
    va_end(arguments);

    vmudlog(NRM, "%s", log_line.data());
}

} // namespace log_once_detail
