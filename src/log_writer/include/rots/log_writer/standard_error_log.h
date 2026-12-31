#ifndef STANDARD_ERROR_LOG_H
#define STANDARD_ERROR_LOG_H

#include "rots/log_writer/log_destination.h"

#include <cstdio>
#include <string_view>

namespace log_writer {

// A log that goes to standard error, which has no buffer: the text is on its way when write()
// returns. std::fwrite is used rather than std::cerr, which refuses everything after one failure.
class StandardErrorLog final : public LogDestination {
public:
    void write(std::string_view text) override { std::fwrite(text.data(), sizeof(char), text.size(), stderr); }

    // Text sent to standard error cannot be taken back.
    void start_over() override { }
};

} // namespace log_writer

#endif /* STANDARD_ERROR_LOG_H */
