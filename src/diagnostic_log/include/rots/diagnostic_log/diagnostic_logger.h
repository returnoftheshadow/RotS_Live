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

// Consumes borrowed messages before returning. Implementations absorb sink failures.
class DiagnosticLogger {
public:
    virtual ~DiagnosticLogger() = default;
    // Deliver the exact message synchronously without retaining the view.
    virtual void log(Severity severity, std::string_view message) noexcept = 0;
};

} // namespace rots::diagnostic_log
