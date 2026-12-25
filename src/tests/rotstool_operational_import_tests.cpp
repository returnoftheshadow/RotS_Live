#include "../storage_fs/tests/storage_fixture.h"
#include "operational_import_report.h"
#include "rots/persistence_codec/operational_limits.h"
#include "rotstool_command.h"
#include <cstdint>
#include <fstream>
#include <gtest/gtest.h>
#include <initializer_list>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace rotstool::operational {
namespace {
    using namespace rots::persistence_codec;
    using namespace rots::storage_fs;
    using rots::storage_ports::StoreError;

    TEST(OperationalImportReport, LocatesIndependentFailuresInTheOriginalFiles)
    {
        ImportReport report;
        DecodeIssues kills;
        kills.report({ 3, 56 }, DecodeField::VICTIM, DecodeReason::NEGATIVE_ID);
        DecodeIssues bans;
        bans.report({ 7, 96 }, DecodeField::LEVEL, DecodeReason::INVALID_VALUE);
        report.collect({ Store::KILLS }, kills);
        report.collect({ Store::BANS }, bans);
        std::ostringstream out;
        std::ostringstream err;
        report.print(1, out, err);
        EXPECT_NE(err.str().find("kills row=3 byte=56 field=victim reason=NEGATIVE_ID"), std::string::npos);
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
            issues.report({ index, index * 24 }, DecodeField::KILLER, DecodeReason::NEGATIVE_ID);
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

    // Build a native name from explicit code units, so the expectation holds on every platform.
    disk::path native_name(std::initializer_list<unsigned int> codes)
    {
        disk::path::string_type units;
        for (const unsigned int code : codes) {
            units.push_back(static_cast<disk::path::value_type>(code));
        }
        return disk::path(units);
    }

    TEST(OperationalImportReport, EscapesEveryUnitThatCouldForgeOrSplitALine)
    {
        ImportReport report;
        report.bind(Phase::SOURCE, { Store::BOARDS }, "boards");
        // "odd", ESC, space, backslash, LF, then the two UTF-8 bytes of e-acute.
        const disk::path child = native_name({ 'o', 'd', 'd', 0x1b, ' ', '\\', '\n', 0xc3, 0xa9 });
        report.record({ FileScope::LISTING, 2, "list_name", StoreError::INVALID_ARGUMENT, 0, child.native() });
        std::ostringstream out;
        std::ostringstream err;
        report.print(1, out, err);
        EXPECT_NE(err.str().find("ERROR source boards file=boards/odd\\x1b\\x20\\x5c\\x0a\\xc3\\xa9 child=2 operation=list_name"),
            std::string::npos)
            << err.str();
        EXPECT_EQ(out.str().find("file="), std::string::npos);
    }

    TEST(OperationalImportReport, NamesOnlyInputsAndMarksATruncatedPath)
    {
        ImportReport report;
        report.bind(Phase::SOURCE, { Store::BOARDS }, "boards");
        const disk::path child(std::string(600, 'a'));
        report.record({ FileScope::LISTING, 1, "list_name", StoreError::INVALID_ARGUMENT, 0, child.native() });
        report.record({ FileScope::ROOT, 0, "root", StoreError::INVALID_ARGUMENT, 0 });
        report.targets.push_back({ Store::MAIL, 1 });
        report.bind(Phase::STAGE, report.targets.front());
        report.record({ FileScope::BATCH, 1, "write", StoreError::IO_FAILURE, 5 });
        const disk::path output(".rots-txn-name-626f62.json");
        const FileIssue refused { FileScope::LISTING, 2, "list_name", StoreError::INVALID_ARGUMENT,
            0, output.native() };
        for (const Phase phase : { Phase::DESTINATION, Phase::VERIFY }) {
            report.bind(phase, { });
            report.record(refused);
        }
        std::ostringstream out;
        std::ostringstream err;
        report.print(1, out, err);
        const std::string kept = "file=boards/" + std::string(255, 'a') + "... child=1 ";
        EXPECT_NE(err.str().find(kept), std::string::npos) << err.str();
        EXPECT_NE(err.str().find("ERROR source boards operation=root"), std::string::npos);
        EXPECT_NE(err.str().find("ERROR stage mail mailbox=1 target=1 operation=write"), std::string::npos);
        const std::string lines = err.str();
        EXPECT_NE(lines.find("ERROR destination command child=2 operation=list_name"),
            std::string::npos)
            << lines;
        EXPECT_NE(lines.find("ERROR verify command child=2 operation=list_name"),
            std::string::npos);
        EXPECT_EQ(lines.find("626f62"), std::string::npos);
    }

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
            for (const char* name : { "plrmail", "pklist", "badsites" }) {
                ASSERT_TRUE(std::ofstream(root / "input/misc" / name, std::ios::binary));
            }
            args = { "operational", "import", "--source", (root / "input").string(),
                "--destination", (root / "output").string(), "--producer", "jammy-i386" };
        }

