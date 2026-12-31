#ifndef ROTS_DIAGNOSTIC_LOG_SCOPED_LOG_ONCE_H
#define ROTS_DIAGNOSTIC_LOG_SCOPED_LOG_ONCE_H

#include "rots/diagnostic_log/diagnostic_logger.h"
#include <atomic>

namespace rots::diagnostic_log {

// Forwards only the first diagnostic in this object's lifetime.
class ScopedLogOnce final : public DiagnosticLogger {
public:
    // Binds to destination, which must outlive this scope.
    explicit ScopedLogOnce(DiagnosticLogger& destination)
        : sink(destination)
    {
    }

    // Forwards the first call to the bound logger; concurrent and recursive later calls are
    // dropped.
    void log(Severity severity, std::string_view message) noexcept override
    {
        if (!reported.test_and_set()) {
            sink.log(severity, message);
        }
    }

private:
    DiagnosticLogger& sink; // Borrowed destination for the first line.
    std::atomic_flag reported = ATOMIC_FLAG_INIT; // Set by the first call before it logs.
};

} // namespace rots::diagnostic_log

#endif
