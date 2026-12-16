#pragma once

#include <string_view>

namespace rots::diagnostic_log {

// Importance of a synchronous diagnostic.
enum class Severity {
    Debug, // Development detail.
    Info, // Normal operational event.
    Warning, // Recoverable condition.
    Error // Failed operation.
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