        int run()
        {
            return run_rotstool(args, summary, errors);
        }

        // Expect one refused board entry and an untouched destination, then remove the entry.
        void expect_board_refusal(const disk::path& entry, const std::string& line)
        {
            summary.str("");
            errors.str("");
            EXPECT_EQ(run(), 1) << line;
            EXPECT_NE(errors.str().find(line), std::string::npos) << errors.str();
            EXPECT_EQ(errors.str().find("PRIVATE"), std::string::npos);
            const std::string status = summary.str();
            EXPECT_NE(status.find("publication=none cleanup=clean verification=not_run scan=incomplete errors=1 "),
                std::string::npos)
                << status;
            EXPECT_NE(status.find(" boards_errors=1 "), std::string::npos) << status;
            EXPECT_EQ(status.find("PRIVATE"), std::string::npos);
            std::error_code error;
            const bool output_empty = disk::is_empty(root / "output", error);
            EXPECT_FALSE(error) << error.message();
            EXPECT_TRUE(output_empty);
            disk::remove(entry, error);
            ASSERT_FALSE(error) << line;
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
        const std::vector<std::string> valid = args;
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
        EXPECT_NE(errors.str().find("SKIP boards file=boards/general.boa vnum=1104 reason=ABSENT\n"), std::string::npos);
        EXPECT_NE(errors.str().find("SKIP boards file=boards/mail.boa reason=EXCLUDED\n"), std::string::npos);
        EXPECT_NE(summary.str().find("verification=passed"), std::string::npos);
        std::ofstream(root / "output/badsites.json") << "preserve";
        EXPECT_EQ(run(), 1);
        EXPECT_EQ(bytes("output/badsites.json"), "preserve");
    }

    // Two legacy encodings that produce the same portable empty body.
    enum class PostBody {
        DRAFT, // No bytes in the input.
        EMPTY // One NUL terminator.
    };

    // The fixture uses single-byte values in little-endian words. A completed
    // empty post carries a terminator, while a draft has no body bytes at all.
    std::string empty_post(char number, PostBody body)
    {
        std::string post(28, '\0');
        post[4] = number;
        post[20] = 8;
        post.append("PRIVATE\0", 8);
        if (body == PostBody::EMPTY) {
            post[24] = 1;
            post += '\0';
        }
        return post;
    }

    // Keep the complete warning sequence so duplicate or missing lines fail the comparison.
    std::string warning_lines(const std::string& diagnostics)
    {
        std::istringstream input(diagnostics);
        std::string warnings;
        std::string line;
        while (std::getline(input, line)) {
            if (line.rfind("WARN ", 0) == 0) {
                warnings += line;
                warnings += '\n';
            }
        }
        return warnings;
    }

