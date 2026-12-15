#pragma once

#include "rots/diagnostic_log/diagnostic_logger.h"

namespace rots::diagnostic_log {

// Discards diagnostics for hosts that have no sink.
class NullLogger final : public DiagnosticLogger {
public:
    // Accept any message without retaining it.
    void log(Severity, std::string_view) noexcept override { }
};

} // namespace rots::diagnostic_log
