#include "rots/persistence_codec/kill_codec.h"
#include "legacy_word.h"
#include "operational_json.h"
#include <algorithm>
#include <limits>
#include <numeric>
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

    bool earlier(const PkillRecord& left, const PkillRecord& right)
    {
        return left.occurred_at < right.occurred_at;
    }

    bool valid_levels(const KillRecords& records)
    {
        constexpr std::uint8_t MAX_LEVEL = std::numeric_limits<std::uint8_t>::max();
        for (const PkillRecord& entry : records.entries) {
            if (entry.killer_level < 0 || entry.killer_level > MAX_LEVEL
                || entry.victim_level < 0 || entry.victim_level > MAX_LEVEL) {
                return false;
            }
        }
        return true;
    }

    // Read only complete rows. Invalid fields are independent and must both be reported.
    bool append_row(std::string_view row, std::size_t index, DecodeIssues* issues, KillRecords& out_records)
    {
        const std::int32_t killer = *legacy_word(row, KILLER_OFFSET);
        const std::int32_t victim = *legacy_word(row, VICTIM_OFFSET);
        if (killer <= 0 || victim <= 0) {
            if (issues && killer <= 0) {
                issues->report({ index + 1, index * ROW_BYTES + KILLER_OFFSET },
                    DecodeField::KILLER, DecodeReason::NONPOSITIVE_ID);
            }

            if (issues && victim <= 0) {
                issues->report({ index + 1, index * ROW_BYTES + VICTIM_OFFSET },
                    DecodeField::VICTIM, DecodeReason::NONPOSITIVE_ID);
            }
            return false;
        }

        if (issues && (killer > MAX_UNINDEXED_ID || victim > MAX_UNINDEXED_ID)) {
            ++issues->wide_rows;
            issues->wide_references += (killer > MAX_UNINDEXED_ID) + (victim > MAX_UNINDEXED_ID);
        }

        PkillRecord record;
        record.killer = domain_ids::PersistentId { static_cast<std::uint32_t>(killer) };
        record.victim = domain_ids::PersistentId { static_cast<std::uint32_t>(victim) };
        record.occurred_at = *legacy_word(row, 0);
        record.killer_level = static_cast<unsigned char>(row[KILLER_LEVEL]);
        record.victim_level = static_cast<unsigned char>(row[VICTIM_LEVEL]);
        record.killer_points = *legacy_word(row, KILLER_POINTS);
        record.victim_points = *legacy_word(row, VICTIM_POINTS);
        out_records.entries.push_back(record);
        return true;
    }

    // Sort a permutation when reporting so locations follow the same tie decisions as rows.
    void order_history(KillRecords& in_out_records, DecodeIssues* issues)
    {
        std::vector<PkillRecord>& entries = in_out_records.entries;
        if (!issues) {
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
        issues->positions.reserve(order.size());
        for (const std::size_t index : order) {
            sorted.push_back(entries[index]);
            issues->positions.push_back({ index + 1, index * ROW_BYTES });
        }
        entries = std::move(sorted);
    }
} // namespace

Result<KillRecords> decode_legacy_kills(std::string_view bytes, DecodeIssues* issues)
{
    const std::size_t count = bytes.size() / ROW_BYTES;
    if (bytes.size() > MAX_LEGACY_BYTES || count > MAX_ENTRIES) {
        if (issues) {
            issues->complete = false;
            auto field = DecodeField::RECORD;
            if (bytes.size() > MAX_LEGACY_BYTES) {
                field = DecodeField::FILE_SIZE;
            }
            issues->report({ }, field, DecodeReason::LIMIT);
        }
        return Result<KillRecords>::failure(CodecError::INVALID_RECORD);
    }

    KillRecords records;
    records.entries.reserve(count);
    bool valid = true;
    for (std::size_t index = 0; index < count; ++index) {
        const std::string_view row = bytes.substr(index * ROW_BYTES, ROW_BYTES);
        if (!append_row(row, index, issues, records)) {
            valid = false;
        }
    }

    if (bytes.size() % ROW_BYTES != 0) {
        if (issues) {
            issues->complete = false;
            issues->report({ count + 1, count * ROW_BYTES }, DecodeField::RECORD, DecodeReason::TRUNCATED);
        }
        return Result<KillRecords>::failure(CodecError::MALFORMED);
    }

    if (!valid) {
        return Result<KillRecords>::failure(CodecError::INVALID_RECORD);
    }

    order_history(records, issues);
    return Result<KillRecords>::success(std::move(records));
}

Result<KillRecords> decode_kills(std::string_view bytes)
{
    Result<KillRecords> decoded = operational_json::decode<KillRecords>(bytes, FIELDS);
    const KillRecords* records = decoded.value();
    if (!records) {
        return decoded;
    }

    if (!valid_levels(*records)) {
        return Result<KillRecords>::failure(CodecError::INVALID_RECORD);
    }

    if (std::is_sorted(records->entries.begin(), records->entries.end(), earlier)) {
        return decoded;
    }

    KillRecords ordered = *records;
    order_history(ordered, nullptr);
    return Result<KillRecords>::success(std::move(ordered));
}

Result<std::string> encode_kills(const KillRecords& records, std::size_t max_bytes)
{
    if (records.entries.size() > MAX_ENTRIES || !valid_levels(records)) {
        return Result<std::string>::failure(CodecError::INVALID_RECORD);
    }

    if (std::is_sorted(records.entries.begin(), records.entries.end(), earlier)) {
        return operational_json::encode(records, FIELDS, max_bytes);
    }

    KillRecords ordered = records;
    order_history(ordered, nullptr);
    return operational_json::encode(ordered, FIELDS, max_bytes);
}

Result<std::size_t> measure_kills(const KillRecords& records, std::size_t max_bytes)
{
    if (records.entries.size() > MAX_ENTRIES || !valid_levels(records)) {
        return Result<std::size_t>::failure(CodecError::INVALID_RECORD);
    }

    // Reordering entries changes neither field widths nor the number of separators.
    return operational_json::measure(records, FIELDS, max_bytes);
}

} // namespace rots::persistence_codec
