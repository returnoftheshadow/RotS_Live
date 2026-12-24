#include "operational_publish.h"
#include "rots/persistence_codec/operational_limits.h"
#include "rots/storage_fs/ban_files.h"
#include "rots/storage_fs/board_files.h"
#include "rots/storage_fs/mail_files.h"
#include "rots/storage_fs/pkill_files.h"
#include <algorithm>
#include <set>
#include <tuple>
#include <type_traits>

namespace rotstool::operational {
namespace {
    using namespace rots::storage_fs;
    using namespace rots::storage_ports;
    using namespace rots::persistence_codec;
    namespace disk = std::filesystem;
    constexpr WriteOptions CREATE_ONLY { FileAccess::PRIVATE, true, true };
    constexpr std::size_t BOARD_ARTIFACTS = 3;
    constexpr std::size_t HISTORIES = 2;

    StoreStatus stage_all(const ValidatedImport& input, AtomicFileStore& destination,
        ImportReport& report, TransactionGuard& batch)
    {
        BoardFiles boards(destination, MAX_JSON_BYTES, CREATE_ONLY);
        MailFiles mail(destination, MAX_JSON_BYTES, CREATE_ONLY);
        PkillFiles kills(destination, MAX_JSON_BYTES, CREATE_ONLY);
        BanFiles bans(destination, MAX_JSON_BYTES, CREATE_ONLY);
        std::size_t position = 0;
        for (const auto& [vnum, board] : input.boards) {
            report.bind(Phase::STAGE, report.targets.at(position));
            const StoreStatus staged = boards.save_board(batch, vnum, board);
            if (!staged) {
                return staged;
            }
            position += BOARD_ARTIFACTS;
        }

        for (const auto& [name, letters] : input.mail) {
            report.bind(Phase::STAGE, report.targets.at(position));
            const StoreStatus staged = mail.save_mailbox(batch, std::string_view(name), letters);
            if (!staged) {
                return staged;
            }
            ++position;
        }

        report.bind(Phase::STAGE, report.targets.at(position));
        const StoreStatus staged = kills.save_kills(batch, input.kills);
        if (!staged) {
            return staged;
        }
        report.bind(Phase::STAGE, report.targets.at(position + 1));
        return bans.save_bans(batch, input.bans);
    }

    auto fields(const rots::persistence_dto::BoardPost& post)
    {
        return std::tie(post.message_number, post.posted_at, post.heading, post.body, post.level);
    }

    auto fields(const rots::persistence_dto::MailMessage& letter)
    {
        return std::tie(letter.sender, letter.recipient, letter.sender_name, letter.recipient_name,
            letter.sent_at, letter.body);
    }

    auto fields(const rots::persistence_dto::PkillRecord& kill)
    {
        return std::tie(kill.killer, kill.victim, kill.occurred_at, kill.killer_level,
            kill.victim_level, kill.killer_points, kill.victim_points);
    }

    auto fields(const rots::persistence_dto::BanRecord& ban)
    {
        return std::tie(ban.site, ban.actor, ban.level, ban.created_at);
    }

    // Every target is checked once in staging order. A typed load can sort the saved array,
    // so also compare raw bytes to an encoding of the original preflight result.
    class Readback {
    public:
        Readback(const ValidatedImport& input, AtomicFileStore& destination, ImportReport& report)
            : expected(input)
            , files(destination)
            , diagnostics(report)
        {
        }

        // Independent targets remain verifiable after a mismatch.
        void check(ReservationPolicy policy)
        {
            for (const auto& [vnum, board] : expected.boards) {
                BoardFiles boards(files, read_limit(), CREATE_ONLY);
                check_board(boards, vnum, board);
            }

            for (const auto& [name, records] : expected.mail) {
                diagnostics.bind(Phase::VERIFY, diagnostics.targets.at(position));
                MailFiles mail(files, read_limit(), CREATE_ONLY);
                const MailStore::Recipient recipient = std::string_view(name);
                const disk::path key = mailbox_key(recipient);
                const auto load = [&]() -> StoreResult<MailRecords> { return mail.load_mailbox(recipient); };
                collection(key, records, load, encode_mailbox);
            }

            PkillFiles kills(files, read_limit(), CREATE_ONLY);
            const auto load_kills = [&]() -> StoreResult<KillRecords> { return kills.load_kills(); };
            collection("pklist.json", expected.kills, load_kills, encode_kills);
            BanFiles bans(files, read_limit(), CREATE_ONLY);
            const auto load_bans = [&]() -> StoreResult<BanRecords> { return bans.load_bans(); };
            collection("badsites.json", expected.bans, load_bans, encode_bans);

            diagnostics.bind(Phase::VERIFY, { });
            inventory({ }, policy);
        }

