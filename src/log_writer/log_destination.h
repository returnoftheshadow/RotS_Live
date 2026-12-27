#ifndef LOG_DESTINATION_H
#define LOG_DESTINATION_H

#include <string_view>

namespace log_writer {

// Where one log's text ends up. LogWriter calls it only from its own thread, so it may be slow.
class LogDestination {
public:
    virtual ~LogDestination() = default;

    // Adds text, one or more whole lines, to the end of the log.
    virtual void write(std::string_view text) = 0;

    // Empties the log.
    virtual void start_over() = 0;
};

} // namespace log_writer

#endif /* LOG_DESTINATION_H */
