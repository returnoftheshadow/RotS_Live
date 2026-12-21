#include "operational_preflight.h"

#include "rots/persistence_codec/operational_limits.h"
#include "rots/storage_fs/mail_files.h"
#include <algorithm>
#include <set>
#include <string>
#include <string_view>

namespace rotstool::operational {
namespace {
    using namespace rots::persistence_codec;
    using namespace rots::storage_fs;
    namespace disk = std::filesystem;
    constexpr std::size_t MAX_SNAPSHOT_BYTES = 16 * 1024 * 1024;
    // The board-format postmaster mail and its projections, which the import does not convert.
    constexpr std::string_view EXCLUDED_BOARD_FILES[] = { "mail.boa", "mail.html", "mail.index" };

    // Return name with its ASCII letters lower-cased.
    std::string fold_case(std::string name)
    {
        for (auto& letter : name) {
            if (letter >= 'A' && letter <= 'Z') {
                letter = static_cast<char>(letter + ('a' - 'A'));
            }
        }
        return name;
    }

    // Compare physical identities to catch aliases even on case-insensitive filesystems.
    bool excludes_ancestor(disk::path child, const disk::path& ancestor)
    {
        for (;;) {
            std::error_code error;
            if (disk::equivalent(child, ancestor, error) || error) {
                return false;
            }
            const auto parent = child.parent_path();
            if (child == parent) {
                return true;
            }
            child = parent;
        }
    }

    bool private_directory(const disk::path& directory)
    {
#ifndef _WIN32
        std::error_code error;
        const auto status = disk::status(directory, error);
        constexpr auto exposed = disk::perms::group_all | disk::perms::others_all;
        return !error && (status.permissions() & exposed) == disk::perms::none;
#else
        // std::filesystem permissions do not establish Windows ACL privacy.
        static_cast<void>(directory);
        return false;
#endif
    }

    bool roots(AtomicFileStore& source, const disk::path& input,
        AtomicFileStore& destination, const disk::path& output, ImportReport& report)
    {
        report.bind(Phase::DESTINATION, { });
        const auto existing = destination.list_bounded({ }, MAX_CHILDREN);
        if (!existing) {
            return false;
        }

        if (!existing.value()->empty()) {
            report.reject("DESTINATION_NOT_EMPTY");
            return false;
        }

        if (!private_directory(output)) {
            report.reject("PRIVATE_DIRECTORY_REQUIRED");
            return false;
        }

        report.bind(Phase::SOURCE, { });
        const auto listing = source.list_bounded({ }, MAX_CHILDREN);
        if (!listing) {
            return false;
        }

        if (!excludes_ancestor(input, output) || !excludes_ancestor(output, input)) {
            report.reject("ROOTS_OVERLAP_OR_IDENTITY_UNKNOWN");
            return false;
        }

        for (const auto* required : { "boards", "misc" }) {
            const auto& entries = *listing.value();
            const auto matches = [required](const DirectoryEntry& entry) -> bool {
                return entry.directory && entry.key == required;
            };
            if (std::none_of(entries.begin(), entries.end(), matches)) {
                report.bind(Phase::SOURCE, { }, required);
                report.reject("REQUIRED_SOURCE_DIRECTORY_MISSING");
                return false;
            }
        }
        return true;
    }

    // Own per-invocation budgets and the checked output. An invalid snapshot can never
    // leave this object as a partial write request.
    class Preflight {
    public:
        Preflight(AtomicFileStore& files, ImportReport& diagnostics)
            : source(files)
            , report(diagnostics)
        {
        }

        std::optional<ValidatedImport> read()
        {
            report.bind(Phase::SOURCE, { Store::BOARDS }, "boards");
            const auto boards = source.list_bounded("boards", MAX_CHILDREN);
            if (!boards || !inventory(*boards.value())) {
                report.complete = false;
                return std::nullopt;
            }
            report.bind(Phase::SOURCE, { }, "misc");
            const auto misc = source.list_bounded("misc", MAX_CHILDREN);
            if (!misc) {
                report.complete = false;
                return std::nullopt;
            }

            read_boards();
            read_mail();
            read_history({ Store::KILLS }, "misc/pklist", decode_legacy_kills, measure_kills, result.kills);
            read_history({ Store::BANS }, "misc/badsites", decode_legacy_bans, measure_bans, result.bans);
            if (report.errors() || exhausted) {
                return std::nullopt;
            }
            return std::move(result);
        }

