#ifndef ROTS_DIAGNOSTIC_LOG_NULL_LOGGER_H
#define ROTS_DIAGNOSTIC_LOG_NULL_LOGGER_H

#include "rots/diagnostic_log/diagnostic_logger.h"

namespace rots::diagnostic_log {

// Discards diagnostics for hosts that have no sink.
class NullLogger final : public DiagnosticLogger {
public:
    void log(Severity, std::string_view) noexcept override { }
};

} // namespace rots::diagnostic_log

#endif
