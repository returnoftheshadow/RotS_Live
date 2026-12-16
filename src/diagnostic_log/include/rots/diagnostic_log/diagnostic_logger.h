#ifndef ROTS_DIAGNOSTIC_LOG_DIAGNOSTIC_LOGGER_H
#define ROTS_DIAGNOSTIC_LOG_DIAGNOSTIC_LOGGER_H

#include <string_view>

namespace rots::diagnostic_log {

// Importance of a synchronous diagnostic.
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
    // Finishes with message before returning, keeping no view of it. A delivered message is
    // unchanged. Implementations absorb sink failures.
    virtual void log(Severity severity, std::string_view message) noexcept = 0;
};

} // namespace rots::diagnostic_log

#endif