    TEST_F(OperationalImport, WarnsOnlyForDraftsAndVerifiesTheSameFilesAsCompletedEmptyPosts)
    {
        const disk::path input = root / "input/boards/general.boa";
        const std::string header("\x03\0\0\0\x0c\0\0\0", 8);
        std::string drafts = header;
        drafts += empty_post(2, PostBody::DRAFT);
        drafts += empty_post(5, PostBody::EMPTY);
        drafts += empty_post(9, PostBody::DRAFT);
        std::ofstream(input, std::ios::binary) << drafts;
        ASSERT_EQ(run(), 0) << errors.str();
        const std::string status = summary.str();
        const std::string diagnostics = errors.str();
        EXPECT_NE(status.find("verification=passed scan=complete errors=0 omitted=0 posts=3"), std::string::npos);
        EXPECT_NE(status.find("drafts=2"), std::string::npos);
        EXPECT_EQ(status.find("WARN"), std::string::npos);
        EXPECT_EQ(diagnostics.find("PRIVATE"), std::string::npos);
        const std::string warnings = warning_lines(diagnostics);
        EXPECT_EQ(warnings, "WARN boards file=boards/general.boa vnum=1104 post=1 message=2 reason=DRAFT_AS_EMPTY\n"
                            "WARN boards file=boards/general.boa vnum=1104 post=3 message=9 reason=DRAFT_AS_EMPTY\n");

        std::string completed = header;
        completed += empty_post(2, PostBody::EMPTY);
        completed += empty_post(5, PostBody::EMPTY);
        completed += empty_post(9, PostBody::EMPTY);
        std::ofstream(input, std::ios::binary) << completed;
        disk::rename(root / "output", root / "drafts");
        disk::create_directory(root / "output");
        disk::permissions(root / "output", disk::perms::owner_all);
        summary.str("");
        errors.str("");
        ASSERT_EQ(run(), 0) << errors.str();
        EXPECT_EQ(errors.str().find("WARN"), std::string::npos);
        EXPECT_NE(summary.str().find("drafts=0"), std::string::npos);
        for (const char* file : { "1104.json", "general.index", "general.html" }) {
            EXPECT_EQ(bytes(disk::path("output/boards") / file), bytes(disk::path("drafts/boards") / file)) << file;
        }
    }

    TEST_F(OperationalImport, ReportsEveryDraftWithoutConsumingErrorDetails)
    {
        // 101 posts, counter 101, with message numbers descending in display order.
        std::string board("\x65\0\0\0\x65\0\0\0", 8);
        for (int number = 101; number > 0; --number) {
            board += empty_post(static_cast<char>(number), PostBody::DRAFT);
        }
        std::ofstream(root / "input/boards/general.boa", std::ios::binary) << board;
        // The earlier catalog entry reuses a message number from the general board.
        std::string immort("\x01\0\0\0\x05\0\0\0", 8);
        immort += empty_post(5, PostBody::DRAFT);
        std::ofstream(root / "input/boards/immort.boa", std::ios::binary) << immort;
        std::ofstream bans(root / "input/misc/badsites");
        for (int group = 0; group < 101; ++group) {
            bans << "bad PRIVATE_SITE 4 Ada\n";
        }
        bans.close();
        ASSERT_EQ(run(), 1);
        EXPECT_NE(summary.str().find("errors=101 omitted=1"), std::string::npos);
        EXPECT_NE(summary.str().find("drafts=102"), std::string::npos);
        const std::string diagnostics = errors.str();
        std::string expected = "WARN boards file=boards/immort.boa vnum=1106 post=1 message=5 reason=DRAFT_AS_EMPTY\n";
        for (int position = 1; position <= 101; ++position) {
            expected += "WARN boards file=boards/general.boa vnum=1104 post=";
            expected += std::to_string(position);
            expected += " message=";
            expected += std::to_string(102 - position);
            expected += " reason=DRAFT_AS_EMPTY\n";
        }

        EXPECT_EQ(warning_lines(diagnostics), expected);
        EXPECT_NE(diagnostics.find("bans file=misc/badsites group=100 "), std::string::npos);
        EXPECT_EQ(diagnostics.find("PRIVATE"), std::string::npos);
        EXPECT_TRUE(disk::is_empty(root / "output"));
    }