    private:
        // Sort each board entry into a catalogued input, an excluded or uncatalogued file the
        // import leaves unread, or a refusal, which returns false. Expects entries the listing
        // has already validated.
        bool inventory(const std::vector<DirectoryEntry>& entries)
        {
            const auto& catalog = board_catalog();
            std::set<disk::path> allowed;
            std::set<std::string> reserved;
            for (const auto& board : catalog) {
                const auto base = std::string(board.short_name);
                for (const auto* extension : { ".boa", ".index", ".html" }) {
                    const auto file_name = base + extension;
                    allowed.emplace(file_name);
                    auto folded_name = fold_case(file_name);
                    reserved.insert(std::move(folded_name));
                }
            }
            std::set<disk::path> excluded;
            for (const auto file : EXCLUDED_BOARD_FILES) {
                excluded.emplace(file);
                auto folded_name = fold_case(std::string(file));
                reserved.insert(std::move(folded_name));
            }

            for (const auto& entry : entries) {
                const auto name = entry.key.filename();
                const auto folded_name = fold_case(name.string());
                report.bind(Phase::SOURCE, { Store::BOARDS }, entry.key);
                if (entry.directory) {
                    report.reject("UNEXPECTED_BOARD_DIRECTORY");
                    return false;
                }

                if (allowed.count(name)) {
                    present.insert(name);
                } else if (excluded.count(name)) {
                    report.excluded.push_back(entry.key);
                } else if (reserved.count(folded_name)) {
                    // Most likely a board under the wrong case. Skipping it would drop its posts unseen.
                    report.reject("BOARD_NAME_CASE_MISMATCH");
                    return false;
                } else {
                    report.uncatalogued.push_back(entry.key);
                }
            }
            return true;
        }

        void stop(std::string_view reason)
        {
            report.reject(reason);
            report.complete = false;
            exhausted = true;
        }

        // Charge each successful read before decoding and release its buffer before
        // advancing to the next file. A short remaining budget is a hard global stop.
        template <class Records, class Decode>
        bool read_file(Location location, const disk::path& key, Decode decode,
            Records& out_records, std::vector<SourcePosition>& out_positions)
        {
            if (exhausted) {
                return false;
            }
            const auto limit = std::min(input_left, MAX_LEGACY_BYTES);
            location.bytes = limit;
            report.bind(Phase::SOURCE, location, key);
            const auto before = report.errors();
            const auto raw = source.read_bounded(key, limit);
            if (!raw) {
                if (before == report.errors()) {
                    report.reject("SOURCE_READ_FAILED");
                }
                report.complete = false;
                // A failed stream can have consumed its entire allowance. Charge that
                // upper bound rather than giving the next input a second budget.
                if (*raw.error() == rots::storage_ports::StoreError::IO_FAILURE) {
                    input_left -= limit;
                }

                if (limit < MAX_LEGACY_BYTES && *raw.error() == rots::storage_ports::StoreError::CORRUPT_DATA) {
                    // The read_limit event already identifies the file and remaining bytes.
                    exhausted = true;
                }
                return false;
            }
            input_left -= raw.value()->size();
            report.bind(Phase::VALIDATE, location, key);
            DecodeIssues issues;
            const auto decoded = decode(*raw.value(), &issues);
            report.collect(location, issues);
            if (!decoded) {
                if (!issues.observed) {
                    report.reject("INVALID_SOURCE");
                }
                return false;
            }

            if (issues.positions.size() > rows_left) {
                stop("TOTAL_RECORD_LIMIT");
                return false;
            }
            rows_left -= issues.positions.size();
            out_records = *decoded.value();
            out_positions = std::move(issues.positions);
            return true;
        }

        // Reserve output for one artifact derived from the input file key.
        bool target(Location location, const disk::path& key, std::size_t size,
            std::vector<SourcePosition> positions = { })
        {
            report.bind(Phase::VALIDATE, location, key);
            if (size > output_left) {
                stop("TOTAL_OUTPUT_LIMIT");
                return false;
            }
            output_left -= size;
            location.bytes = size;
            report.targets.push_back(location);
            result.origins.push_back(std::move(positions));
            return true;
        }