    private:
        // No replacement may consume the byte allowance of another target.
        std::size_t read_limit() const
        {
            return diagnostics.targets.at(position).bytes.value_or(MAX_JSON_BYTES);
        }

        void remember(const disk::path& key)
        {
            keys.insert(key);
            if (diagnostics.targets.at(position).cleanup_failed) {
                pending.insert(key);
            }
        }

        // A published create-only target can leave only its own empty directory.
        void check_reservations(const disk::path& directory)
        {
            const std::size_t before = diagnostics.errors();
            const StoreResult<std::vector<Reservation>> recovery = files.inspect_recovery(directory);
            if (!recovery) {
                diagnostics.complete = false;
                if (diagnostics.errors() == before) {
                    diagnostics.reject("UNREADABLE_RESERVATION");
                }
                return;
            }

            const std::vector<Reservation>& reservations = *recovery.value();
            for (const Reservation& reservation : reservations) {
                if (!reservation.target || !reservation.empty || !pending.count(reservation.key)) {
                    diagnostics.reject("UNEXPECTED_RESERVATION");
                }
            }
        }

        // Identify the first changed or missing entry and retain its original coordinates.
        template <class Records>
        bool same_records(const Records& records, const Records& actual)
        {
            if (records.schema_version != actual.schema_version) {
                diagnostics.reject("VERSION_MISMATCH");
                return false;
            }

            if constexpr (std::is_same_v<Records, BoardRecord>) {
                if (records.last_message != actual.last_message) {
                    diagnostics.reject("COUNTER_MISMATCH");
                    return false;
                }
            }

            const std::size_t common = std::min(records.entries.size(), actual.entries.size());
            std::size_t index = 0;
            while (index < common && fields(records.entries[index]) == fields(actual.entries[index])) {
                ++index;
            }

            if (index == common && records.entries.size() == actual.entries.size()) {
                return true;
            }
            SourcePosition source;
            if (position < expected.origins.size() && index < expected.origins[position].size()) {
                source = expected.origins[position][index];
            }
            diagnostics.mismatch(index + 1, source);
            return false;
        }

        // Do not retain a second decoded collection while re-encoding the expected one.
        template <class Records, class Load>
        bool typed(const Records& records, Load load)
        {
            const std::size_t before = diagnostics.errors();
            const StoreResult<Records> loaded = load();
            if (!loaded) {
                if (diagnostics.errors() == before) {
                    diagnostics.reject("READBACK_FAILED");
                }
                return false;
            }
            return same_records(records, *loaded.value());
        }

        void check_bytes(const disk::path& key, std::string_view bytes)
        {
            const std::size_t before = diagnostics.errors();
            const std::size_t limit = read_limit();
            const StoreResult<std::string> actual = files.read_bounded(key, limit);
            if (!actual) {
                if (diagnostics.errors() == before) {
                    diagnostics.reject("READBACK_FAILED");
                }
            } else if (*actual.value() != bytes) {
                diagnostics.reject("BYTE_MISMATCH");
            }
        }

        template <class Records, class Load, class Encode>
        void collection(const disk::path& key, const Records& records, Load load, Encode encode)
        {
            diagnostics.bind(Phase::VERIFY, diagnostics.targets.at(position));
            remember(key);
            if (typed(records, load)) {
                const Result<std::string> encoded = encode(records, MAX_JSON_BYTES);
                if (encoded) {
                    check_bytes(key, *encoded.value());
                } else {
                    diagnostics.reject("ENCODE_FAILED");
                }
            }
            ++position;
        }

