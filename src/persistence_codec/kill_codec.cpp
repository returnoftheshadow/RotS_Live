#include "rots/persistence_codec/kill_codec.h"
#include "legacy_word.h"
#include "operational_json.h"
#include <algorithm>
#include <limits>
#include <numeric>
#include <optional>
#include <utility>

namespace rots::persistence_codec {
namespace {
    using persistence_dto::PkillRecord;
    constexpr operational_json::Field<PkillRecord> FIELDS[] = {
        { "killer", &PkillRecord::killer },
        { "victim", &PkillRecord::victim },
        { "occurred_at", &PkillRecord::occurred_at },
        { "killer_level", &PkillRecord::killer_level },
        { "victim_level", &PkillRecord::victim_level },
        { "killer_points", &PkillRecord::killer_points },
        { "victim_points", &PkillRecord::victim_points }
    };

    constexpr std::size_t ROW_BYTES = 24;
    constexpr std::size_t KILLER_OFFSET = 4;
    constexpr std::size_t VICTIM_OFFSET = 8;
    constexpr std::size_t KILLER_LEVEL = 12;
    constexpr std::size_t VICTIM_LEVEL = 13;
    constexpr std::size_t KILLER_POINTS = 16;
    constexpr std::size_t VICTIM_POINTS = 20;
    constexpr std::int32_t MAX_UNINDEXED_ID = 2'147'483'645;

    // Orders kill records by ascending occurrence timestamp.
    [[nodiscard]] bool earlier(const PkillRecord& left, const PkillRecord& right)
    {
        return left.occurred_at < right.occurred_at;
    }

    // True when a record names neither player and its victim has no level. Every real victim is a
    // player of level 1 or more, so such a record holds no kill.
    [[nodiscard]] bool is_blank(const PkillRecord& record)
    {
        return !record.killer && !record.victim && record.victim_level == 0;
    }

    // True when no record is blank and every level fits an unsigned byte.
    [[nodiscard]] bool valid_records(const KillRecords& records)
    {
        constexpr std::uint8_t MAX_LEVEL = std::numeric_limits<std::uint8_t>::max();
        for (const PkillRecord& entry : records.entries) {
            if (entry.killer_level < 0 || entry.killer_level > MAX_LEVEL
                || entry.victim_level < 0 || entry.victim_level > MAX_LEVEL || is_blank(entry)) {
                return false;
            }
        }

        return true;
    }

    // The player a nonnegative legacy ID names, or nothing for 0. The server stores 0 for an orc
    // follower, which has no player ID, and older servers stored 0 for a player missing from their
    // index.
    [[nodiscard]] std::optional<domain_ids::PersistentId> player_reference(std::int32_t legacy_id)
    {
        if (legacy_id == 0) {
            return std::nullopt;
        }

        return domain_ids::PersistentId { static_cast<std::uint32_t>(legacy_id) };
    }

    // Appends one decoded 24-byte row to out_records.entries, reporting negative IDs and a blank row,
    // and counting wide IDs and absent players, in in_out_issues when supplied.
    [[nodiscard]] bool append_row(
        std::string_view row, std::size_t index, DecodeIssues* in_out_issues,
        KillRecords& out_records)
    {
        const std::optional<std::int32_t> killer_word = legacy_word(row, KILLER_OFFSET);
        const std::optional<std::int32_t> victim_word = legacy_word(row, VICTIM_OFFSET);
        const std::int32_t killer = *killer_word;
        const std::int32_t victim = *victim_word;
        if (killer < 0 || victim < 0) {
            if (in_out_issues != nullptr && killer < 0) {
                in_out_issues->report({ index + 1, index * ROW_BYTES + KILLER_OFFSET },
                    DecodeField::KILLER, DecodeReason::NEGATIVE_ID);
            }

            if (in_out_issues != nullptr && victim < 0) {
                in_out_issues->report({ index + 1, index * ROW_BYTES + VICTIM_OFFSET },
                    DecodeField::VICTIM, DecodeReason::NEGATIVE_ID);
            }

            return false;
        }

        if (in_out_issues != nullptr && (killer > MAX_UNINDEXED_ID || victim > MAX_UNINDEXED_ID)) {
            ++in_out_issues->wide_rows;
            in_out_issues->wide_references
                += (killer > MAX_UNINDEXED_ID) + (victim > MAX_UNINDEXED_ID);
        }

        const std::optional<std::int32_t> occurred_word = legacy_word(row, 0);
        const std::optional<std::int32_t> killer_points_word = legacy_word(row, KILLER_POINTS);
        const std::optional<std::int32_t> victim_points_word = legacy_word(row, VICTIM_POINTS);
        PkillRecord record;
        record.killer = player_reference(killer);
        record.victim = player_reference(victim);
        record.occurred_at = *occurred_word;
        record.killer_level = static_cast<unsigned char>(row[KILLER_LEVEL]);
        record.victim_level = static_cast<unsigned char>(row[VICTIM_LEVEL]);
        record.killer_points = *killer_points_word;
        record.victim_points = *victim_points_word;
        if (is_blank(record)) {
            if (in_out_issues != nullptr) {
                in_out_issues->report({ index + 1, index * ROW_BYTES },
                    DecodeField::RECORD, DecodeReason::INVALID_VALUE);
            }

            return false;
        }

        if (in_out_issues != nullptr && !record.killer) {
            ++in_out_issues->kills_without_player_killer;
        }

        if (in_out_issues != nullptr && !record.victim) {
            ++in_out_issues->kills_without_victim;
        }

        out_records.entries.push_back(record);
        return true;
    }

