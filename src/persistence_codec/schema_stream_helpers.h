#ifndef ROTS_PERSISTENCE_CODEC_SCHEMA_STREAM_HELPERS_H
#define ROTS_PERSISTENCE_CODEC_SCHEMA_STREAM_HELPERS_H

#include "character_names.h"
#include "json_stream_reader.h"
#include "object_schema_rules.h"
#include "rots/bit_flags/bit_flags.h"
#include "rots/domain_ids/domain_ids.h"
#include "rots/json/json_writer.h"
#include "rots/persistence_dto/player_reference.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace rots::persistence_codec::detail {

// Appends a persistent player ID or a negative signed-32-bit historical reference to writer.
// Returns false when a historical reference is non-negative or outside int32 range.
[[nodiscard]] inline bool write_player_ref(
    json::JsonWriter& writer, const persistence_dto::PlayerReference& reference)
{
    if (const auto* historical = std::get_if<std::int64_t>(&reference)) {
        if (*historical >= 0 || !fits_int32(*historical)) {
            return false;
        }

        writer.number(*historical);
        return true;
    }

    const std::uint64_t persistent_id = std::get<domain_ids::PersistentId>(reference).value();
    writer.number(persistent_id);
    return true;
}

// Reads a signed integer guaranteed to fit int32_t into out_value.
[[nodiscard]] inline bool read_int32_from_int64(
    JsonStreamReader& reader, std::int64_t& out_value) noexcept
{
    return reader.parse_integer(out_value) && fits_int32(out_value);
}

// Reads a legacy signed-32-bit wire flag mask into unsigned BitFlags.
[[nodiscard]] inline bool read_wire_mask(
    JsonStreamReader& reader, bit_flags::BitFlags& out_bits) noexcept
{
    std::int64_t signed_value = 0;
    if (!read_int32_from_int64(reader, signed_value)) {
        return false;
    }

    out_bits = static_cast<std::uint32_t>(signed_value);
    return true;
}

// Reads a player ID or negative historical reference. "-0" normalizes to PersistentId{0u}
// to match the DOM path.
[[nodiscard]] inline bool read_player_ref(
    JsonStreamReader& reader, persistence_dto::PlayerReference& out_reference) noexcept
{
    if (!reader.has_more()) {
        return false;
    }

    if (reader.peek() == '-') {
        std::int64_t historical = 0;
        if (!read_int32_from_int64(reader, historical)) {
            return false;
        }

        if (historical == 0) {
            out_reference.emplace<domain_ids::PersistentId>(0u);
        } else {
            out_reference.emplace<std::int64_t>(historical);
        }

        return true;
    }

    std::uint64_t identity = 0;
    if (!reader.parse_integer(identity)) {
        return false;
    }

    out_reference.emplace<domain_ids::PersistentId>(identity);
    return true;
}

// Parses an array of known flag names against table into out_values and writes their OR mask.
template <std::size_t Count>
[[nodiscard]] inline bool read_flag_array(JsonStreamReader& reader,
    std::vector<std::string>& out_values, const Flag (&table)[Count], std::uint32_t& out_mask)
{
    out_values.clear();
    std::uint32_t combined = 0;
    const bool parsed = reader.parse_array([&]() -> bool {
        std::string_view name;
        if (!reader.parse_plain_string_view(name)) {
            return false;
        }

        std::uint32_t bit = 0;
        if (!find_flag_mask(name, table, bit)) {
            return false;
        }

        combined |= bit;
        out_values.emplace_back(name);
        return true;
    });
    if (!parsed) {
        return false;
    }

    out_mask = combined;
    return true;
}

} // namespace rots::persistence_codec::detail

#endif
