#include "../storage_fs/tests/storage_fixture.h"
#include "rots/persistence_codec/operational_limits.h"
#include "rots/storage_fs/ban_files.h"
#include "rots/storage_fs/board_files.h"
#include "rots/storage_fs/mail_files.h"
#include "rots/storage_fs/pkill_files.h"
#include "rotstool_command.h"
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// A finished operational import must load through the storage_fs adapters the server will use,
// and saving what they load must reproduce every published file, board projections included.
namespace rotstool::operational {
namespace {
    using namespace rots::persistence_codec;
    using namespace rots::storage_fs;
    using rots::storage_fs::testing_support::NEW_WITH_PARENTS;
    using rots::storage_ports::MailStore;
    using rots::storage_ports::StoreError;
    namespace disk = std::filesystem;

    // How many records each store carried through one round trip.
    struct RoundTripCounts {
        std::size_t boards = 0; // Board records loaded and saved again.
        std::size_t posts = 0; // Posts across those boards.
        std::size_t mailboxes = 0; // Mailbox files loaded and saved again.
        std::size_t letters = 0; // Letters across those mailboxes.
        std::size_t kills = 0; // Player-kill rows.
        std::size_t bans = 0; // Site restrictions.
    };

    // Every regular file under directory, keyed by its generic relative path and holding its bytes.
    std::map<std::string, std::string> files_under(const disk::path& directory)
    {
        std::map<std::string, std::string> files;
        std::error_code error;
        disk::recursive_directory_iterator walk(directory, error);
        EXPECT_FALSE(error) << error.message();
        const disk::recursive_directory_iterator end;
        for (; walk != end; walk.increment(error)) {
            const auto& entry = *walk;
            const bool regular = entry.is_regular_file(error);
            EXPECT_FALSE(error) << error.message();
            if (!regular) {
                continue;
            }
            const auto& path = entry.path();
            std::ifstream input(path, std::ios::binary);
            EXPECT_TRUE(input);
            const std::istreambuf_iterator<char> first(input);
            const std::istreambuf_iterator<char> last;
            std::string bytes(first, last);
            const auto relative = path.lexically_relative(directory);
            auto name = relative.generic_string();
            files.emplace(std::move(name), std::move(bytes));
        }
        EXPECT_FALSE(error) << error.message();
        return files;
    }

    // Relative paths present in only one tree or holding different bytes, in sorted order.
    std::vector<std::string> differing_files(const std::map<std::string, std::string>& left_files,
        const std::map<std::string, std::string>& right_files)
    {
        std::vector<std::string> differences;
        for (const auto& [name, bytes] : left_files) {
            const auto match = right_files.find(name);
            if (match == right_files.end() || match->second != bytes) {
                differences.push_back(name);
            }
        }

        for (const auto& [name, bytes] : right_files) {
            if (left_files.count(name) == 0) {
                differences.push_back(name);
            }
        }
        return differences;
    }

    // Immediate children of directory below the store root, or none when it was never written.
    std::vector<DirectoryEntry> children(const AtomicFileStore& files, const disk::path& directory)
    {
        const auto listing = files.list(directory);
        if (!listing) {
            EXPECT_EQ(*listing.error(), StoreError::NOT_FOUND) << directory;
            return { };
        }
        return *listing.value();
    }

    // The part of text before suffix, or nothing when text does not end with suffix.
    std::optional<std::string_view> before_suffix(std::string_view text, std::string_view suffix)
    {
        const auto text_size = text.size();
        const auto suffix_size = suffix.size();
        if (text_size <= suffix_size) {
            return std::nullopt;
        }
        const auto stem_size = text_size - suffix_size;
        const auto tail = text.substr(stem_size);
        if (tail != suffix) {
            return std::nullopt;
        }
        return text.substr(0, stem_size);
    }

    // The part of text after prefix, or nothing when text does not start with prefix.
    std::optional<std::string_view> after_prefix(std::string_view text, std::string_view prefix)
    {
        const auto prefix_size = prefix.size();
        const auto head = text.substr(0, prefix_size);
        if (head != prefix) {
            return std::nullopt;
        }
        return text.substr(prefix_size);
    }

    // Recover the board number from "<vnum>.json". Zero for any other name.
    std::int32_t board_number(std::string_view filename)
    {
        const auto stem = before_suffix(filename, ".json");
        if (!stem) {
            return 0;
        }
        const auto* first = stem->data();
        const auto* last = first + stem->size();
        std::int32_t vnum = 0;
        const auto parsed = std::from_chars(first, last, vnum);
        if (parsed.ec != std::errc() || parsed.ptr != last) {
            return 0;
        }
        return vnum;
    }

