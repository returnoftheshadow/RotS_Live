#ifndef ROTS_PERSISTENCE_CODEC_OPERATIONAL_JSON_H
#define ROTS_PERSISTENCE_CODEC_OPERATIONAL_JSON_H

#include "rots/persistence_codec/codec_result.h"
#include "rots/persistence_codec/operational_limits.h"
#include "rots/persistence_dto/operational_records.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace rots::persistence_codec::operational_json {

// One v1 property in canonical output order. Only optional IDs may be absent.
template <class Entry>
struct Field {
    std::string_view name; // Unique ASCII identifier of at most 32 bytes, borrowed from the codec.
    // The member's type selects its wire representation in both directions.
    std::variant<std::int32_t Entry::*, std::int64_t Entry::*, std::string Entry::*,
        domain_ids::PersistentId Entry::*, std::optional<domain_ids::PersistentId> Entry::*>
        member;
    std::size_t max_bytes = 0; // Maximum decoded bytes for a hex string.
};

namespace detail {
    // A borrowed schema for one operation on boards, mail, kills or bans.
    template <class Records>
    struct Schema {
        using Entry = typename decltype(Records::entries)::value_type;
        const Field<Entry>* fields; // Ordered properties owned by the caller.
        std::size_t count; // Number of fields per entry, including optional ones.
        std::size_t capacity; // Format-specific ceiling within the collection limit.

        // Decode exactly one complete v1 document.
        [[nodiscard]] Result<Records> read(std::string_view input) const;
        // Count canonical bytes, appending them to out_json when supplied.
        [[nodiscard]] Result<std::size_t> write(const Records& records, std::size_t max_bytes, std::string* out_json) const;
    };
}

// Borrow all inputs only during the call. Keep entry order. Format codecs apply their
// own semantic validation and sorting. Malformed syntax maps to MALFORMED, unsupported
// shapes or values and budget violations to INVALID_RECORD.
template <class Records, class Entry, std::size_t Count>
[[nodiscard]] Result<Records> decode(std::string_view input, const Field<Entry> (&fields)[Count],
    std::size_t capacity = MAX_ENTRIES)
{
    const detail::Schema<Records> schema { fields, Count, capacity };
    return schema.read(input);
}

// Return the exact encoded size under the same ceilings as encode, without producing a string.
template <class Records, class Entry, std::size_t Count>
[[nodiscard]] Result<std::size_t> measure(const Records& records, const Field<Entry> (&fields)[Count],
    std::size_t max_bytes, std::size_t capacity = MAX_ENTRIES)
{
    const detail::Schema<Records> schema { fields, Count, capacity };
    return schema.write(records, max_bytes, nullptr);
}

// Return owned compact JSON in supplied order, or INVALID_RECORD for invalid fields or excess bytes.
template <class Records, class Entry, std::size_t Count>
[[nodiscard]] Result<std::string> encode(const Records& records, const Field<Entry> (&fields)[Count],
    std::size_t max_bytes, std::size_t capacity = MAX_ENTRIES)
{
    const detail::Schema<Records> schema { fields, Count, capacity };
    std::string output;
    const Result<std::size_t> written = schema.write(records, max_bytes, &output);
    if (!written) {
        return Result<std::string>::failure(*written.error());
    }

    return Result<std::string>::success(std::move(output));
}

} // namespace rots::persistence_codec::operational_json

#endif
