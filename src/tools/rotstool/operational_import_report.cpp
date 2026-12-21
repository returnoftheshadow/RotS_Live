#include "operational_import_report.h"
#include "rots/persistence_codec/operational_limits.h"
#include "validated_import.h"
#include <ostream>
#include <type_traits>

namespace rotstool::operational {
using namespace rots::persistence_codec;
using namespace rots::storage_fs;
using rots::storage_ports::StoreError;
namespace {
    std::string_view label(Store value)
    {
        switch (value) {
        case Store::COMMAND:
            return "command";
        case Store::BOARDS:
            return "boards";
        case Store::MAIL:
            return "mail";
        case Store::KILLS:
            return "kills";
        case Store::BANS:
            return "bans";
        }
        return "unknown";
    }

    std::string_view label(Phase value)
    {
        switch (value) {
        case Phase::SOURCE:
            return "source";
        case Phase::DESTINATION:
            return "destination";
        case Phase::VALIDATE:
            return "validate";
        case Phase::OPEN:
            return "open";
        case Phase::STAGE:
            return "stage";
        case Phase::COMMIT:
            return "commit";
        case Phase::VERIFY:
            return "verify";
        }
        return "unknown";
    }

    std::string_view label(DecodeField value)
    {
        switch (value) {
        case DecodeField::FILE_SIZE:
            return "file_size";
        case DecodeField::RECORD:
            return "record";
        case DecodeField::KILLER:
            return "killer";
        case DecodeField::VICTIM:
            return "victim";
        case DecodeField::LEVEL:
            return "level";
        case DecodeField::SITE:
            return "site";
        case DecodeField::DATE:
            return "date";
        case DecodeField::BOARD_COUNT:
            return "board_count";
        case DecodeField::BOARD_COUNTER:
            return "board_counter";
        case DecodeField::BOARD_NUMBER:
            return "board_number";
        case DecodeField::BOARD_HEADING:
            return "board_heading";
        case DecodeField::BOARD_BODY:
            return "board_body";
        case DecodeField::MAIL_SENDER:
            return "mail_sender";
        case DecodeField::MAIL_RECIPIENT:
            return "mail_recipient";
        case DecodeField::MAIL_BODY:
            return "mail_body";
        case DecodeField::MAIL_LINK:
            return "mail_link";
        case DecodeField::MAIL_BLOCK:
            return "mail_block";
        case DecodeField::MAIL_GROUP:
            return "mail_group";
        case DecodeField::ACTOR:
            return "actor";
        }
        return "unknown";
    }

    std::string_view label(DecodeReason value)
    {
        switch (value) {
        case DecodeReason::LIMIT:
            return "LIMIT";
        case DecodeReason::TRUNCATED:
            return "TRUNCATED";
        case DecodeReason::NONPOSITIVE_ID:
            return "NONPOSITIVE_ID";
        case DecodeReason::MAIL_OWNED:
            return "MAIL_OWNED";
        case DecodeReason::MAIL_ORPHAN:
            return "MAIL_ORPHAN";
        case DecodeReason::INVALID_VALUE:
            return "INVALID_VALUE";
        }
        return "unknown";
    }

    std::string_view label(StoreError value)
    {
        switch (value) {
        case StoreError::NOT_FOUND:
            return "NOT_FOUND";
        case StoreError::ALREADY_EXISTS:
            return "ALREADY_EXISTS";
        case StoreError::CONFLICT:
            return "CONFLICT";
        case StoreError::CORRUPT_DATA:
            return "CORRUPT_DATA";
        case StoreError::INVALID_ARGUMENT:
            return "INVALID_ARGUMENT";
        case StoreError::IO_FAILURE:
            return "IO_FAILURE";
        case StoreError::TRANSACTION_CLOSED:
            return "TRANSACTION_CLOSED";
        case StoreError::ABORTED:
            return "ABORTED";
        case StoreError::CLEANUP_FAILED:
            return "CLEANUP_FAILED";
        case StoreError::RECOVERY_REQUIRED:
            return "RECOVERY_REQUIRED";
        case StoreError::INDEX_STALE:
            return "INDEX_STALE";
        case StoreError::COMMITTED_CLEANUP_FAILED:
            return "COMMITTED_CLEANUP_FAILED";
        }
        return "unknown";
    }