    // Undo mailbox_key for one file name: "id-<n>.json" or "name-<hex>.json". False for any
    // other name. For a name-<hex> file, out_name receives the decoded delivery name and must
    // outlive out_recipient.
    bool decode_mailbox_recipient(std::string_view filename, std::string& out_name,
        MailStore::Recipient& out_recipient)
    {
        const auto stem = before_suffix(filename, ".json");
        if (!stem) {
            return false;
        }

        if (const auto digits = after_prefix(*stem, "id-")) {
            const auto* first = digits->data();
            const auto* last = first + digits->size();
            std::uint64_t number = 0;
            const auto parsed = std::from_chars(first, last, number);
            if (parsed.ec != std::errc() || parsed.ptr != last || number == 0) {
                return false;
            }
            out_recipient = rots::domain_ids::PersistentId(number);
            return true;
        }

        const auto hex = after_prefix(*stem, "name-");
        if (!hex || hex->empty() || hex->size() % 2 != 0) {
            return false;
        }
        out_name.clear();
        for (std::size_t index = 0; index < hex->size(); index += 2) {
            const auto* first = hex->data() + index;
            const auto* last = first + 2;
            unsigned int byte = 0;
            const auto parsed = std::from_chars(first, last, byte, 16);
            if (parsed.ec != std::errc() || parsed.ptr != last) {
                return false;
            }
            out_name.push_back(static_cast<char>(byte));
        }
        out_recipient = std::string_view(out_name);
        return true;
    }

    // Load every record under converted through a fresh store and save it all into the empty
    // copy in one batch, as the importer publishes. Fails on any file under boards/ or mail/ that
    // the adapters do not own.
    void round_trip(const disk::path& converted, const disk::path& copy,
        rots::diagnostic_log::DiagnosticLogger& logger, RoundTripCounts& out_counts)
    {
        out_counts = { };
        AtomicFileStore source(converted, logger);
        AtomicFileStore destination(copy, logger);
        const BoardFiles loaded_boards(source, MAX_JSON_BYTES, NEW_WITH_PARENTS);
        const MailFiles loaded_mail(source, MAX_JSON_BYTES, NEW_WITH_PARENTS);
        const PkillFiles loaded_kills(source, MAX_JSON_BYTES, NEW_WITH_PARENTS);
        const BanFiles loaded_bans(source, MAX_JSON_BYTES, NEW_WITH_PARENTS);
        BoardFiles saved_boards(destination, MAX_JSON_BYTES, NEW_WITH_PARENTS);
        MailFiles saved_mail(destination, MAX_JSON_BYTES, NEW_WITH_PARENTS);
        PkillFiles saved_kills(destination, MAX_JSON_BYTES, NEW_WITH_PARENTS);
        BanFiles saved_bans(destination, MAX_JSON_BYTES, NEW_WITH_PARENTS);
        const auto opened = destination.begin_write();
        ASSERT_TRUE(opened);
        auto& batch = **opened.value();

        const auto board_entries = children(source, "boards");
        for (const auto& entry : board_entries) {
            ASSERT_FALSE(entry.directory);
            const auto leaf = entry.key.filename();
            const auto filename = leaf.string();
            const auto vnum = board_number(filename);
            if (vnum == 0) {
                // save_board rebuilds both projections; the tree comparison checks them.
                const auto extension = leaf.extension();
                ASSERT_TRUE(extension == ".index" || extension == ".html") << filename;
                continue;
            }
            const auto board = loaded_boards.load_board(vnum);
            ASSERT_TRUE(board) << filename;
            const auto& records = *board.value();
            const auto staged = saved_boards.save_board(batch, vnum, records);
            ASSERT_TRUE(staged) << filename;
            ++out_counts.boards;
            out_counts.posts += records.entries.size();
        }

        // Mailbox file names encode players' names, so failures give only the position.
        const auto mail_entries = children(source, "mail");
        std::size_t position = 0;
        for (const auto& entry : mail_entries) {
            ++position;
            ASSERT_FALSE(entry.directory) << "mailbox " << position;
            const auto leaf = entry.key.filename();
            const auto filename = leaf.string();
            std::string name;
            MailStore::Recipient recipient = std::string_view();
            const bool recognized = decode_mailbox_recipient(filename, name, recipient);
            ASSERT_TRUE(recognized) << "mailbox " << position;
            const auto mailbox = loaded_mail.load_mailbox(recipient);
            ASSERT_TRUE(mailbox) << "mailbox " << position;
            const auto& letters = *mailbox.value();
            const auto staged = saved_mail.save_mailbox(batch, recipient, letters);
            ASSERT_TRUE(staged) << "mailbox " << position;
            ++out_counts.mailboxes;
            out_counts.letters += letters.entries.size();
        }

        const auto kills = loaded_kills.load_kills();
        ASSERT_TRUE(kills);
        const auto& kill_records = *kills.value();
        const auto kills_staged = saved_kills.save_kills(batch, kill_records);
        ASSERT_TRUE(kills_staged);
        out_counts.kills = kill_records.entries.size();
        const auto bans = loaded_bans.load_bans();
        ASSERT_TRUE(bans);
        const auto& ban_records = *bans.value();
        const auto bans_staged = saved_bans.save_bans(batch, ban_records);
        ASSERT_TRUE(bans_staged);
        out_counts.bans = ban_records.entries.size();

        const auto committed = batch.commit();
        ASSERT_TRUE(committed);
    }