    // One header block addressed to Bob, linking to next (-2 ends the letter).
    std::string mail_header(std::int32_t next)
    {
        std::string block(100, '\0');
        block.replace(0, 4, "\xff\xff\xff\xff", 4);
        for (std::size_t index = 0; index < 4; ++index) {
            block[4 + index] = static_cast<char>((static_cast<std::uint32_t>(next) >> (8 * index)) & 0xff);
        }
        block.replace(8, 3, "Ada");
        block.replace(24, 3, "Bob");
        block.replace(44, 2, "Hi");
        return block;
    }

    // A deleted then last marker written big-endian, followed by private text.
    std::string big_endian_relic()
    {
        std::string relic(100, '\0');
        relic.replace(0, 8, "\xff\xff\xff\xfd\xff\xff\xff\xfe", 8);
        relic.replace(8, 13, "PRIVATE_RELIC");
        return relic;
    }

    TEST_F(OperationalImport, WarnsForAnUnlinkedUnknownMailBlockWithoutPrintingItsPayload)
    {
        const std::string relic = big_endian_relic();
        const disk::path input = root / "input/misc/plrmail";
        const std::string unlinked_letter = mail_header(-2);
        const std::string unlinked = relic + unlinked_letter;
        std::ofstream(input, std::ios::binary) << unlinked;
        const int skipped_exit = run();
        ASSERT_EQ(skipped_exit, 0) << errors.str();
        const std::string status = summary.str();
        EXPECT_NE(status.find("verification=passed scan=complete errors=0 omitted=0 posts=0 letters=1"), std::string::npos);
        EXPECT_NE(status.find("drafts=0 ignored_blocks=1 skipped_files=0\n"), std::string::npos);
        const std::string diagnostics = errors.str();
        const std::string warnings = warning_lines(diagnostics);
        EXPECT_EQ(warnings, "WARN mail file=misc/plrmail block=0 reason=UNKNOWN_BLOCK_IGNORED\n");
        EXPECT_EQ(diagnostics.find("PRIVATE"), std::string::npos);
        EXPECT_EQ(status.find("PRIVATE"), std::string::npos);

        const std::string linking_letter = mail_header(100);
        const std::string linked = linking_letter + relic;
        std::ofstream(input, std::ios::binary) << linked;
        const disk::path output = root / "output";
        const disk::path imported = root / "imported";
        disk::rename(output, imported);
        disk::create_directory(output);
        disk::permissions(output, disk::perms::owner_all);
        summary.str("");
        errors.str("");
        const int refused_exit = run();
        ASSERT_EQ(refused_exit, 1);
        const std::string refusal = errors.str();
        const char* const link_refusal = "ERROR validate mail file=misc/plrmail byte=0 block=100 field=mail_link";
        EXPECT_NE(refusal.find(link_refusal), std::string::npos) << refusal;
        const std::string refusal_warnings = warning_lines(refusal);
        EXPECT_EQ(refusal_warnings, "");
        const std::string refusal_status = summary.str();
        EXPECT_NE(refusal_status.find("mail_errors=1 "), std::string::npos);
        EXPECT_NE(refusal_status.find("ignored_blocks=0 skipped_files=0\n"), std::string::npos);
        EXPECT_EQ(refusal.find("PRIVATE"), std::string::npos);
        EXPECT_TRUE(disk::is_empty(output));
    }

