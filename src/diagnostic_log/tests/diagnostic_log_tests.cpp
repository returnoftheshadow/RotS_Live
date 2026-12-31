#include "rots/diagnostic_log/null_logger.h"
#include "rots/diagnostic_log/scoped_log_once.h"
#include <gtest/gtest.h>
#include <string>

using namespace rots::diagnostic_log;

namespace {
// Records the text of every message it receives and the severity of the latest.
class Capture final : public DiagnosticLogger {
public:
    void log(Severity severity, std::string_view message) noexcept override
    {
        last = severity;
        lines += message;
    }
    Severity last = Severity::DEBUG; // Severity of the most recent call.
    std::string lines; // Exact bytes in delivery order.
};
} // namespace

TEST(DiagnosticLog, SuppressesOnlyWithinOneScopeAndPreservesBorrowedBytes)
{
    Capture capture;
    ScopedLogOnce first(capture);
    ScopedLogOnce second(capture);
    std::string input = "one\r\n";
    first.log(Severity::INFO, input);
    input.clear();
    EXPECT_EQ("one\r\n", capture.lines);
    EXPECT_EQ(Severity::INFO, capture.last);
    first.log(Severity::ERROR, "duplicate");
    second.log(Severity::WARNING, "two");
    EXPECT_EQ("one\r\ntwo", capture.lines);
    EXPECT_EQ(Severity::WARNING, capture.last);
}

TEST(DiagnosticLog, NullLoggerDiscardsMessagesWithoutWritingToStderr)
{
    NullLogger discard;
    testing::internal::CaptureStderr();
    discard.log(Severity::ERROR, "ignored");
    const std::string captured = testing::internal::GetCapturedStderr();
    EXPECT_TRUE(captured.empty());
}

TEST(DiagnosticLog, ClaimsTheFirstDeliveryBeforeCallingAReentrantSink)
{
    // A sink that logs back into the scope delivering to it.
    class ReentrantSink final : public DiagnosticLogger {
    public:
        void log(Severity severity, std::string_view message) noexcept override
        {
            if (++calls == 1) {
                once.log(severity, message);
            }
        }
        // Deliveries received. Only the first recurses, so broken suppression cannot loop forever.
        int calls = 0;
        ScopedLogOnce once { *this }; // Callback into the same scope.
    };
    ReentrantSink sink;
    sink.once.log(Severity::INFO, "test");
    EXPECT_EQ(1, sink.calls);
}