    void describe_limit(DecodeField field, Location location, std::ostream& err)
    {
        switch (field) {
        case DecodeField::RECORD:
            err << " limit_records=" << MAX_ENTRIES;
            break;
        case DecodeField::BOARD_COUNT:
            if (const auto* board = find_board(static_cast<std::int32_t>(location.number))) {
                err << " limit_posts=" << board->capacity;
            }
            break;
        case DecodeField::BOARD_HEADING:
            err << " limit_bytes=" << MAX_BOARD_HEADING_BYTES;
            break;
        case DecodeField::BOARD_BODY:
            err << " limit_bytes=" << MAX_BOARD_BODY_BYTES;
            break;
        case DecodeField::MAIL_BODY:
            err << " limit_bytes=" << MAX_MAIL_BODY_BYTES;
            break;
        case DecodeField::MAIL_GROUP:
            err << " limit_mailboxes=" << MAX_MAIL_GROUPS;
            break;
        case DecodeField::SITE:
            err << " limit_bytes=" << MAX_BAN_SITE_BYTES;
            break;
        case DecodeField::DATE:
            err << " limit_bytes=" << MAX_BAN_DATE_BYTES;
            break;
        case DecodeField::ACTOR:
            err << " limit_bytes=" << MAX_BAN_ACTOR_BYTES;
            break;
        case DecodeField::FILE_SIZE:
            err << " limit_bytes=" << MAX_LEGACY_BYTES;
            break;
        default:
            break;
        }
    }

    // The summary and the recovery instruction must describe the same outcome.
    struct Decision {
        std::string_view states; // Publication, cleanup and readback results.
        std::string_view advice; // Action safe for this combination.
    };

    constexpr Decision DECISIONS[] = {
        { "publication=complete cleanup=clean verification=passed", "Keep the verified result private for review." },
        { "publication=none cleanup=clean verification=not_run", "No files were published. Correct the input or environment and retry with an empty destination." },
        { "publication=none cleanup=not_needed verification=not_run", "Check command usage." },
        { "publication=none cleanup=pending verification=not_run", "Inspect the remaining scratch files before any further action." },
        { "publication=uncertain cleanup=unknown verification=not_run", "Preserve the entire destination for recovery. Do not retry." },
        { "publication=complete cleanup=pending verification=passed", "Inspect remaining scratch files. Do not retry." },
        { "publication=complete cleanup=clean verification=failed", "Quarantine the result for comparison. Do not use or retry." },
        { "publication=complete cleanup=pending verification=failed", "Quarantine the result and inspect remaining scratch files. Do not use or retry." }
    };

    // Name the legacy file a catalog board is read from. Catalog names are fixed ASCII, and
    // every vnum the report holds comes from the catalog.
    void describe_board_file(std::int32_t vnum, std::ostream& err)
    {
        if (const auto* board = find_board(vnum)) {
            err << " file=boards/" << board->short_name << ".boa";
        }
    }

    // True for the steps that read or check one input file. Destination and verification
    // listings refuse output entries, whose names may encode private keys.
    bool reads_input(Phase phase) noexcept
    {
        return phase == Phase::SOURCE || phase == Phase::VALIDATE;
    }