        void read_boards()
        {
            std::size_t posts = 0;
            bool valid = true;
            const auto& catalog = board_catalog();
            for (const auto& board : catalog) {
                if (exhausted) {
                    return;
                }
                const auto name = std::string(board.short_name) + ".boa";
                const auto key = disk::path("boards") / name;
                if (!present.count(name)) {
                    report.absent.push_back(board.vnum);
                    continue;
                }

                const auto vnum = static_cast<std::size_t>(board.vnum);
                const Location location { Store::BOARDS, vnum };
                const auto decode = [&board](std::string_view bytes, DecodeIssues* issues) -> Result<BoardRecord> {
                    return decode_legacy_board(bytes, board.capacity, issues);
                };
                BoardRecord records;
                std::vector<SourcePosition> positions;
                if (!read_file(location, key, decode, records, positions)) {
                    valid = false;
                    continue;
                }
                const auto bytes = measure_board(records, MAX_JSON_BYTES, board.capacity);
                const auto exports = measure_board_exports(board, records, MAX_JSON_BYTES);
                if (!bytes || !exports) {
                    report.reject("BOARD_OUTPUT_LIMIT");
                    valid = false;
                    continue;
                }

                const std::size_t board_bytes = *bytes.value();
                const auto& board_exports = *exports.value();
                if (!target(location, key, board_bytes, std::move(positions))
                    || !target({ Store::BOARDS, vnum, Artifact::INDEX }, key, board_exports.index)
                    || !target({ Store::BOARDS, vnum, Artifact::HTML }, key, board_exports.html)) {
                    return;
                }
                posts += records.entries.size();
                result.boards.emplace_back(board.vnum, std::move(records));
            }

            if (valid) {
                report.counts[0] = posts;
            }
        }

        void read_mail()
        {
            const disk::path key = "misc/plrmail";
            std::vector<SourcePosition> positions;
            if (!read_file({ Store::MAIL }, key, decode_legacy_mail, result.mail, positions)) {
                return;
            }

            std::size_t offset = 0;
            std::size_t group = 0;
            for (const auto& [name, records] : result.mail) {
                Location location { Store::MAIL, ++group };
                report.bind(Phase::VALIDATE, location, key);
                const auto count = records.entries.size();
                if (count == 0 || count > positions.size() - offset || mailbox_key(name).empty()) {
                    stop("INVALID_MAILBOX");
                    return;
                }
                const auto end = offset + count;
                std::vector<SourcePosition> origins(positions.begin() + offset, positions.begin() + end);
                for (const auto& origin : origins) {
                    if (!location.header || origin.offset < location.header) {
                        location.header = origin.offset;
                    }
                }
                const auto bytes = measure_mailbox(records, MAX_JSON_BYTES);
                if (!bytes) {
                    stop("MAIL_OUTPUT_LIMIT");
                    return;
                }

                const std::size_t mailbox_bytes = *bytes.value();
                if (!target(location, key, mailbox_bytes, std::move(origins))) {
                    return;
                }
                offset = end;
            }
            report.counts[1] = offset;
        }

        template <class Records, class Decode, class Measure>
        void read_history(Location location, const disk::path& key, Decode decode, Measure measure, Records& out_records)
        {
            std::vector<SourcePosition> positions;
            if (!read_file(location, key, decode, out_records, positions)) {
                return;
            }
            const auto bytes = measure(out_records, MAX_JSON_BYTES);
            if (!bytes) {
                report.reject("HISTORY_OUTPUT_LIMIT");
                return;
            }
            const auto index = static_cast<std::size_t>(location.store) - 1;
            report.counts[index] = out_records.entries.size();
            const std::size_t history_bytes = *bytes.value();
            target(location, key, history_bytes, std::move(positions));
        }

        AtomicFileStore& source; // Exclusively held snapshot, used for reads only.
        ImportReport& report; // Outlives every operation.
        ValidatedImport result; // Owned decoded rows awaiting complete validation.
        std::set<disk::path> present; // Exact board filenames observed.
        std::size_t input_left = MAX_SNAPSHOT_BYTES; // Unconsumed legacy bytes.
        std::size_t output_left = MAX_OUTPUT; // Remaining staged bytes, projections included.
        std::size_t rows_left = MAX_ROWS; // Remaining entries across all four formats.
        bool exhausted = false; // Global refusal stops subsequent input reads.
    };
} // namespace

std::optional<ValidatedImport> preflight(AtomicFileStore& source, const disk::path& source_root,
    AtomicFileStore& destination, const disk::path& destination_root, ImportReport& report)
{
    if (!roots(source, source_root, destination, destination_root, report)) {
        report.complete = false;
        return std::nullopt;
    }
    Preflight validator(source, report);
    return validator.read();
}
} // namespace rotstool::operational