    TEST_F(OperationalImport, ReportsEverySkippedMailBlockWithoutConsumingErrorDetails)
    {
        const std::string relic = big_endian_relic();
        const std::string letter = mail_header(-2);
        const std::string mail = relic + letter + relic;
        std::ofstream(root / "input/misc/plrmail", std::ios::binary) << mail;
        std::ofstream bans(root / "input/misc/badsites");
        for (int group = 0; group < 101; ++group) {
            bans << "bad PRIVATE_SITE 4 Ada\n";
        }
        bans.close();
        const int exit_code = run();
        ASSERT_EQ(exit_code, 1);
        const std::string status = summary.str();
        EXPECT_NE(status.find("errors=101 omitted=1"), std::string::npos);
        EXPECT_NE(status.find("letters=1 "), std::string::npos);
        EXPECT_NE(status.find("ignored_blocks=2 skipped_files=0\n"), std::string::npos);
        const std::string diagnostics = errors.str();
        const std::string warnings = warning_lines(diagnostics);
        EXPECT_EQ(warnings,
            "WARN mail file=misc/plrmail block=0 reason=UNKNOWN_BLOCK_IGNORED\n"
            "WARN mail file=misc/plrmail block=200 reason=UNKNOWN_BLOCK_IGNORED\n");
        EXPECT_NE(diagnostics.find("bans file=misc/badsites group=100 "), std::string::npos) << diagnostics;
        EXPECT_EQ(diagnostics.find("PRIVATE"), std::string::npos);
        const disk::path output = root / "output";
        EXPECT_TRUE(disk::is_empty(output));
    }

    TEST_F(OperationalImport, WarnsForNoSkippedMailBlockWhenTheMailFileIsRefused)
    {
        const std::string relic = big_endian_relic();
        std::string letter = mail_header(-2);
        // Zero the body's first bytes so the letter has an empty body.
        letter.replace(44, 2, 2, '\0');
        const std::string mail = relic + letter;
        std::ofstream(root / "input/misc/plrmail", std::ios::binary) << mail;
        const int exit_code = run();
        ASSERT_EQ(exit_code, 1);
        const std::string diagnostics = errors.str();
        const char* const body_refusal = "ERROR validate mail file=misc/plrmail byte=100 block=100 field=mail_body";
        EXPECT_NE(diagnostics.find(body_refusal), std::string::npos) << diagnostics;
        const std::string warnings = warning_lines(diagnostics);
        EXPECT_EQ(warnings, "");
        const std::string status = summary.str();
        EXPECT_NE(status.find("ignored_blocks=0 skipped_files=0\n"), std::string::npos);
        EXPECT_EQ(diagnostics.find("PRIVATE"), std::string::npos);
    }

    TEST_F(OperationalImport, PublishesAndCountsAKillWithoutAPlayerKiller)
    {
        // Killer 0, victim 42, levels 12 and 30, 480 points won and lost.
        constexpr char FOLLOWER_KILL[] = "\x05\x00\x00\x00\x00\x00\x00\x00\x2a\x00\x00\x00"
                                         "\x0c\x1e\x00\x00\xe0\x01\x00\x00\x20\xfe\xff\xff";
        const std::string kills(FOLLOWER_KILL, sizeof(FOLLOWER_KILL) - 1);
        std::ofstream(root / "input/misc/pklist", std::ios::binary) << kills;
        const int exit_code = run();
        ASSERT_EQ(exit_code, 0) << errors.str();
        EXPECT_EQ(bytes("output/pklist.json"), R"({"schema_version":1,"entries":[)"
                                               R"({"victim":42,"occurred_at":5,"killer_level":12,"victim_level":30,"killer_points":480,"victim_points":-480}]})");
        const std::string status = summary.str();
        EXPECT_NE(status.find("verification=passed scan=complete errors=0 "), std::string::npos) << status;
        EXPECT_NE(status.find(" kills=1 "), std::string::npos) << status;
        EXPECT_NE(status.find(" kills_without_player_killer=1 "), std::string::npos) << status;
    }

