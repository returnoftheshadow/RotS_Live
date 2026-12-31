#ifndef ROTS_DIAGNOSTIC_LOG_DIAGNOSTIC_LOGGER_H
#define ROTS_DIAGNOSTIC_LOG_DIAGNOSTIC_LOGGER_H

#include <string_view>

namespace rots::diagnostic_log {

// Importance of a diagnostic.
enum class Severity {
    DEBUG, // Development detail.
    INFO, // Normal operational event.
    WARNING, // Recoverable condition.
    ERROR // Failed operation.
};

// Receives diagnostic messages for a destination the host chooses.
class DiagnosticLogger {
public:
    virtual ~DiagnosticLogger() = default;
    // Accepts message unchanged, without keeping a view of it. The host may write it after this
    // returns, and may lose it when its disk cannot keep up, but it keeps the order of the messages
    // it writes. Implementations absorb sink failures.
    virtual void log(Severity severity, std::string_view message) noexcept = 0;
};

} // namespace rots::diagnostic_log

#endif