    // Overwrite four bytes of out_bytes at offset with value, little-endian. out_bytes must
    // already hold offset + 4 bytes.
    void put_word(std::string& out_bytes, std::size_t offset, std::int32_t value)
    {
        const auto bits = static_cast<std::uint32_t>(value);
        for (std::size_t index = 0; index < 4; ++index) {
            out_bytes[offset + index] = static_cast<char>((bits >> (8 * index)) & 0xff);
        }
    }

    // One legacy post: a 28-byte header holding the message number and both lengths, then the
    // NUL-terminated heading and body.
    std::string legacy_post(std::int32_t number, std::string_view heading, std::string_view body)
    {
        const auto heading_bytes = static_cast<std::int32_t>(heading.size() + 1);
        const auto body_bytes = static_cast<std::int32_t>(body.size() + 1);
        std::string post(28, '\0');
        put_word(post, 4, number);
        put_word(post, 20, heading_bytes);
        put_word(post, 24, body_bytes);
        post.append(heading);
        post.push_back('\0');
        post.append(body);
        post.push_back('\0');
        return post;
    }

    // One complete single-block letter that ends its chain.
    std::string legacy_letter(
        std::string_view sender, std::string_view recipient, std::string_view body)
    {
        constexpr std::int32_t HEADER_BLOCK = -1;
        constexpr std::int32_t LAST_BLOCK = -2;
        const auto sender_size = sender.size();
        const auto recipient_size = recipient.size();
        const auto body_size = body.size();
        std::string block(100, '\0');
        put_word(block, 0, HEADER_BLOCK);
        put_word(block, 4, LAST_BLOCK);
        block.replace(8, sender_size, sender);
        block.replace(24, recipient_size, recipient);
        block.replace(44, body_size, body);
        return block;
    }

    // One 24-byte player-kill row with fixed levels and point changes.
    std::string legacy_kill(std::int32_t when, std::int32_t killer, std::int32_t victim)
    {
        std::string row(24, '\0');
        put_word(row, 0, when);
        put_word(row, 4, killer);
        put_word(row, 8, victim);
        row[12] = 30;
        row[13] = 28;
        put_word(row, 16, 5);
        put_word(row, 20, -5);
        return row;
    }

    // Imports a legacy snapshot into a scratch tree and round-trips the result through the
    // storage adapters.
    class OperationalRoundTrip : public rots::storage_fs::testing_support::ScratchTree {
    protected:
        void SetUp() override
        {
            ASSERT_NO_FATAL_FAILURE(ScratchTree::SetUp());
            output = root / "output";
            copy = root / "copy";
            for (const auto& directory : { output, copy }) {
                std::error_code error;
                disk::create_directory(directory, error);
                ASSERT_FALSE(error) << error.message();
                disk::permissions(directory, disk::perms::owner_all, error);
                ASSERT_FALSE(error) << error.message();
            }
        }

        // Convert the legacy snapshot at source into output and expect a verified publication.
        void import_from(const disk::path& source)
        {
            const auto source_text = source.string();
            const auto output_text = output.string();
            const std::vector<std::string> arguments { "operational", "import", "--source",
                source_text, "--destination", output_text, "--producer", "jammy-i386" };
            const auto exit_code = run_rotstool(arguments, summary, errors);
            const auto status = summary.str();
            ASSERT_EQ(exit_code, 0) << status;
            EXPECT_NE(status.find("verification=passed"), std::string::npos) << status;
        }