    TEST_F(OperationalImport, PublishesAndCountsKillsWhosePlayersAnOlderServerLost)
    {
        // Killer 7 and victim 0, then both 0. Levels 12 and 30, 480 points won and lost.
        constexpr char LOST_PLAYERS[] = "\x05\x00\x00\x00\x07\x00\x00\x00\x00\x00\x00\x00"
                                        "\x0c\x1e\x00\x00\xe0\x01\x00\x00\x20\xfe\xff\xff"
                                        "\x06\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
                                        "\x0c\x1e\x00\x00\xe0\x01\x00\x00\x20\xfe\xff\xff";
        const std::string kills(LOST_PLAYERS, sizeof(LOST_PLAYERS) - 1);
        std::ofstream(root / "input/misc/pklist", std::ios::binary) << kills;
        const int exit_code = run();
        ASSERT_EQ(exit_code, 0) << errors.str();
        EXPECT_EQ(bytes("output/pklist.json"), R"({"schema_version":1,"entries":[)"
                                               R"({"killer":7,"occurred_at":5,"killer_level":12,"victim_level":30,"killer_points":480,"victim_points":-480},)"
                                               R"({"occurred_at":6,"killer_level":12,"victim_level":30,"killer_points":480,"victim_points":-480}]})");
        const std::string status = summary.str();
        EXPECT_NE(status.find("verification=passed scan=complete errors=0 "), std::string::npos) << status;
        EXPECT_NE(status.find(" kills_without_player_killer=1 kills_without_victim=2 "), std::string::npos) << status;
    }

    TEST_F(OperationalImport, RefusesAnAllZeroKillRow)
    {
        const std::string blank_row(24, '\0');
        std::ofstream(root / "input/misc/pklist", std::ios::binary) << blank_row;
        const int exit_code = run();
        EXPECT_EQ(exit_code, 1);
        const std::string diagnostics = errors.str();
        EXPECT_NE(diagnostics.find("ERROR validate kills file=misc/pklist row=1 byte=0 field=record reason=INVALID_VALUE\n"), std::string::npos) << diagnostics;
        std::error_code error;
        EXPECT_TRUE(disk::is_empty(root / "output", error));
        EXPECT_FALSE(error) << error.message();
    }

    TEST_F(OperationalImport, ContinuesIndependentStoresAndProtectsBothTrees)
    {
        std::ofstream(root / "input/misc/pklist", std::ios::binary) << std::string(72, '\xff');
        std::ofstream(root / "input/misc/badsites") << "no PRIVATE 89 USER";
        ASSERT_EQ(run(), 1);
        EXPECT_NE(errors.str().find("ERROR validate kills file=misc/pklist row=3 byte=56 field=victim"), std::string::npos);
        EXPECT_NE(errors.str().find("ERROR validate bans file=misc/badsites group=1 byte=0 field=level"), std::string::npos);
        EXPECT_EQ(summary.str().find("file="), std::string::npos);
        EXPECT_EQ(errors.str().find("PRIVATE"), std::string::npos);
        EXPECT_EQ(summary.str().find("PRIVATE"), std::string::npos);
        EXPECT_EQ(errors.str().find(root.string()), std::string::npos);
        EXPECT_TRUE(disk::is_empty(root / "output"));
        EXPECT_EQ(bytes("input/misc/badsites"), "no PRIVATE 89 USER");
    }

    // Every regular file under dir, relative to dir, with its bytes.
    std::map<std::string, std::string> tree(const disk::path& dir)
    {
        std::map<std::string, std::string> files;
        std::error_code error;
        disk::recursive_directory_iterator walk(dir, error);
        EXPECT_FALSE(error) << error.message();
        for (const disk::directory_entry& entry : walk) {
            if (entry.is_regular_file(error)) {
                std::ifstream input(entry.path(), std::ios::binary);
                std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
                const disk::path relative = entry.path().lexically_relative(dir);
                std::string name = relative.generic_string();
                files.emplace(std::move(name), std::move(bytes));
            }
            EXPECT_FALSE(error) << error.message();
        }
        return files;
    }