    // Sorts in_out_records by ascending time, appending output-order positions to
    // out_issues->positions when supplied.
    void order_history(KillRecords& in_out_records, DecodeIssues* out_issues)
    {
        std::vector<PkillRecord>& entries = in_out_records.entries;
        if (out_issues == nullptr) {
            std::stable_sort(entries.begin(), entries.end(), earlier);
            return;
        }

        std::vector<std::size_t> order(entries.size());
        std::iota(order.begin(), order.end(), std::size_t { 0 });
        std::stable_sort(order.begin(), order.end(), [&entries](std::size_t left, std::size_t right) -> bool {
            return earlier(entries[left], entries[right]);
        });

        std::vector<PkillRecord> sorted;
        sorted.reserve(order.size());
        out_issues->positions.reserve(order.size());
        for (const std::size_t index : order) {
            sorted.push_back(entries[index]);
            out_issues->positions.push_back({ index + 1, index * ROW_BYTES });
        }

        entries = std::move(sorted);
    }
} // namespace

Result<KillRecords> decode_legacy_kills(std::string_view bytes, DecodeIssues* out_issues)
{
    const std::size_t count = bytes.size() / ROW_BYTES;
    if (bytes.size() > MAX_LEGACY_BYTES || count > MAX_ENTRIES) {
        if (out_issues != nullptr) {
            out_issues->complete = false;
            DecodeField field = DecodeField::RECORD;
            if (bytes.size() > MAX_LEGACY_BYTES) {
                field = DecodeField::FILE_SIZE;
            }

            out_issues->report({ }, field, DecodeReason::LIMIT);
        }

        return Result<KillRecords>::failure(CodecError::INVALID_RECORD);
    }

    KillRecords records;
    records.entries.reserve(count);
    bool valid = true;
    for (std::size_t index = 0; index < count; ++index) {
        const std::string_view row = bytes.substr(index * ROW_BYTES, ROW_BYTES);
        if (!append_row(row, index, out_issues, records)) {
            valid = false;
        }
    }

    if (bytes.size() % ROW_BYTES != 0) {
        if (out_issues != nullptr) {
            out_issues->complete = false;
            out_issues->report({ count + 1, count * ROW_BYTES }, DecodeField::RECORD, DecodeReason::TRUNCATED);
        }

        return Result<KillRecords>::failure(CodecError::MALFORMED);
    }

    if (!valid) {
        return Result<KillRecords>::failure(CodecError::INVALID_RECORD);
    }

    order_history(records, out_issues);
    return Result<KillRecords>::success(std::move(records));
}

Result<KillRecords> decode_kills(std::string_view bytes)
{
    Result<KillRecords> decoded = operational_json::decode<KillRecords>(bytes, FIELDS);
    const KillRecords* records = decoded.value();
    if (records == nullptr) {
        return decoded;
    }

    if (!valid_records(*records)) {
        return Result<KillRecords>::failure(CodecError::INVALID_RECORD);
    }

    const bool already_sorted
        = std::is_sorted(records->entries.begin(), records->entries.end(), earlier);
    if (already_sorted) {
        return decoded;
    }

    KillRecords ordered = *records;
    order_history(ordered, nullptr);
    return Result<KillRecords>::success(std::move(ordered));
}

Result<std::string> encode_kills(const KillRecords& records, std::size_t max_bytes)
{
    if (records.entries.size() > MAX_ENTRIES) {
        return Result<std::string>::failure(CodecError::INVALID_RECORD);
    }

    if (!valid_records(records)) {
        return Result<std::string>::failure(CodecError::INVALID_RECORD);
    }

    const bool already_sorted
        = std::is_sorted(records.entries.begin(), records.entries.end(), earlier);
    if (already_sorted) {
        return operational_json::encode(records, FIELDS, max_bytes);
    }

    KillRecords ordered = records;
    order_history(ordered, nullptr);
    return operational_json::encode(ordered, FIELDS, max_bytes);
}

Result<std::size_t> measure_kills(const KillRecords& records, std::size_t max_bytes)
{
    if (records.entries.size() > MAX_ENTRIES) {
        return Result<std::size_t>::failure(CodecError::INVALID_RECORD);
    }

    if (!valid_records(records)) {
        return Result<std::size_t>::failure(CodecError::INVALID_RECORD);
    }

    // Reordering entries changes neither field widths nor the number of separators.
    return operational_json::measure(records, FIELDS, max_bytes);
}

} // namespace rots::persistence_codec
