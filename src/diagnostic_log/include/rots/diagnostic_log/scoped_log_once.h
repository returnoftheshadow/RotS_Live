#pragma once

#include "rots/diagnostic_log/diagnostic_logger.h"
#include <atomic>

namespace rots::diagnostic_log {

// Forwards only the first diagnostic in this object's lifetime.
class ScopedLogOnce final : public DiagnosticLogger {
public:
    // The sink must outlive this scope.
    explicit ScopedLogOnce(DiagnosticLogger& destination)
        : sink(destination)
    {
    }

    // Exactly one caller reaches the sink, including concurrent or recursive calls.
    void log(Severity severity, std::string_view message) noexcept override
    {
        if (!reported.test_and_set()) {
            sink.log(severity, message);
        }
    }

private:
    DiagnosticLogger& sink; // Borrowed destination for the first line.
    std::atomic_flag reported = ATOMIC_FLAG_INIT; // Claimed before entering the sink.
};

} // namespace rots::diagnostic_log