    TEST_F(OperationalImport, SkipsLeftoverBoardFilesAndConvertsOnlyTheCatalogue)
    {
        std::string board("\x01\0\0\0\x05\0\0\0", 8);
        board += empty_post(5, PostBody::EMPTY);
        std::ofstream(root / "input/boards/immort.boa", std::ios::binary) << board;
        ASSERT_EQ(run(), 0) << errors.str();
        EXPECT_NE(summary.str().find(" skipped_files=0\n"), std::string::npos) << summary.str();
        std::error_code error;
        disk::rename(root / "output", root / "baseline", error);
        ASSERT_FALSE(error) << error.message();
        disk::create_directory(root / "output", error);
        ASSERT_FALSE(error) << error.message();
        disk::permissions(root / "output", disk::perms::owner_all, error);
        ASSERT_FALSE(error) << error.message();

        // A backup, the mail projections, a renamed board-format mail set and a name with a space.
        for (const char* name : { "immort.bak", "mail.boa", "mail.html", "mail.index", "mail_bugged.boa",
                 "mail_bugged.html", "mail_bugged.index", "general.boa.old copy" }) {
            std::ofstream(root / "input/boards" / name, std::ios::binary) << board << "PRIVATE";
        }
        // Reading either of these would fail the run: one exceeds the per-file read limit, and
        // the other cannot be opened where file permissions are enforced.
        disk::resize_file(root / "input/boards/immort.bak", MAX_LEGACY_BYTES + 1, error);
        ASSERT_FALSE(error) << error.message();
        disk::permissions(root / "input/boards/mail_bugged.boa", disk::perms::none, error);
        ASSERT_FALSE(error) << error.message();
        summary.str("");
        errors.str("");
        ASSERT_EQ(run(), 0) << errors.str();
        const std::string diagnostics = errors.str();
        EXPECT_NE(diagnostics.find("SKIP boards file=boards/mail.boa reason=EXCLUDED\n"
                                   "SKIP boards file=boards/mail.html reason=EXCLUDED\n"
                                   "SKIP boards file=boards/mail.index reason=EXCLUDED\n"
                                   "SKIP boards file=boards/general.boa.old\\x20copy reason=UNCATALOGUED_BOARD_FILE\n"
                                   "SKIP boards file=boards/immort.bak reason=UNCATALOGUED_BOARD_FILE\n"
                                   "SKIP boards file=boards/mail_bugged.boa reason=UNCATALOGUED_BOARD_FILE\n"
                                   "SKIP boards file=boards/mail_bugged.html reason=UNCATALOGUED_BOARD_FILE\n"
                                   "SKIP boards file=boards/mail_bugged.index reason=UNCATALOGUED_BOARD_FILE\n"),
            std::string::npos)
            << diagnostics;
        EXPECT_EQ(diagnostics.find("ERROR"), std::string::npos) << diagnostics;
        EXPECT_EQ(diagnostics.find("PRIVATE"), std::string::npos);
        const std::string status = summary.str();
        EXPECT_NE(status.find("verification=passed scan=complete errors=0 omitted=0 posts=1 "), std::string::npos)
            << status;
        EXPECT_NE(status.find(" boards_errors=0 "), std::string::npos);
        EXPECT_NE(status.find(" drafts=0 ignored_blocks=0 skipped_files=5\n"), std::string::npos) << status;
        EXPECT_EQ(tree(root / "output"), tree(root / "baseline"));
    }

