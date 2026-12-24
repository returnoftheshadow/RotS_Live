#ifndef ROTS_PERSISTENCE_CODEC_SCHEMA_STREAM_HELPERS_H
#define ROTS_PERSISTENCE_CODEC_SCHEMA_STREAM_HELPERS_H

#include "json_stream_reader.h"
#include "rots/bit_flags/bit_flags.h"
#include "rots/domain_ids/domain_ids.h"
#include "rots/json/json_writer.h"
#include "rots/persistence_dto/player_reference.h"
#include "value_rules.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace rots::persistence_codec::detail {

// Appends a persistent player ID or a negative historical reference to writer. Returns false
// when valid_player_reference() rejects reference.
[[nodiscard]] inline bool write_player_ref(
    json::JsonWriter& writer, const persistence_dto::PlayerReference& reference)
{
    if (!valid_player_reference(reference)) {
        return false;
    }

    if (const auto* historical = std::get_if<std::int64_t>(&reference)) {
        writer.number(*historical);
        return true;
    }

    const domain_ids::PersistentId& identity = std::get<domain_ids::PersistentId>(reference);
    const std::uint64_t persistent_id = identity.value();
    writer.number(persistent_id);
    return true;
}

// Reads a legacy signed-32-bit wire flag mask into unsigned BitFlags.
[[nodiscard]] inline bool read_wire_mask(
    JsonStreamReader& reader, bit_flags::BitFlags& out_bits) noexcept
{
    std::int64_t signed_value = 0;
    if (!reader.parse_integer(signed_value)) {
        return false;
    }

    if (!fits_int32(signed_value)) {
        return false;
    }

    out_bits = static_cast<std::uint32_t>(signed_value);
    return true;
}

// Reads a player ID or any negative 64-bit historical reference. "-0" normalizes to
// PersistentId{0u} to match the DOM path.
[[nodiscard]] inline bool read_player_ref(
    JsonStreamReader& reader, persistence_dto::PlayerReference& out_reference) noexcept
{
    if (!reader.has_more()) {
        return false;
    }

    if (reader.peek() == '-') {
        std::int64_t historical = 0;
        if (!reader.parse_integer(historical)) {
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

// Reads an array of flag names into out_values.
[[nodiscard]] inline bool read_flag_array(
    JsonStreamReader& reader, std::vector<std::string>& out_values)
{
    out_values.clear();
    return reader.parse_array([&]() -> bool {
        std::string_view name;
        if (!reader.parse_plain_string_view(name)) {
            return false;
        }

        out_values.emplace_back(name);
        return true;
    });
}

} // namespace rots::persistence_codec::detail

#endif