        void check_board(const BoardFiles& boards, std::int32_t vnum, const BoardRecord& board)
        {
            diagnostics.bind(Phase::VERIFY, diagnostics.targets.at(position));
            const BoardDefinition* definition = find_board(vnum);
            if (!definition) {
                diagnostics.reject("UNKNOWN_BOARD");
                position += BOARD_ARTIFACTS;
                return;
            }
            const auto load = [&]() -> StoreResult<BoardRecord> { return boards.load_board(vnum); };
            const auto encode = [&](const BoardRecord& records, std::size_t limit) -> Result<std::string> {
                return encode_board(records, limit, definition->capacity);
            };
            const disk::path key = board_json_key(vnum);
            collection(key, board, load, encode);
            diagnostics.bind(Phase::VERIFY, diagnostics.targets.at(position));
            const Result<BoardExports> projections = render_board(*definition, board, MAX_JSON_BYTES);
            const disk::path index = board_index_key(vnum);
            const disk::path html = board_html_key(vnum);
            remember(index);
            if (!projections) {
                diagnostics.reject("RENDER_FAILED");
                position += BOARD_ARTIFACTS - 1;
                return;
            }
            check_bytes(index, projections.value()->index);
            ++position;
            diagnostics.bind(Phase::VERIFY, diagnostics.targets.at(position));
            remember(html);
            check_bytes(html, projections.value()->html);
            ++position;
        }

        // Missing or wrong-type keys already failed a targeted read. Visit only the two
        // expected subdirectories and never descend into an unexpected directory.
        void inventory(const disk::path& directory, ReservationPolicy policy)
        {
            const std::size_t before = diagnostics.errors();
            const StoreResult<std::vector<DirectoryEntry>> listing = files.list_bounded(directory, MAX_CHILDREN, policy);
            if (!listing) {
                diagnostics.complete = false;
                if (diagnostics.errors() == before) {
                    diagnostics.reject("INVENTORY_FAILED");
                }
                return;
            }

            if (policy == ReservationPolicy::IGNORE) {
                check_reservations(directory);
            }

            const std::vector<DirectoryEntry>& entries = *listing.value();
            for (const DirectoryEntry& entry : entries) {
                if (entry.directory) {
                    if ((entry.key == "boards" && !expected.boards.empty())
                        || (entry.key == "mail" && !expected.mail.empty())) {
                        inventory(entry.key, policy);
                    } else {
                        diagnostics.reject("UNEXPECTED_ARTIFACT");
                    }
                } else if (keys.count(entry.key) == 0) {
                    diagnostics.reject("UNEXPECTED_ARTIFACT");
                }
            }
        }

        const ValidatedImport& expected; // Source values and input coordinates.
        AtomicFileStore& files; // Exclusively held destination.
        ImportReport& diagnostics; // Owns target order and all verification diagnostics.
        std::set<disk::path> pending; // Targets with a confirmed cleanup error during commit.
        std::set<disk::path> keys; // Expected files, excluding private scratch directories.
        std::size_t position = 0; // Next zero-based target in the stage map.
    };
} // namespace

bool verify_publication(const ValidatedImport& input, AtomicFileStore& destination,
    ImportReport& report, ReservationPolicy policy)
{
    const std::size_t before = report.errors();
    Readback readback(input, destination, report);
    readback.check(policy);
    return report.errors() == before;
}

int publish(const ValidatedImport& input, AtomicFileStore& destination, ImportReport& report) noexcept
{
    const std::size_t targets = input.boards.size() * BOARD_ARTIFACTS + input.mail.size() + HISTORIES;
    if (report.errors() || !report.complete || report.targets.size() != targets) {
        report.reject("PREFLIGHT_INCOMPLETE");
        return publication_exit::REFUSED;
    }
    const auto stage = [&](TransactionGuard& batch) -> StoreStatus {
        return stage_all(input, destination, report, batch);
    };
    const auto verify = [&](ReservationPolicy policy) -> bool {
        return verify_publication(input, destination, report, policy);
    };
    return publish_once(destination, report, stage, verify);
}
} // namespace rotstool::operational