    TEST_F(OperationalImport, RefusesBoardEntriesThatBreakTheBoundaryRules)
    {
        const disk::path boards = root / "input/boards";
        for (const char* name : { "general.BOA", "Immort.html", "alkar.boa", "MAIL.index" }) {
            std::ofstream(boards / name) << "PRIVATE";
            ASSERT_NO_FATAL_FAILURE(expect_board_refusal(boards / name,
                std::string("ERROR source boards file=boards/") + name + " reason=BOARD_NAME_CASE_MISMATCH\n"));
        }
        std::error_code error;
        disk::create_directory(boards / "archive", error);
        ASSERT_FALSE(error) << error.message();
        ASSERT_NO_FATAL_FAILURE(expect_board_refusal(boards / "archive",
            "ERROR source boards file=boards/archive reason=UNEXPECTED_BOARD_DIRECTORY\n"));
        ASSERT_TRUE(std::ofstream(boards / "bad~name"));
        ASSERT_NO_FATAL_FAILURE(expect_board_refusal(boards / "bad~name",
            "ERROR source boards file=boards/bad~name child=1 operation=list_name reason=INVALID_ARGUMENT\n"));
        disk::create_directory(boards / ".rots-txn-general.boa", error);
        ASSERT_FALSE(error) << error.message();
        ASSERT_NO_FATAL_FAILURE(expect_board_refusal(boards / ".rots-txn-general.boa",
            "ERROR source boards file=boards/.rots-txn-general.boa child=1 operation=list_reservation reason=CONFLICT\n"));
#ifndef _WIN32
        // Creating a symbolic link on Windows needs a privilege a test host may lack.
        std::ofstream(root / "target") << "PRIVATE";
        disk::create_symlink(root / "target", boards / "link.bak", error);
        ASSERT_FALSE(error) << error.message();
        ASSERT_NO_FATAL_FAILURE(expect_board_refusal(boards / "link.bak",
            "ERROR source boards file=boards/link.bak child=1 operation=list_type reason=INVALID_ARGUMENT\n"));
        // Standard C++ cannot create a special file, so this case uses POSIX mkfifo.
        ASSERT_EQ(mkfifo((boards / "pipe.bak").c_str(), 0600), 0);
        ASSERT_NO_FATAL_FAILURE(expect_board_refusal(boards / "pipe.bak",
            "ERROR source boards file=boards/pipe.bak child=1 operation=list_type reason=INVALID_ARGUMENT\n"));
#endif
    }

    TEST_F(OperationalImport, RefusesMissingFilesAndDestinationReservations)
    {
        const disk::path reservation = root / "output/.rots-txn-leftover";
        ASSERT_TRUE(disk::create_directory(reservation));
        errors.str("");
        EXPECT_EQ(run(), 1);
        EXPECT_NE(errors.str().find("ERROR destination command child=1 operation=list_reservation"),
            std::string::npos)
            << errors.str();
        EXPECT_EQ(errors.str().find("file="), std::string::npos) << errors.str();
        EXPECT_EQ(errors.str().find("leftover"), std::string::npos);
        ASSERT_TRUE(disk::remove(reservation));
        for (const char* name : { "plrmail", "pklist", "badsites" }) {
            const disk::path file = root / "input/misc" / name;
            ASSERT_TRUE(disk::remove(file));
            errors.str("");
            EXPECT_EQ(run(), 1) << name;
            const std::string named = std::string("file=misc/") + name + " operation=target system=";
            EXPECT_NE(errors.str().find(named), std::string::npos) << errors.str();
            ASSERT_TRUE(std::ofstream(file));
        }
        EXPECT_TRUE(disk::is_empty(root / "output"));
    }

    TEST_F(OperationalImport, NamesADamagedMailFileWithoutItsContents)
    {
        // One header block with unterminated names and an invalid link, then a short file.
        std::string mail(4, '\xff');
        mail += std::string(96, 'P');
        std::ofstream(root / "input/misc/plrmail", std::ios::binary) << mail;
        ASSERT_EQ(run(), 1);
        const std::string diagnostics = errors.str();
        EXPECT_NE(diagnostics.find("ERROR validate mail file=misc/plrmail byte=0 block=0 field=mail_link reason=INVALID_VALUE\n"),
            std::string::npos)
            << diagnostics;
        EXPECT_EQ(diagnostics.find("PPP"), std::string::npos);
        EXPECT_EQ(diagnostics.find(root.string()), std::string::npos);
        std::ofstream(root / "input/misc/plrmail", std::ios::binary) << std::string(150, 'P');
        errors.str("");
        ASSERT_EQ(run(), 1);
        EXPECT_NE(errors.str().find("ERROR validate mail file=misc/plrmail block=100 field=file_size reason=TRUNCATED\n"),
            std::string::npos)
            << errors.str();
        EXPECT_TRUE(disk::is_empty(root / "output"));
    }

    TEST_F(OperationalImport, RefusesAliasesAndDescendantsEvenWhenEmpty)
    {
        const std::vector<std::string> valid = args;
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
