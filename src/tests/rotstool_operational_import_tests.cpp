#include "../storage_fs/tests/storage_fixture.h"
#include "operational_import_report.h"
#include "rotstool_command.h"
#include <gtest/gtest.h>
#include <sstream>

namespace rotstool::operational {
namespace {
    using namespace rots::persistence_codec;
    using namespace rots::storage_fs;
    using rots::storage_ports::StoreError;

    TEST(OperationalImportReport, LocatesIndependentFailuresInTheOriginalFiles)
    {
        ImportReport report;
        DecodeIssues kills;
        kills.report({ 3, 56 }, DecodeField::VICTIM, DecodeReason::NONPOSITIVE_ID);
        DecodeIssues bans;
        bans.report({ 7, 96 }, DecodeField::LEVEL, DecodeReason::INVALID_VALUE);
        report.collect({ Store::KILLS }, kills);
        report.collect({ Store::BANS }, bans);
        std::ostringstream out;
        std::ostringstream err;
        report.print(1, out, err);
        EXPECT_NE(err.str().find("kills row=3 byte=56 field=victim reason=NONPOSITIVE_ID"), std::string::npos);
        EXPECT_NE(err.str().find("bans group=7 byte=96 field=level reason=UNKNOWN_BAN_LEVEL"), std::string::npos);
        EXPECT_NE(out.str().find("errors=2 omitted=0"), std::string::npos);
        EXPECT_NE(out.str().find("scan=complete"), std::string::npos);
        EXPECT_NE(err.str().find("empty destination"), std::string::npos);
    }

    TEST(OperationalImportReport, CapsDetailsButRetainsRollbackAndOriginalFailure)
    {
        ImportReport report;
        DecodeIssues issues;
        for (std::size_t index = 1; index <= 100; ++index) {
            issues.report({ index, index * 24 }, DecodeField::KILLER, DecodeReason::NONPOSITIVE_ID);
        }
        issues.complete = false;
        report.collect({ Store::KILLS }, issues);
        DecodeIssues bans;
        bans.report({ 1, 0 }, DecodeField::LEVEL, DecodeReason::INVALID_VALUE);
        report.collect({ Store::BANS }, bans);
        report.targets.push_back({ Store::MAIL, 1 });
        report.bind(Phase::COMMIT, { });
        report.record({ FileScope::BATCH, 1, "publish", StoreError::IO_FAILURE, 5 });
        report.record({ FileScope::BATCH, 1, "rollback", StoreError::RECOVERY_REQUIRED, 9 });
        std::ostringstream out;
        std::ostringstream err;
        report.print(4, out, err);
        EXPECT_NE(out.str().find("errors=103 omitted=1 "), std::string::npos);
        EXPECT_NE(out.str().find("kills_errors=100 bans_errors=1"), std::string::npos);
        EXPECT_NE(out.str().find("scan=incomplete"), std::string::npos);
        EXPECT_NE(err.str().find("row=100 "), std::string::npos);
        EXPECT_EQ(err.str().find("UNKNOWN_BAN_LEVEL"), std::string::npos);
        EXPECT_NE(err.str().find("mail mailbox=1 target=1 operation=publish"), std::string::npos);
        EXPECT_NE(err.str().find("operation=rollback"), std::string::npos);
        EXPECT_NE(err.str().find("Preserve"), std::string::npos);
        err.exceptions(std::ios::badbit);
        try {
            err.setstate(std::ios::badbit);
        } catch (const std::ios_base::failure&) {
        }
        std::ostringstream retry_summary;
        EXPECT_NO_THROW(report.print(4, retry_summary, err));
        EXPECT_NE(retry_summary.str().find("exit=4 publication=uncertain"), std::string::npos);
    }
    namespace disk = std::filesystem;

    // Run the real command against a fresh offline snapshot and isolated scratch root.
    class OperationalImport : public rots::storage_fs::testing_support::ScratchTree {
    protected:
        // Start with a complete snapshot containing no rows, plus a private output directory.
        void SetUp() override
        {
            ASSERT_NO_FATAL_FAILURE(ScratchTree::SetUp());
            disk::create_directories(root / "input/boards");
            disk::create_directories(root / "input/misc");
            disk::create_directory(root / "output");
            disk::permissions(root / "output", disk::perms::owner_all);
            for (const auto* name : { "plrmail", "pklist", "badsites" }) {
                ASSERT_TRUE(std::ofstream(root / "input/misc" / name, std::ios::binary));
            }
            args = { "operational", "import", "--source", (root / "input").string(),
                "--destination", (root / "output").string(), "--producer", "jammy-i386" };
        }

        int run()
        {
            return run_rotstool(args, summary, errors);
        }

        std::vector<std::string> args; // Invocation for this disposable pair of roots.
        std::ostringstream summary; // Machine-readable status.
        std::ostringstream errors; // Operator diagnostics.
    };

    TEST(OperationalImportHelp, DescribesEveryRequiredArgument)
    {
        std::ostringstream out;
        std::ostringstream err;
        EXPECT_EQ(run_rotstool({ "help", "operational", "import" }, out, err), 0);
        EXPECT_NE(out.str().find("operational import --source <snapshot> --destination <scratch> --producer jammy-i386"), std::string::npos);
        EXPECT_TRUE(err.str().empty());
    }