        // Create or replace one fixture file with bytes, creating its parent directories.
        void write_fixture(const disk::path& path, std::string_view bytes)
        {
            const auto parent = path.parent_path();
            std::error_code error;
            disk::create_directories(parent, error);
            ASSERT_FALSE(error) << error.message();
            std::ofstream file(path, std::ios::binary);
            file << bytes;
            file.close();
            ASSERT_TRUE(file) << path;
        }

        disk::path output; // Where the import publishes.
        disk::path copy; // Where the round trip saves what it loaded.
        std::ostringstream summary; // The import's machine-readable status line.
        std::ostringstream errors; // The import's diagnostics, which may name private files.
    };

    TEST_F(OperationalRoundTrip, ReloadsEveryStoreAndSavesTheSameBytes)
    {
        const auto input = root / "input";
        const auto boards = input / "boards";
        const auto misc = input / "misc";
        constexpr std::string_view MARKED_UP = "A <b>marked up</b> body\r\nover two lines";
        const auto newer_post = legacy_post(7, "Second heading", MARKED_UP);
        const auto older_post = legacy_post(3, "First heading", "Short body");
        // Legacy board header: the post count, then the last message number issued.
        std::string board("\x02\0\0\0\x07\0\0\0", 8);
        board += newer_post;
        board += older_post;
        const auto board_path = boards / "general.boa";
        ASSERT_NO_FATAL_FAILURE(write_fixture(board_path, board));
        auto mail = legacy_letter("Ada", "Bob", "Hello Bob");
        mail += legacy_letter("Cy", "Dee", "Hi Dee");
        const auto mail_path = misc / "plrmail";
        ASSERT_NO_FATAL_FAILURE(write_fixture(mail_path, mail));
        auto kills = legacy_kill(2000, 42, 7);
        kills += legacy_kill(1000, 7, 42);
        const auto kills_path = misc / "pklist";
        ASSERT_NO_FATAL_FAILURE(write_fixture(kills_path, kills));
        const auto bans_path = misc / "badsites";
        ASSERT_NO_FATAL_FAILURE(
            write_fixture(bans_path, "new example.net 200 Ada\nselect other.org 100 Bob\n"));
        ASSERT_NO_FATAL_FAILURE(import_from(input));

        RoundTripCounts counts;
        ASSERT_NO_FATAL_FAILURE(round_trip(output, copy, *this, counts));
        EXPECT_EQ(counts.boards, 1u);
        EXPECT_EQ(counts.posts, 2u);
        EXPECT_EQ(counts.mailboxes, 2u);
        EXPECT_EQ(counts.letters, 2u);
        EXPECT_EQ(counts.kills, 2u);
        EXPECT_EQ(counts.bans, 2u);
        const auto copied = files_under(copy);
        EXPECT_EQ(copied.size(), 7u);
        for (const auto* name : { "boards/1104.json", "boards/general.index", "boards/general.html",
                 "pklist.json", "badsites.json" }) {
            EXPECT_EQ(copied.count(name), 1u) << name;
        }
        const auto published = files_under(output);
        const auto differences = differing_files(published, copied);
        for (const auto& name : differences) {
            ADD_FAILURE() << "The round trip changed " << name;
        }
    }

    // Skipped unless ROTS_OPERATIONAL_SNAPSHOT is set; it must name an absolute offline copy of
    // lib holding boards/ and misc/. Prints counts only, because the files hold players' posts
    // and mail.
    TEST_F(OperationalRoundTrip, ReloadsAndResavesTheOperatorSnapshot)
    {
        const auto* directory = std::getenv("ROTS_OPERATIONAL_SNAPSHOT");
        if (!directory) {
            GTEST_SKIP() << "Set ROTS_OPERATIONAL_SNAPSHOT to an offline copy of lib";
        }
        const disk::path snapshot(directory);
        ASSERT_TRUE(snapshot.is_absolute()) << "ROTS_OPERATIONAL_SNAPSHOT must be an absolute path";
        ASSERT_NO_FATAL_FAILURE(import_from(snapshot));
        RoundTripCounts counts;
        ASSERT_NO_FATAL_FAILURE(round_trip(output, copy, *this, counts));
        const auto published = files_under(output);
        const auto copied = files_under(copy);
        const auto differences = differing_files(published, copied);
        std::cout << "boards=" << counts.boards << " posts=" << counts.posts
                  << " mailboxes=" << counts.mailboxes << " letters=" << counts.letters
                  << " kills=" << counts.kills << " bans=" << counts.bans
                  << " files=" << published.size() << " differing=" << differences.size() << '\n';
        EXPECT_TRUE(differences.empty())
            << differences.size() << " files changed in the round trip";
    }
} // namespace
} // namespace rotstool::operational
