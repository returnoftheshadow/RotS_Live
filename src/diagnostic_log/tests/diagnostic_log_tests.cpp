#include "rots/diagnostic_log/null_logger.h"
#include "rots/diagnostic_log/scoped_log_once.h"
#include <gtest/gtest.h>
#include <string>

using namespace rots::diagnostic_log;

namespace {
// Captures the message while the caller still owns it.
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
    NullLogger discard;
    testing::internal::CaptureStderr();
    discard.log(Severity::Error, "ignored");
    EXPECT_TRUE(testing::internal::GetCapturedStderr().empty());
    EXPECT_EQ("one\r\ntwo", capture.lines);
}

TEST(DiagnosticLog, ClaimsTheFirstDeliveryBeforeCallingAReentrantSink)
{
    class ReentrantSink final : public DiagnosticLogger {
    public:
        void log(Severity severity, std::string_view message) noexcept override
        {
            if (++calls == 1) {
                once.log(severity, message);
            }
        }
        int calls = 0; // Bounded recursion even when suppression fails.
        ScopedLogOnce once { *this }; // Callback into the same scope.
    };
    ReentrantSink sink;
    sink.once.log(Severity::Info, "test");
    EXPECT_EQ(1, sink.calls);
}
