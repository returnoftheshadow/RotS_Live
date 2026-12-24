#include "operational_publish.h"
#include "operational_test_root.h"
#include "rots/diagnostic_log/null_logger.h"
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace {
using namespace rotstool::operational;
using namespace rots::storage_fs;
using namespace rots::storage_ports;
namespace disk = std::filesystem;

// Simulate failure at exactly one phase. A second verification failure can follow publication.
struct Script {
    Phase failure = Phase::COMMIT; // Step returning an error or throwing.
    std::optional<StoreError> error; // Missing for a normal return.
    std::optional<Phase> exception; // Phase throwing private details.
    bool corrupt = false; // Fail readback independently of cleanup.
    int commits = 0; // Count attempts, including an exception.
    int checks = 0; // Number of verification attempts.
    int aborts = 0; // Explicit refusals before commit.

    StoreStatus step(Phase phase) const
    {
        if (exception == phase) {
            throw std::runtime_error("private-data");
        }

        if (error && failure == phase) {
            return StoreStatus::failure(*error);
        }
        return StoreStatus::success({ });
    }
};

// Track commit and abort attempts for a single simulated transaction.
class ScriptedGuard final : public TransactionGuard {
public:
    explicit ScriptedGuard(Script& script)
        : plan(script)
    {
    }
    void abort() noexcept override { ++plan.aborts; }
    StoreStatus commit() override
    {
        ++plan.commits;
        return plan.step(Phase::COMMIT);
    }

private:
    Script& plan; // Shared observations retained after guard destruction.
};

// Supply a guard or simulate an open failure before staging.
class ScriptedDestination final : public TransactionCoordinator {
public:
    explicit ScriptedDestination(Script& script)
        : plan(script)
    {
    }

    StoreResult<std::unique_ptr<TransactionGuard>> begin_write() override
    {
        using Response = StoreResult<std::unique_ptr<TransactionGuard>>;
        const StoreStatus opened = plan.step(Phase::OPEN);
        if (!opened) {
            return Response::failure(*opened.error());
        }
        auto guard = std::make_unique<ScriptedGuard>(plan);
        return Response::success(std::move(guard));
    }

private:
    Script& plan; // Open behavior and batch outcomes for this invocation.
};

int simulate(Script& script, ImportReport& report)
{
    ScriptedDestination destination(script);
    const auto stage = [&](TransactionGuard&) -> StoreStatus {
        report.bind(Phase::STAGE, { Store::BOARDS, 1104, Artifact::HTML });
        return script.step(Phase::STAGE);
    };
    const auto verify = [&](ReservationPolicy policy) -> bool {
        ++script.checks;
        EXPECT_EQ(policy == ReservationPolicy::IGNORE,
            script.error == StoreError::COMMITTED_CLEANUP_FAILED);
        report.bind(Phase::VERIFY, { Store::MAIL, 2 });
        const StoreStatus checked = script.step(Phase::VERIFY);
        return checked && !script.corrupt;
    };
    return publish_once(destination, report, stage, verify);
}

TEST(OperationalPublish, ClassifiesPublicationAndVerificationFailuresSeparately)
{
    // One simulated publication outcome and its required recovery decision.
    struct Case {
        std::optional<StoreError> error; // Commit result or successful publication.
        bool corrupt; // Independent readback failure.
        int code; // Required command exit.
        int checks; // Only published outcomes can reach verification.
    };
    const Case cases[] = {
        { { }, false, 0, 1 },
        { StoreError::IO_FAILURE, false, 1, 0 },
        { StoreError::CLEANUP_FAILED, false, 3, 0 },
        { StoreError::RECOVERY_REQUIRED, false, 4, 0 },
        { StoreError::COMMITTED_CLEANUP_FAILED, false, 5, 1 },
        { { }, true, 6, 1 },
        { StoreError::COMMITTED_CLEANUP_FAILED, true, 7, 1 }
    };
    for (const Case& example : cases) {
        SCOPED_TRACE(example.code);
        ImportReport report;
        Script script;
        script.error = example.error;
        script.corrupt = example.corrupt;
        const int code = simulate(script, report);
        EXPECT_EQ(code, example.code);
        EXPECT_EQ(script.commits, 1);
        EXPECT_EQ(script.checks, example.checks);
        EXPECT_EQ(report.errors(), static_cast<unsigned>(example.error.has_value()) + example.corrupt);
    }
}

TEST(OperationalPublish, KeepsTheFailingStepWhenIdenticalErrorsPrecedeCommit)
{
    for (const Phase phase : { Phase::OPEN, Phase::STAGE }) {
        Script script;
        script.failure = phase;
        script.error = StoreError::IO_FAILURE;
        ImportReport report;
        EXPECT_EQ(simulate(script, report), 1);
        EXPECT_EQ(script.commits, 0);
        EXPECT_EQ(script.checks, 0);
        EXPECT_EQ(script.aborts, static_cast<int>(phase == Phase::STAGE));
        std::ostringstream output;
        std::ostringstream errors;
        report.print(1, output, errors);
        if (phase == Phase::STAGE) {
            EXPECT_NE(errors.str().find("stage boards vnum=1104 artifact=html"), std::string::npos);
        } else {
            EXPECT_NE(errors.str().find("open command"), std::string::npos);
        }
    }
}

TEST(OperationalPublish, PreservesTheDecisionAndRedactsExceptionsAcrossAllSteps)
{
    for (const Phase step : { Phase::OPEN, Phase::STAGE, Phase::COMMIT, Phase::VERIFY }) {
        Script script;
        script.exception = step;
        ImportReport report;
        const int code = simulate(script, report);
        if (step == Phase::VERIFY) {
            EXPECT_EQ(code, 6);
            EXPECT_EQ(script.checks, 1);
        } else if (step == Phase::COMMIT) {
            EXPECT_EQ(code, 4);
            EXPECT_EQ(script.checks, 0);
        } else {
            EXPECT_EQ(code, 1);
            EXPECT_EQ(script.commits, 0);
        }
        std::ostringstream output;
        std::ostringstream errors;
        report.print(code, output, errors);
        EXPECT_EQ(errors.str().find("private-data"), std::string::npos);
        if (step == Phase::VERIFY) {
            EXPECT_NE(errors.str().find("verify mail mailbox=2"), std::string::npos);
        }
    }
    Script cleanup;
    cleanup.error = StoreError::COMMITTED_CLEANUP_FAILED;
    cleanup.exception = Phase::VERIFY;
    ImportReport report;
    EXPECT_EQ(simulate(cleanup, report), 7);
    EXPECT_EQ(report.errors(), 2u);
}

TEST(OperationalPublish, DetectsWrongOrderWrongRecordsAndUnexpectedArtifactsAfterCommit)
{
    OperationalTestRoot tree;
    ASSERT_TRUE(tree.enter());
    std::error_code error;
    ASSERT_TRUE(disk::create_directory("out", error));
    const disk::path root = disk::canonical("out", error);
    ASSERT_FALSE(error);
    rots::diagnostic_log::NullLogger logger;
    ImportReport report;
    AtomicFileStore destination(root, logger, &report);
    ValidatedImport input;
    input.bans.entries = { { "A", "B", 1, 2 }, { "C", "D", 3, 4 } };
    input.origins = { { }, { { 2, 30 }, { 1, 0 } } };
    report.targets = { { Store::KILLS }, { Store::BANS } };
    ASSERT_EQ(publish(input, destination, report), 0);
    ASSERT_EQ(report.errors(), 0u);
    constexpr std::string_view REVERSED = R"({"schema_version":1,"entries":[)"
                                          R"({"site_hex":"43","actor_hex":"44","level":3,"created_at":4},)"
                                          R"({"site_hex":"41","actor_hex":"42","level":1,"created_at":2}]})";
    std::ofstream(root / "badsites.json", std::ios::binary) << REVERSED;
    EXPECT_FALSE(verify_publication(input, destination, report, ReservationPolicy::REJECT));
    ASSERT_EQ(report.errors(), 1u);
    std::ofstream(root / "badsites.json", std::ios::binary) << R"({"schema_version":1,"entries":[]})";
    std::ofstream(root / "additional") << "private-data";
    ASSERT_TRUE(disk::remove(root / "pklist.json", error));
    EXPECT_FALSE(verify_publication(input, destination, report, ReservationPolicy::REJECT));
    std::ostringstream output;
    std::ostringstream errors;
    report.print(6, output, errors);
    EXPECT_NE(errors.str().find("verify kills"), std::string::npos);
    EXPECT_NE(errors.str().find("verify bans output=1 input=2 byte=30"), std::string::npos);
    EXPECT_NE(errors.str().find("UNEXPECTED_ARTIFACT"), std::string::npos);
    EXPECT_EQ(errors.str().find("private-data"), std::string::npos);
}

TEST(OperationalPublish, ChecksBothProjectionsAndMailboxBytesWhileCleanupIsPending)
{
    OperationalTestRoot tree;
    ASSERT_TRUE(tree.enter());
    std::error_code error;
    ASSERT_TRUE(disk::create_directory("out", error));
    const disk::path root = disk::canonical("out", error);
    ASSERT_FALSE(error);
    rots::diagnostic_log::NullLogger logger;
    ImportReport report;
    AtomicFileStore destination(root, logger, &report);
    ValidatedImport input;
    input.boards.push_back({ 1104, { 1, 8, { } } });
    rots::persistence_codec::MailRecords records;
    records.entries.push_back({ { }, { }, "Ada", "Bob", 10, "private-data" });
    input.mail.emplace_back("bob", records);
    report.targets = { { Store::BOARDS, 1104 }, { Store::BOARDS, 1104, Artifact::INDEX },
        { Store::BOARDS, 1104, Artifact::HTML }, { Store::MAIL, 1, Artifact::DATA, 0 },
        { Store::KILLS }, { Store::BANS } };
    input.origins.resize(report.targets.size());
    input.origins[3].push_back({ { }, 0 });
    ASSERT_EQ(publish(input, destination, report), 0);
    ASSERT_TRUE(disk::create_directory(root / ".rots-txn-badsites.json", error));
    EXPECT_FALSE(verify_publication(input, destination, report, ReservationPolicy::IGNORE));
    report.bind(Phase::COMMIT, { });
    report.record({ FileScope::BATCH, 6, "cleanup", StoreError::CLEANUP_FAILED, 5 });
    ASSERT_TRUE(verify_publication(input, destination, report, ReservationPolicy::IGNORE));
    const disk::path unexpected = root / ".rots-txn-unknown";
    ASSERT_TRUE(disk::create_directory(unexpected));
    EXPECT_FALSE(verify_publication(input, destination, report, ReservationPolicy::IGNORE));
    ASSERT_TRUE(disk::remove(unexpected));
    const disk::path residue = root / ".rots-txn-badsites.json/private-marker";
    std::ofstream(residue) << "private-data";
    EXPECT_FALSE(verify_publication(input, destination, report, ReservationPolicy::IGNORE));
    ASSERT_TRUE(disk::remove(residue));
    const std::size_t before = report.errors();
    std::ofstream(root / "boards/general.index", std::ios::app) << "extra";
    std::ofstream(root / "boards/general.html", std::ios::app) << "extra";
    std::ofstream(root / "mail/name-626f62.json") << "{}";
    EXPECT_FALSE(verify_publication(input, destination, report, ReservationPolicy::IGNORE));
    EXPECT_EQ(report.errors(), before + 3);
    std::ostringstream output;
    std::ostringstream errors;
    report.print(7, output, errors);
    EXPECT_NE(errors.str().find("artifact=index reason=BYTE_MISMATCH"), std::string::npos);
    EXPECT_NE(errors.str().find("artifact=html reason=BYTE_MISMATCH"), std::string::npos);
    EXPECT_NE(errors.str().find("verify mail mailbox=1 header=0"), std::string::npos);
    EXPECT_EQ(errors.str().find("626f62"), std::string::npos);
    EXPECT_EQ(errors.str().find("private-data"), std::string::npos);
    EXPECT_TRUE(disk::is_directory(root / ".rots-txn-badsites.json", error));
}
} // namespace