    TEST_F(OperationalImport, RefusesBadArgumentsWithoutEchoingValues)
    {
        const auto valid = args;
        args.insert(args.end(), { "--source", "PRIVATE\nmarker" });
        EXPECT_EQ(run(), 2);
        args = valid;
        args.push_back("--PRIVATE");
        EXPECT_EQ(run(), 2);
        args = valid;
        args.pop_back();
        EXPECT_EQ(run(), 2);
        args.pop_back();
        EXPECT_EQ(run(), 1);
        args = valid;
        args.back() = "PRIVATE";
        EXPECT_EQ(run(), 1);
        EXPECT_EQ(errors.str().find("PRIVATE"), std::string::npos);
        EXPECT_TRUE(disk::is_empty(root / "output"));
    }

    TEST_F(OperationalImport, PublishesEmptyCollectionsOnceAndRefusesReplay)
    {
        std::ofstream(root / "input/boards/mail.boa") << "PRIVATE";
        std::ofstream(root / "input/boards/general.html") << "STALE";
        ASSERT_EQ(run(), 0) << errors.str();
        EXPECT_EQ(bytes("output/pklist.json"), R"({"schema_version":1,"entries":[]})");
        EXPECT_EQ(bytes("output/badsites.json"), R"({"schema_version":1,"entries":[]})");
        EXPECT_FALSE(present("output/boards"));
        EXPECT_FALSE(present("output/mail"));
        EXPECT_NE(errors.str().find("reason=EXCLUDED"), std::string::npos);
        EXPECT_NE(errors.str().find("vnum=1104 reason=ABSENT"), std::string::npos);
        EXPECT_NE(summary.str().find("verification=passed"), std::string::npos);
        std::ofstream(root / "output/badsites.json") << "preserve";
        EXPECT_EQ(run(), 1);
        EXPECT_EQ(bytes("output/badsites.json"), "preserve");
    }

    TEST_F(OperationalImport, ContinuesIndependentStoresAndProtectsBothTrees)
    {
        std::ofstream(root / "input/misc/pklist", std::ios::binary) << std::string(72, '\0');
        std::ofstream(root / "input/misc/badsites") << "no PRIVATE 89 USER";
        ASSERT_EQ(run(), 1);
        EXPECT_NE(errors.str().find("kills row=3 byte=56 field=victim"), std::string::npos);
        EXPECT_NE(errors.str().find("bans group=1 byte=0 field=level"), std::string::npos);
        EXPECT_EQ(errors.str().find("PRIVATE"), std::string::npos);
        EXPECT_EQ(summary.str().find("PRIVATE"), std::string::npos);
        EXPECT_EQ(errors.str().find(root.string()), std::string::npos);
        EXPECT_TRUE(disk::is_empty(root / "output"));
        EXPECT_EQ(bytes("input/misc/badsites"), "no PRIVATE 89 USER");
    }

    TEST_F(OperationalImport, RefusesUnrecognizedBoardsMissingFilesAndReservations)
    {
        const auto extra = root / "input/boards/unknown.boa";
        std::ofstream(extra) << "PRIVATE";
        EXPECT_EQ(run(), 1);
        ASSERT_TRUE(disk::remove(extra));
        const auto reservation = root / "output/.rots-txn-leftover";
        ASSERT_TRUE(disk::create_directory(reservation));
        EXPECT_EQ(run(), 1);
        ASSERT_TRUE(disk::remove(reservation));
        for (const auto* name : { "plrmail", "pklist", "badsites" }) {
            const auto file = root / "input/misc" / name;
            ASSERT_TRUE(disk::remove(file));
            EXPECT_EQ(run(), 1) << name;
            ASSERT_TRUE(std::ofstream(file));
        }
        EXPECT_TRUE(disk::is_empty(root / "output"));
    }

    TEST_F(OperationalImport, RefusesAliasesAndDescendantsEvenWhenEmpty)
    {
        const auto valid = args;
        args[5] = args[3];
        EXPECT_EQ(run(), 1);
        args[5] = (root / "input/boards").string();
        disk::permissions(root / "input/boards", disk::perms::owner_all);
        errors.str("");
        EXPECT_EQ(run(), 1);
        EXPECT_NE(errors.str().find("ROOTS_OVERLAP_OR_IDENTITY_UNKNOWN"), std::string::npos);
        EXPECT_TRUE(disk::is_empty(root / "input/boards"));
        args = valid;
        args[5] = root.string();
        EXPECT_EQ(run(), 1);
        args = valid;
        args[3] = "input";
        EXPECT_EQ(run(), 1);
#ifndef _WIN32
        disk::create_directory_symlink(root / "input", root / "alias");
        args[3] = (root / "alias").string();
        EXPECT_EQ(run(), 1);
        args = valid;
        disk::permissions(root / "output", disk::perms::group_read, disk::perm_options::add);
        EXPECT_EQ(run(), 1);
#endif
        EXPECT_TRUE(disk::is_empty(root / "output"));
    }
} // namespace
} // namespace rotstool::operational