    // One SKIP line for a board input the import leaves unread.
    void describe_skip(const std::filesystem::path& file, std::string_view reason, std::ostream& err)
    {
        InputName name;
        name.assign(file);
        err << "SKIP boards file=";
        name.print(err);
        err << " reason=" << reason << '\n';
    }
} // namespace

void InputName::push(std::filesystem::path::value_type unit) noexcept
{
    if (length == units.size()) {
        truncated = true;
        return;
    }
    units[length++] = unit;
}

void InputName::assign(const std::filesystem::path& relative) noexcept
{
    length = 0;
    truncated = false;
    const EntryName native = relative.native();
    for (const auto unit : native) {
        if (unit == std::filesystem::path::preferred_separator) {
            push('/');
        } else {
            push(unit);
        }
    }
}

void InputName::append(EntryName child) noexcept
{
    if (!empty()) {
        push('/');
    }

    for (const auto unit : child) {
        push(unit);
    }
}

void InputName::print(std::ostream& out) const
{
    using Unit = std::make_unsigned_t<std::filesystem::path::value_type>;
    constexpr std::string_view DIGITS = "0123456789abcdef";
    for (std::size_t index = 0; index < length; ++index) {
        const auto code = static_cast<std::uint32_t>(static_cast<Unit>(units[index]));
        if (code > ' ' && code <= '~' && code != '\\') {
            out << static_cast<char>(code);
            continue;
        }
        int digits = 2;
        char marker = 'x';
        if (code > 0xFF) {
            digits = 4;
            marker = 'u';
        }
        out << '\\' << marker;
        for (int shift = (digits - 1) * 4; shift >= 0; shift -= 4) {
            out << DIGITS[(code >> shift) & 0xF];
        }
    }

    if (truncated) {
        out << "...";
    }
}

void ImportReport::bind(Phase phase, Location location, const std::filesystem::path& file) noexcept
{
    current = phase;
    active = location;
    active_file.assign(file);
}

void ImportReport::append(const Detail& detail) noexcept
{
    ++observed;
    ++failures[static_cast<std::size_t>(detail.location.store)];
    if (used < details.size()) {
        details[used++] = detail;
        return;
    }

    constexpr std::size_t PRIMARY = 0;
    constexpr std::size_t ROLLBACK = 1;
    constexpr std::size_t CLEANUP = 2;
    constexpr std::size_t VERIFICATION = 3;
    if (detail.phase == Phase::VERIFY) {
        if (!critical[VERIFICATION]) {
            critical[VERIFICATION] = detail;
        }
        return;
    }

    if (detail.phase == Phase::COMMIT || detail.phase == Phase::STAGE || detail.phase == Phase::OPEN) {
        std::size_t slot = PRIMARY;
        if (detail.file && detail.file->reason == StoreError::RECOVERY_REQUIRED) {
            slot = ROLLBACK;
        } else if (detail.file && detail.file->reason == StoreError::CLEANUP_FAILED) {
            slot = CLEANUP;
        }

        if (!critical[slot]) {
            critical[slot] = detail;
        }
    }
}

void ImportReport::record(const FileIssue& issue) noexcept
{
    auto location = active;
    auto input = active_file;
    const bool spans_files = issue.scope == FileScope::ROOT || issue.scope == FileScope::BATCH;
    if (!reads_input(current) || spans_files) {
        // A store root, an output entry or a staged output is not an input file.
        input = { };
    } else if (issue.scope == FileScope::LISTING && !issue.child.empty()) {
        input.append(issue.child);
    }

    if (issue.scope == FileScope::BATCH && issue.item > 0 && issue.item <= targets.size()) {
        auto& target = targets[issue.item - 1];
        if (current == Phase::COMMIT && issue.reason == StoreError::CLEANUP_FAILED) {
            target.cleanup_failed = true;
        }
        location = target;
    }
    const auto reason = label(issue.reason);
    auto retained = issue;
    // The entry name is borrowed for this call only; input holds the copy.
    retained.child = { };
    append({ current, location, input, reason, { }, retained });
}

void ImportReport::collect(Location location, const DecodeIssues& issues)
{
    complete = complete && issues.complete;
    wide_references += issues.wide_references;
    wide_rows += issues.wide_rows;
    for (const auto& draft : issues.drafts) {
        drafts.push_back({ location.number, draft });
    }

    for (const auto block : issues.ignored_blocks) {
        ignored_blocks.push_back({ active_file, block });
    }

    for (const auto& issue : issues.details) {
        auto reason = label(issue.reason);
        if (issue.field == DecodeField::LEVEL && issue.reason == DecodeReason::INVALID_VALUE) {
            reason = "UNKNOWN_BAN_LEVEL";
        }
        append({ Phase::VALIDATE, location, active_file, reason, issue });
    }
    const auto suppressed = issues.observed - issues.details.size();
    observed += suppressed;
    failures[static_cast<std::size_t>(location.store)] += suppressed;
}

void ImportReport::mismatch(std::size_t output, const SourcePosition& source) noexcept
{
    append({ current, active, active_file, "MISMATCH", { }, { }, output, source });
}

void ImportReport::reject(std::string_view reason) noexcept
{
    append({ current, active, active_file, reason });
}

void ImportReport::describe(const Detail& detail, std::ostream& err)
{
    const auto& location = detail.location;
    err << "ERROR " << label(detail.phase) << ' ' << label(location.store);
    if (!detail.input.empty()) {
        err << " file=";
        detail.input.print(err);
    }

    if (location.store == Store::BOARDS && location.number) {
        err << " vnum=" << location.number;
        if (location.artifact == Artifact::INDEX) {
            err << " artifact=index";
        } else if (location.artifact == Artifact::HTML) {
            err << " artifact=html";
        } else if (detail.phase >= Phase::STAGE) {
            err << " artifact=json";
        }
    }

    if (location.store == Store::MAIL && location.number) {
        err << " mailbox=" << location.number;
        if (location.header) {
            err << " header=" << *location.header;
        }
    }

    if (detail.output) {
        err << " output=" << detail.output;
        if (detail.original.item) {
            err << " input=" << *detail.original.item;
        }

        if (detail.original.offset) {
            err << " byte=" << *detail.original.offset;
        }
    }

    if (detail.decode) {
        const auto& source = detail.decode->source;
        if (source.item) {
            if (location.store == Store::BANS) {
                err << " group=";
            } else if (location.store == Store::BOARDS) {
                err << " post=";
            } else {
                err << " row=";
            }
            err << *source.item;
        }

        if (source.offset) {
            err << " byte=" << *source.offset;
        }

        if (source.block) {
            err << " block=" << *source.block;
        }
        err << " field=" << label(detail.decode->field);
        if (detail.decode->reason == DecodeReason::LIMIT) {
            describe_limit(detail.decode->field, location, err);
        }
    }

    if (detail.file) {
        const auto& file = *detail.file;
        if (file.scope == FileScope::BATCH && file.item) {
            err << " target=" << file.item;
        } else if (file.scope == FileScope::LISTING && file.item) {
            err << " child=" << file.item;
        }
        err << " operation=" << file.action;
        if (file.action == "read_limit" && location.bytes) {
            err << " limit_bytes=" << *location.bytes;
        } else if (file.action == "list_limit") {
            err << " limit_children=" << MAX_CHILDREN;
        }

        if (file.platform_error) {
            err << " system=" << file.platform_error;
        }
    }

    if (detail.reason == "TOTAL_RECORD_LIMIT") {
        err << " limit_records=" << MAX_ROWS;
    } else if (detail.reason == "TOTAL_OUTPUT_LIMIT") {
        err << " limit_bytes=" << MAX_OUTPUT;
    } else if (detail.reason == "BOARD_OUTPUT_LIMIT" || detail.reason == "MAIL_OUTPUT_LIMIT"
        || detail.reason == "HISTORY_OUTPUT_LIMIT") {
        err << " limit_bytes=" << MAX_JSON_BYTES;
    }
    err << " reason=" << detail.reason << '\n';
    if (detail.reason == "NONPOSITIVE_ID") {
        err << "  Expected a positive player ID. Inspect the original kill record.\n";
    } else if (detail.reason == "UNKNOWN_BAN_LEVEL") {
        err << "  Expected new, select or all. Inspect the original ban group.\n";
    }
}

void ImportReport::print(int code, std::ostream& out, std::ostream& err) const noexcept
{
    if (code < 0 || static_cast<std::size_t>(code) >= std::size(DECISIONS)) {
        return;
    }
    const auto& decision = DECISIONS[code];
    std::size_t retained = used;
    for (const auto& detail : critical) {
        if (detail) {
            ++retained;
        }
    }

    try {
        for (const auto vnum : absent) {
            err << "SKIP boards";
            describe_board_file(vnum, err);
            err << " vnum=" << vnum << " reason=ABSENT\n";
        }

        for (const auto& file : excluded) {
            describe_skip(file, "EXCLUDED", err);
        }

        for (const auto& file : uncatalogued) {
            describe_skip(file, "UNCATALOGUED_BOARD_FILE", err);
        }

        for (const auto& warning : drafts) {
            err << "WARN boards";
            describe_board_file(static_cast<std::int32_t>(warning.vnum), err);
            err << " vnum=" << warning.vnum << " post=" << warning.draft.post
                << " message=" << warning.draft.message_number << " reason=DRAFT_AS_EMPTY\n";
        }

        for (const auto block : ignored_blocks) {
            err << "WARN mail file=";
            block.input.print(err);
            err << " block=" << block.byte << " reason=UNKNOWN_BLOCK_IGNORED\n";
        }

        for (std::size_t index = 0; index < used; ++index) {
            describe(details[index], err);
        }

        for (const auto& detail : critical) {
            if (detail) {
                describe(*detail, err);
            }
        }
        err << decision.advice << '\n';
    } catch (...) {
        // The decision is final. A broken diagnostic stream must not prevent the summary.
    }

    try {
        out << "exit=" << code << ' ' << decision.states << " scan=";
        if (complete) {
            out << "complete";
        } else {
            out << "incomplete";
        }
        out << " errors=" << observed << " omitted=" << observed - retained;
        constexpr std::string_view NAMES[] = { "posts", "letters", "kills", "bans" };
        for (std::size_t index = 0; index < counts.size(); ++index) {
            out << ' ' << NAMES[index] << '=';
            if (counts[index]) {
                out << *counts[index];
            } else {
                out << "unchecked";
            }
        }

        for (const auto store : { Store::COMMAND, Store::BOARDS, Store::MAIL, Store::KILLS, Store::BANS }) {
            out << ' ' << label(store) << "_errors=" << failures[static_cast<std::size_t>(store)];
        }
        out << " wide_references=" << wide_references << " wide_rows=" << wide_rows
            << " drafts=" << drafts.size() << " ignored_blocks=" << ignored_blocks.size()
            << " skipped_files=" << uncatalogued.size() << '\n';
    } catch (...) {
        // Reporting cannot cause publication to be retried.
    }
}
} // namespace rotstool::operational
