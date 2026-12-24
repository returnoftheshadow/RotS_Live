#include "rots/persistence_codec/ban_codec.h"
#include "operational_json.h"
#include "rots/persistence_codec/operational_limits.h"
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace rots::persistence_codec {
namespace {
    using persistence_dto::BanRecord;

    constexpr std::string_view WHITESPACE = " \t\n\v\f\r";
    constexpr std::int32_t NEW_CHARACTERS = 1;
    constexpr std::int32_t UNAPPROVED_CHARACTERS = 2;
    constexpr std::int32_t ALL_CONNECTIONS = 3;
    constexpr operational_json::Field<BanRecord> FIELDS[] = {
        { "site_hex", &BanRecord::site, MAX_BAN_SITE_BYTES },
        { "actor_hex", &BanRecord::actor, MAX_BAN_ACTOR_BYTES },
        { "level", &BanRecord::level },
        { "created_at", &BanRecord::created_at },
    };

    // The server reads each site and issuer as a single C string token.
    bool valid_name(std::string_view text, std::size_t limit)
    {
        return !text.empty() && text.size() <= limit && text.find('\0') == std::string_view::npos
            && text.find_first_of(WHITESPACE) == std::string_view::npos;
    }

    // True when every ban record fits the entry limit, level range, and token constraints.
    [[nodiscard]] bool valid_bans(const BanRecords& records)
    {
        if (records.entries.size() > MAX_ENTRIES) {
            return false;
        }

        for (const BanRecord& entry : records.entries) {
            if (entry.level < NEW_CHARACTERS || entry.level > ALL_CONNECTIONS) {
                return false;
            }

            if (!valid_name(entry.site, MAX_BAN_SITE_BYTES)) {
                return false;
            }

            if (!valid_name(entry.actor, MAX_BAN_ACTOR_BYTES)) {
                return false;
            }
        }

        return true;
    }

    // Orders ban records by ascending creation timestamp.
    [[nodiscard]] bool earlier(const BanRecord& left, const BanRecord& right)
    {
        return left.created_at < right.created_at;
    }

    // A borrowed legacy token and its byte offset. Empty text marks the end of the file.
    struct Token {
        std::string_view text; // Original bytes, without surrounding whitespace.
        std::size_t offset; // Zero-based position in the original file.
    };

    // Advances in_out_cursor past the next whitespace-delimited token and returns it.
    [[nodiscard]] Token next_token(std::string_view input, std::size_t& in_out_cursor)
    {
        const std::size_t start = input.find_first_not_of(WHITESPACE, in_out_cursor);
        if (start == std::string_view::npos) {
            return { { }, input.size() };
        }

        const std::size_t end = input.find_first_of(WHITESPACE, start);
        in_out_cursor = std::min(input.size(), end);
        return { input.substr(start, in_out_cursor - start), start };
    }

    // Maps a legacy ban keyword ("new", "select", "all") to its numeric level, or nullopt.
    [[nodiscard]] std::optional<std::int32_t> parse_level(std::string_view token)
    {
        if (token == "new") {
            return NEW_CHARACTERS;
        }

        if (token == "select") {
            return UNAPPROVED_CHARACTERS;
        }

        if (token == "all") {
            return ALL_CONNECTIONS;
        }

        return std::nullopt;
    }

    // The legacy decimal format allows a leading plus. Require the entire token to fit.
    std::optional<std::int32_t> parse_date(std::string_view token)
    {
        if (token.empty() || token.size() > MAX_BAN_DATE_BYTES) {
            return std::nullopt;
        }

        if (token.front() == '+') {
            token.remove_prefix(1);
            if (token.empty() || token.front() == '-') {
                return std::nullopt;
            }
        }

        std::int32_t date = 0;
        const char* end = token.data() + token.size();
        const std::from_chars_result parsed = std::from_chars(token.data(), end, date);
        if (parsed.ec != std::errc { } || parsed.ptr != end) {
            return std::nullopt;
        }
        return date;
    }

    // Keep token views with the original group through sorting. Copy text only after validation.
    struct PendingBan {
        std::string_view site; // Source spelling of the site.
        std::string_view actor; // Source spelling of the issuer.
        std::int32_t level; // Validated restriction.
        std::int32_t date; // Signed seconds in the legacy format.
        SourcePosition source; // Position of the group's first token.
    };

    // Records a LIMIT or INVALID_VALUE diagnostic for token in in_out_issues.
    void report_invalid(DecodeIssues& in_out_issues, std::size_t group, DecodeField field,
        Token token, std::size_t limit)
    {
        DecodeReason reason = DecodeReason::INVALID_VALUE;
        if (token.text.size() > limit) {
            reason = DecodeReason::LIMIT;
        }

        in_out_issues.report({ group, token.offset }, field, reason);
    }

    // Validates one complete four-token group, appending valid entries to out_accepted.
    void read_group(Token level, Token site, Token date, Token actor, std::size_t group,
        DecodeIssues& in_out_issues, std::vector<PendingBan>& out_accepted)
    {
        const std::optional<std::int32_t> restriction = parse_level(level.text);
        if (!restriction) {
            in_out_issues.report({ group, level.offset }, DecodeField::LEVEL, DecodeReason::INVALID_VALUE);
        }

        const bool valid_site = valid_name(site.text, MAX_BAN_SITE_BYTES);
        if (!valid_site) {
            report_invalid(in_out_issues, group, DecodeField::SITE, site, MAX_BAN_SITE_BYTES);
        }

        const std::optional<std::int32_t> timestamp = parse_date(date.text);
        if (!timestamp) {
            report_invalid(in_out_issues, group, DecodeField::DATE, date, MAX_BAN_DATE_BYTES);
        }

        const bool valid_actor = valid_name(actor.text, MAX_BAN_ACTOR_BYTES);
        if (!valid_actor) {
            report_invalid(in_out_issues, group, DecodeField::ACTOR, actor, MAX_BAN_ACTOR_BYTES);
        }

        if (restriction && valid_site && timestamp && valid_actor) {
            out_accepted.push_back(
                { site.text, actor.text, *restriction, *timestamp, { group, level.offset } });
        }
    }

    // Sorts in_out_accepted by creation time, returning owned records and appending output-order
    // source positions to out_issues->positions when supplied.
    [[nodiscard]] BanRecords ordered_bans(
        std::vector<PendingBan>& in_out_accepted, DecodeIssues* out_issues)
    {
        std::stable_sort(in_out_accepted.begin(), in_out_accepted.end(),
            [](const PendingBan& left, const PendingBan& right) -> bool {
                return left.date < right.date;
            });
        BanRecords records;
        records.entries.reserve(in_out_accepted.size());
        if (out_issues != nullptr) {
            out_issues->positions.reserve(in_out_accepted.size());
        }

        for (const PendingBan& entry : in_out_accepted) {
            BanRecord record { std::string(entry.site), std::string(entry.actor), entry.level, entry.date };
            records.entries.push_back(std::move(record));
            if (out_issues != nullptr) {
                out_issues->positions.push_back(entry.source);
            }
        }

        return records;
    }
} // namespace

Result<BanRecords> decode_legacy_bans(std::string_view bytes, DecodeIssues* out_issues)
{
    DecodeIssues silent(0);
    DecodeIssues* report = out_issues;
    if (report == nullptr) {
        report = &silent;
    }

    if (bytes.size() > MAX_LEGACY_BYTES) {
        report->report({ }, DecodeField::FILE_SIZE, DecodeReason::LIMIT);
        report->complete = false;
        return Result<BanRecords>::failure(CodecError::INVALID_RECORD);
    }

    std::vector<PendingBan> accepted;
    std::size_t cursor = 0;
    for (std::size_t group = 1;; ++group) {
        const Token level = next_token(bytes, cursor);
        if (level.text.empty()) {
            break;
        }

        if (group > MAX_ENTRIES) {
            report->report({ group, level.offset }, DecodeField::RECORD, DecodeReason::LIMIT);
            report->complete = false;
            return Result<BanRecords>::failure(CodecError::INVALID_RECORD);
        }

        const Token site = next_token(bytes, cursor);
        const Token date = next_token(bytes, cursor);
        const Token actor = next_token(bytes, cursor);
        if (actor.text.empty()) {
            DecodeField missing = DecodeField::ACTOR;
            if (site.text.empty()) {
                missing = DecodeField::SITE;
            } else if (date.text.empty()) {
                missing = DecodeField::DATE;
            }

            report->report({ group, bytes.size() }, missing, DecodeReason::TRUNCATED);
            report->complete = false;
            return Result<BanRecords>::failure(CodecError::MALFORMED);
        }

        read_group(level, site, date, actor, group, *report, accepted);
    }

    if (report->observed != 0) {
        return Result<BanRecords>::failure(CodecError::INVALID_RECORD);
    }

    BanRecords records = ordered_bans(accepted, out_issues);
    return Result<BanRecords>::success(std::move(records));
}

Result<BanRecords> decode_bans(std::string_view bytes)
{
    Result<BanRecords> decoded = operational_json::decode<BanRecords>(bytes, FIELDS);
    if (!decoded) {
        return decoded;
    }

    const BanRecords& records = *decoded.value();
    if (!valid_bans(records)) {
        return Result<BanRecords>::failure(CodecError::INVALID_RECORD);
    }

    const bool already_sorted
        = std::is_sorted(records.entries.begin(), records.entries.end(), earlier);
    if (already_sorted) {
        return decoded;
    }

    BanRecords ordered = records;
    std::stable_sort(ordered.entries.begin(), ordered.entries.end(), earlier);
    return Result<BanRecords>::success(std::move(ordered));
}

Result<std::string> encode_bans(const BanRecords& records, std::size_t max_bytes)
{
    if (!valid_bans(records)) {
        return Result<std::string>::failure(CodecError::INVALID_RECORD);
    }

    const bool already_sorted
        = std::is_sorted(records.entries.begin(), records.entries.end(), earlier);
    if (already_sorted) {
        return operational_json::encode(records, FIELDS, max_bytes);
    }

    BanRecords ordered = records;
    std::stable_sort(ordered.entries.begin(), ordered.entries.end(), earlier);
    return operational_json::encode(ordered, FIELDS, max_bytes);
}

Result<std::size_t> measure_bans(const BanRecords& records, std::size_t max_bytes)
{
    if (!valid_bans(records)) {
        return Result<std::size_t>::failure(CodecError::INVALID_RECORD);
    }
    // Reordering complete entries cannot change the byte count.
    return operational_json::measure(records, FIELDS, max_bytes);
}
} // namespace rots::persistence_codec
