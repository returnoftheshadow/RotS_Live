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
    Severity last = Severity::Debug; // Severity of the most recent call.
    std::string lines; // Exact bytes in delivery order.
};
}

TEST(DiagnosticLog, SuppressesOnlyWithinOneScopeAndPreservesBorrowedBytes)
{
    Capture capture;
    ScopedLogOnce first(capture);
    ScopedLogOnce second(capture);
    std::string input = "one\r\n";
    first.log(Severity::Info, input);
    input.clear();
    EXPECT_EQ("one\r\n", capture.lines);
    EXPECT_EQ(Severity::Info, capture.last);
    first.log(Severity::Error, "duplicate");
    second.log(Severity::Warning, "two");
    EXPECT_EQ("one\r\ntwo", capture.lines);
    EXPECT_EQ(Severity::Warning, capture.last);
}

TEST(DiagnosticLog, NullLoggerDiscardsMessagesWithoutWritingToStderr)
{
    NullLogger discard;
    testing::internal::CaptureStderr();
    discard.log(Severity::Error, "ignored");
    EXPECT_TRUE(testing::internal::GetCapturedStderr().empty());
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
    sink.once.log(Severity::Info, "test");
    EXPECT_EQ(1, sink.calls);
}
