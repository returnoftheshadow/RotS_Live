#include "direct_json.h"
#include "object_schema_rules.h"
#include "rots/json/json_stream_reader.h"
#include "rots/json/json_writer.h"
#include "schema_stream_helpers.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace rots::persistence_codec::detail {
using namespace persistence_dto;
using json::JsonStreamReader;
using json::JsonWriter;
using json::mark_member_seen;
namespace {
    // Invariant: every writer emits object members in strict ASCII lexicographical key order so
    // output matches render(schema(record)) + "\n" byte for byte.

    // Capacity hints only; std::string grows automatically if a record exceeds these estimates.
    constexpr std::size_t INVENTORY_BASE_HINT = 512;
    constexpr std::size_t OBJECT_BYTES_HINT = 240;
    constexpr std::size_t ALIAS_BYTES_HINT = 64;
    constexpr std::size_t FOLLOWER_BYTES_HINT = 512;
    constexpr std::size_t EDITED_OUTPUT_HEADROOM = 64;

    // Bit masks for ObjectRecord members; version and enchants are optional.
    enum ObjectFieldBit : std::uint32_t {
        OBJ_VALUES = 1u << 0,
        OBJ_ITEM_NUMBER = 1u << 1,
        OBJ_WEIGHT = 1u << 2,
        OBJ_TIMER = 1u << 3,
        OBJ_WEAR_POS = 1u << 4,
        OBJ_LOADED_BY = 1u << 5,
        OBJ_VERSION = 1u << 6, // Optional on read.
        OBJ_EXTRA_FLAGS = 1u << 7,
        OBJ_BITVECTOR = 1u << 8,
        OBJ_ENCHANTS = 1u << 9, // Optional on read.
        OBJ_AFFECTS = 1u << 10,
    };

    constexpr std::uint32_t REQUIRED_OBJECT_FIELDS = OBJ_VALUES | OBJ_ITEM_NUMBER | OBJ_WEIGHT
        | OBJ_TIMER | OBJ_WEAR_POS | OBJ_LOADED_BY | OBJ_EXTRA_FLAGS | OBJ_BITVECTOR | OBJ_AFFECTS;

    // Bit masks for ObjectRecord::Enchantment members (all required).
    enum EnchantFieldBit : std::uint32_t {
        ENCH_TYPE = 1u << 0,
        ENCH_ALIGN = 1u << 1,
        ENCH_AMOUNT = 1u << 2,
    };

    constexpr std::uint32_t REQUIRED_ENCHANT_FIELDS = ENCH_TYPE | ENCH_ALIGN | ENCH_AMOUNT;

    // Bit masks for ObjectRecord::Affect members (all required).
    enum ObjectAffectFieldBit : std::uint32_t {
        OBJ_AFF_LOCATION = 1u << 0,
        OBJ_AFF_MODIFIER = 1u << 1,
    };

    constexpr std::uint32_t REQUIRED_OBJECT_AFFECT_FIELDS = OBJ_AFF_LOCATION | OBJ_AFF_MODIFIER;

    // Bit masks for InventoryBundleRecord::Alias members (all required).
    enum AliasFieldBit : std::uint32_t {
        ALIAS_KEYWORD = 1u << 0,
        ALIAS_COMMAND = 1u << 1,
    };

    constexpr std::uint32_t REQUIRED_ALIAS_FIELDS = ALIAS_KEYWORD | ALIAS_COMMAND;

    // Bit masks for InventoryBundleRecord::Follower members (all required).
    enum FollowerFieldBit : std::uint32_t {
        FOL_VNUM = 1u << 0,
        FOL_MOUNT_VNUM = 1u << 1,
        FOL_WIMPY = 1u << 2,
        FOL_EXP = 1u << 3,
        FOL_FLAG_CONFIG = 1u << 4,
        FOL_SPARE1 = 1u << 5,
        FOL_SPARE2 = 1u << 6,
        FOL_OBJECTS = 1u << 7,
    };

    constexpr std::uint32_t REQUIRED_FOLLOWER_FIELDS = FOL_VNUM | FOL_MOUNT_VNUM | FOL_WIMPY
        | FOL_EXP | FOL_FLAG_CONFIG | FOL_SPARE1 | FOL_SPARE2 | FOL_OBJECTS;

    // Bit masks for InventoryBundleRecord root members; version is optional on read.
    enum InventoryRootBit : std::uint32_t {
        INV_VERSION = 1u << 0, // Optional on read.
        INV_RENT = 1u << 1,
        INV_OBJECTS = 1u << 2,
        INV_BOARD_POINTS = 1u << 3,
        INV_ALIASES = 1u << 4,
        INV_FOLLOWERS = 1u << 5,
    };

    constexpr std::uint32_t REQUIRED_INVENTORY_ROOT_FIELDS
        = INV_RENT | INV_OBJECTS | INV_BOARD_POINTS | INV_ALIASES | INV_FOLLOWERS;

    // Bit masks for InventoryBundleRecord rent members (all optional on read).
    enum RentFieldBit : std::uint32_t {
        RENT_SPARE0 = 1u << 0,
        RENT_TIME = 1u << 8,
        RENT_RENTCODE = 1u << 9,
        RENT_NET_COST_PER_HOUR = 1u << 10,
        RENT_GOLD = 1u << 11,
        RENT_NITEMS = 1u << 12,
    };

    // Validates one ObjectRecord against the requested limits before emitting JSON.
    [[nodiscard]] bool validate_object(const ObjectRecord& item, ObjectLimits limits) noexcept
    {
        if (item.affects.size() != OBJECT_AFFECT_COUNT || item.enchants.size() > MAX_ENCHANTMENTS
            || !satisfies_object_limits(item, limits)) {
            return false;
        }

        for (const auto& affect : item.affects) {
            if (affect.location < 0 || affect.location > 255) {
                return false;
            }
        }

        for (const auto& enchantment : item.enchants) {
            if (!fits_short(enchantment.amount) || enchantment.type != 1
                || enchantment.alignment < 0 || enchantment.alignment > 2) {
                return false;
            }
        }

        return true;
    }

    // Writes one validated ObjectRecord in canonical key order.
    [[nodiscard]] bool write_object(
        JsonWriter& writer, const ObjectRecord& item, ObjectLimits limits)
    {
        if (!validate_object(item, limits)) {
            return false;
        }

        writer.literal("{\"affects\":[");
        for (std::size_t index = 0; index < OBJECT_AFFECT_COUNT; ++index) {
            const auto& affect = item.affects[index];
            if (index != 0) {
                writer.raw(',');
            }

            writer.literal("{\"location\":");
            writer.integer(affect.location);
            writer.literal(",\"modifier\":");
            writer.integer(affect.modifier);
            writer.raw('}');
        }

        writer.literal("],\"bitvector\":");
        writer.integer(to_signed_mask(item.bitvector));
        writer.literal(",\"enchants\":[");
        for (std::size_t index = 0; index < item.enchants.size(); ++index) {
            const auto& enchantment = item.enchants[index];
            if (index != 0) {
                writer.raw(',');
            }

            writer.literal("{\"align\":\"");
            writer.raw(ENCHANT_ALIGNMENTS[enchantment.alignment]);
            writer.literal("\",\"amount\":");
            writer.integer(enchantment.amount);
            writer.literal(",\"type\":\"ob\"}");
        }

        writer.literal("],\"extra_flags\":");
        writer.integer(to_signed_mask(item.extra_flags));
        writer.literal(",\"item_number\":");
        writer.integer(item.prototype.value());
        writer.literal(",\"loaded_by\":");
        if (!write_player_ref(writer, item.loaded_by)) {
            return false;
        }

        writer.literal(",\"timer\":");
        writer.integer(item.timer);
        writer.literal(",\"values\":[");
        for (std::size_t index = 0; index < item.values.size(); ++index) {
            if (index != 0) {
                writer.raw(',');
            }

            writer.integer(item.values[index]);
        }

        writer.literal("],\"version\":");
        writer.integer(item.version);
        writer.literal(",\"wear_pos\":");
        writer.integer(item.wear_position);
        writer.literal(",\"weight\":");
        writer.integer(item.weight);
        writer.raw('}');
        return true;
    }

    // Validates inventory-level invariants before writing JSON bytes.
    [[nodiscard]] bool validate_inventory(const InventoryBundleRecord& record) noexcept
    {
        if ((record.schema_version != 1 && record.schema_version != 2)
            || record.board_points.size() != BOARD_POINT_COUNT || !fits_int32(record.saved_at)) {
            return false;
        }

        for (std::int32_t board_point : record.board_points) {
            if (!fits_short(board_point)) {
                return false;
            }
        }

        for (std::size_t index = 0; index < SPARE_SHORT_COUNT; ++index) {
            if (!fits_short(record.spare[index])) {
                return false;
            }
        }

        return true;
    }

    // Writes the alias array in canonical key order.
    [[nodiscard]] bool write_aliases(JsonWriter& writer, const InventoryBundleRecord& record)
    {
        writer.literal("{\"aliases\":[");
        for (std::size_t index = 0; index < record.aliases.size(); ++index) {
            const auto& alias = record.aliases[index];
            if (alias.keyword.empty() || alias.keyword.size() > MAX_ALIAS_KEYWORD_LENGTH
                || alias.command.empty()
                || alias.command.size() >= static_cast<std::size_t>(INT32_MAX)
                || !json::has_no_null_byte(alias.keyword)
                || !json::has_no_null_byte(alias.command)) {
                return false;
            }

            if (index != 0) {
                writer.raw(',');
            }

            writer.literal("{\"command\":");
            writer.quoted(alias.command);
            writer.literal(",\"keyword\":");
            writer.quoted(alias.keyword);
            writer.raw('}');
        }

        return true;
    }

    // Writes the followers array and each follower's inventory objects in canonical key order.
    [[nodiscard]] bool write_followers(JsonWriter& writer, const InventoryBundleRecord& record)
    {
        writer.literal("],\"followers\":[");
        for (std::size_t follower_index = 0; follower_index < record.followers.size();
            ++follower_index) {
            const auto& follower = record.followers[follower_index];
            if (follower.prototype.value() == END_RECORD) {
                return false;
            }

            if (follower_index != 0) {
                writer.raw(',');
            }

            writer.literal("{\"exp\":");
            writer.integer(follower.experience);
            writer.literal(",\"flag_config\":");
            writer.integer(follower.flag_config);
            writer.literal(",\"fol_vnum\":");
            writer.integer(follower.prototype.value());
            writer.literal(",\"mount_vnum\":");
            writer.integer(follower.mount.value());
            writer.literal(",\"objects\":[");
            for (std::size_t object_index = 0; object_index < follower.objects.size();
                ++object_index) {
                if (object_index != 0) {
                    writer.raw(',');
                }

                const auto& carried_item = follower.objects[object_index];
                if (!write_object(writer, carried_item, ObjectLimits::INVENTORY)) {
                    return false;
                }
            }

            writer.literal("],\"spare1\":");
            writer.integer(follower.spare1);
            writer.literal(",\"spare2\":");
            writer.integer(follower.spare2);
            writer.literal(",\"wimpy\":");
            writer.integer(follower.wimpy);
            writer.raw('}');
        }

        return true;
    }

    // Writes the rent header object and trailing schema version in canonical key order.
    void write_rent_and_version(JsonWriter& writer, const InventoryBundleRecord& record)
    {
        writer.literal("],\"rent\":{\"gold\":");
        writer.integer(record.gold);
        writer.literal(",\"net_cost_per_hour\":");
        writer.integer(record.net_cost_per_hour);
        writer.literal(",\"nitems\":");
        writer.integer(record.item_count);
        writer.literal(",\"rentcode\":");
        writer.integer(record.rent_code);
        constexpr std::string_view SPARE_PREFIXES[]
            = { ",\"spare0\":", ",\"spare1\":", ",\"spare2\":", ",\"spare3\":", ",\"spare4\":",
                  ",\"spare5\":", ",\"spare6\":", ",\"spare7\":" };
        for (std::size_t index = 0; index < record.spare.size(); ++index) {
            writer.raw(SPARE_PREFIXES[index]);
            writer.integer(record.spare[index]);
        }

        writer.literal(",\"time\":");
        writer.integer(record.saved_at);
        writer.literal("},\"version\":");
        writer.integer(record.schema_version);
        writer.literal("}\n");
    }

    // Reads one ObjectRecord enchantment element and appends it to out_item.enchants.
    [[nodiscard]] bool read_enchantment(JsonStreamReader& reader, ObjectRecord& out_item)
    {
        reader.skip_whitespace();
        const std::size_t element_start = reader.offset();
        std::uint32_t seen_fields = 0;
        ObjectRecord::Enchantment enchantment;
        std::string_view type_text;
        std::string_view alignment_text;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "type") {
                return mark_member_seen(seen_fields, ENCH_TYPE)
                    && reader.parse_plain_string_view(type_text) && type_text == "ob";
            }

            if (key == "align") {
                return mark_member_seen(seen_fields, ENCH_ALIGN)
                    && reader.parse_plain_string_view(alignment_text);
            }

            if (key == "amount") {
                return mark_member_seen(seen_fields, ENCH_AMOUNT)
                    && reader.parse_integer(enchantment.amount);
            }

            return false;
        });
        if (!parsed || seen_fields != REQUIRED_ENCHANT_FIELDS || !fits_short(enchantment.amount)) {
            return false;
        }

        bool matched_alignment = false;
        for (std::size_t index = 0; index < 3; ++index) {
            if (alignment_text == ENCHANT_ALIGNMENTS[index]) {
                enchantment.alignment = static_cast<std::int32_t>(index);
                matched_alignment = true;
                break;
            }
        }

        if (!matched_alignment) {
            return false;
        }

        enchantment.type = 1;
        enchantment.source_element.assign(reader.slice_from(element_start));
        out_item.enchants.push_back(std::move(enchantment));
        return out_item.enchants.size() <= MAX_ENCHANTMENTS;
    }

    // Reads the fixed OBJECT_AFFECT_COUNT affect entries into out_item.affects.
    [[nodiscard]] bool read_object_affects(JsonStreamReader& reader, ObjectRecord& out_item)
    {
        out_item.affects.resize(OBJECT_AFFECT_COUNT);
        std::size_t count = 0;
        const bool parsed = reader.parse_array([&]() -> bool {
            if (count >= OBJECT_AFFECT_COUNT) {
                return false;
            }

            reader.skip_whitespace();
            const std::size_t element_start = reader.offset();
            auto& affect = out_item.affects[count];
            ++count;
            std::uint32_t seen_fields = 0;
            const bool affect_parsed = reader.parse_object([&](std::string_view key) -> bool {
                if (key == "location") {
                    return mark_member_seen(seen_fields, OBJ_AFF_LOCATION)
                        && reader.parse_integer(affect.location) && affect.location >= 0
                        && affect.location <= 255;
                }

                if (key == "modifier") {
                    return mark_member_seen(seen_fields, OBJ_AFF_MODIFIER)
                        && reader.parse_integer(affect.modifier);
                }

                return false;
            });
            if (!affect_parsed || seen_fields != REQUIRED_OBJECT_AFFECT_FIELDS) {
                return false;
            }

            affect.source_element.assign(reader.slice_from(element_start));
            return true;
        });
        return parsed && count == OBJECT_AFFECT_COUNT;
    }

    // Reads one ObjectRecord from reader and validates limits.
    [[nodiscard]] bool read_object(
        JsonStreamReader& reader, ObjectRecord& out_item, ObjectLimits limits)
    {
        reader.skip_whitespace();
        const std::size_t element_start = reader.offset();
        std::uint32_t seen_fields = 0;
        out_item.enchants.clear();
        out_item.version = 0;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "values") {
                if (!mark_member_seen(seen_fields, OBJ_VALUES)) {
                    return false;
                }

                std::size_t value_index = 0;
                const bool values_parsed = reader.parse_array([&]() -> bool {
                    if (value_index >= out_item.values.size()) {
                        return false;
                    }

                    const bool ok = reader.parse_integer(out_item.values[value_index]);
                    ++value_index;
                    return ok;
                });
                return values_parsed && value_index == out_item.values.size();
            }

            if (key == "item_number") {
                std::int32_t prototype_number = 0;
                if (!mark_member_seen(seen_fields, OBJ_ITEM_NUMBER)
                    || !reader.parse_integer(prototype_number)) {
                    return false;
                }

                out_item.prototype = domain_ids::ObjVnum { prototype_number };
                return true;
            }

            if (key == "weight") {
                return mark_member_seen(seen_fields, OBJ_WEIGHT)
                    && reader.parse_integer(out_item.weight);
            }

            if (key == "timer") {
                return mark_member_seen(seen_fields, OBJ_TIMER)
                    && reader.parse_integer(out_item.timer);
            }

            if (key == "wear_pos") {
                return mark_member_seen(seen_fields, OBJ_WEAR_POS)
                    && reader.parse_integer(out_item.wear_position);
            }

            if (key == "loaded_by") {
                return mark_member_seen(seen_fields, OBJ_LOADED_BY)
                    && read_player_ref(reader, out_item.loaded_by);
            }

            if (key == "version") {
                return mark_member_seen(seen_fields, OBJ_VERSION)
                    && reader.parse_integer(out_item.version);
            }

            if (key == "extra_flags") {
                return mark_member_seen(seen_fields, OBJ_EXTRA_FLAGS)
                    && read_wire_mask(reader, out_item.extra_flags);
            }

            if (key == "bitvector") {
                return mark_member_seen(seen_fields, OBJ_BITVECTOR)
                    && read_wire_mask(reader, out_item.bitvector);
            }

            if (key == "enchants") {
                if (!mark_member_seen(seen_fields, OBJ_ENCHANTS)) {
                    return false;
                }

                return reader.parse_array(
                    [&]() -> bool { return read_enchantment(reader, out_item); });
            }

            if (key == "affects") {
                if (!mark_member_seen(seen_fields, OBJ_AFFECTS)) {
                    return false;
                }

                return read_object_affects(reader, out_item);
            }

            return false;
        });
        if (!parsed || (seen_fields & REQUIRED_OBJECT_FIELDS) != REQUIRED_OBJECT_FIELDS
            || !satisfies_object_limits(out_item, limits)) {
            return false;
        }

        out_item.source_element.assign(reader.slice_from(element_start));
        return true;
    }

    // Reads the inventory rent object into out_record.
    [[nodiscard]] bool read_rent(JsonStreamReader& reader, InventoryBundleRecord& out_record)
    {
        std::uint32_t seen_fields = 0;
        return reader.parse_object([&](std::string_view key) -> bool {
            if (key.size() == 6 && key.substr(0, 5) == "spare" && key[5] >= '0' && key[5] <= '7') {
                const auto spare_index = static_cast<std::size_t>(key[5] - '0');
                const std::uint32_t spare_bit = RENT_SPARE0 << spare_index;
                if (!mark_member_seen(seen_fields, spare_bit)
                    || !reader.parse_integer(out_record.spare[spare_index])) {
                    return false;
                }

                return spare_index >= SPARE_SHORT_COUNT
                    || fits_short(out_record.spare[spare_index]);
            }

            if (key == "time") {
                return mark_member_seen(seen_fields, RENT_TIME)
                    && read_int32_from_int64(reader, out_record.saved_at);
            }

            if (key == "rentcode") {
                return mark_member_seen(seen_fields, RENT_RENTCODE)
                    && reader.parse_integer(out_record.rent_code);
            }

            if (key == "net_cost_per_hour") {
                return mark_member_seen(seen_fields, RENT_NET_COST_PER_HOUR)
                    && reader.parse_integer(out_record.net_cost_per_hour);
            }

            if (key == "gold") {
                return mark_member_seen(seen_fields, RENT_GOLD)
                    && reader.parse_integer(out_record.gold);
            }

            if (key == "nitems") {
                return mark_member_seen(seen_fields, RENT_NITEMS)
                    && reader.parse_integer(out_record.item_count);
            }

            return false;
        });
    }

    // Reads one alias entry and appends it to out_record.aliases, truncating overlong keywords
    // to match alias() in objects.cpp.
    [[nodiscard]] bool read_alias(JsonStreamReader& reader, InventoryBundleRecord& out_record)
    {
        reader.skip_whitespace();
        const std::size_t element_start = reader.offset();
        auto& alias = out_record.aliases.emplace_back();
        std::uint32_t seen_fields = 0;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "keyword") {
                return mark_member_seen(seen_fields, ALIAS_KEYWORD)
                    && reader.parse_string(alias.keyword);
            }

            if (key == "command") {
                return mark_member_seen(seen_fields, ALIAS_COMMAND)
                    && reader.parse_string(alias.command);
            }

            return false;
        });
        if (!parsed || seen_fields != REQUIRED_ALIAS_FIELDS || alias.keyword.empty()
            || alias.command.empty()
            || alias.command.size() >= static_cast<std::size_t>(INT32_MAX)) {
            return false;
        }

        // Match objects.cpp alias(): reading truncates keywords beyond MAX_ALIAS_KEYWORD_LENGTH.
        if (alias.keyword.size() > MAX_ALIAS_KEYWORD_LENGTH) {
            alias.keyword.resize(MAX_ALIAS_KEYWORD_LENGTH);
        }

        alias.source_element.assign(reader.slice_from(element_start));
        return true;
    }

    // Reads one follower entry and its carried objects, appending to out_record.followers.
    [[nodiscard]] bool read_follower(JsonStreamReader& reader, InventoryBundleRecord& out_record)
    {
        reader.skip_whitespace();
        const std::size_t element_start = reader.offset();
        auto& follower = out_record.followers.emplace_back();
        std::uint32_t seen_fields = 0;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "fol_vnum") {
                std::int32_t prototype_number = 0;
                if (!mark_member_seen(seen_fields, FOL_VNUM)
                    || !reader.parse_integer(prototype_number) || prototype_number == END_RECORD) {
                    return false;
                }

                follower.prototype = domain_ids::MobVnum { prototype_number };
                return true;
            }

            if (key == "mount_vnum") {
                std::int32_t mount_number = 0;
                if (!mark_member_seen(seen_fields, FOL_MOUNT_VNUM)
                    || !reader.parse_integer(mount_number)) {
                    return false;
                }

                follower.mount = domain_ids::MobVnum { mount_number };
                return true;
            }

            if (key == "wimpy") {
                return mark_member_seen(seen_fields, FOL_WIMPY)
                    && reader.parse_integer(follower.wimpy);
            }

            if (key == "exp") {
                return mark_member_seen(seen_fields, FOL_EXP)
                    && reader.parse_integer(follower.experience);
            }

            if (key == "flag_config") {
                return mark_member_seen(seen_fields, FOL_FLAG_CONFIG)
                    && reader.parse_integer(follower.flag_config);
            }

            if (key == "spare1") {
                return mark_member_seen(seen_fields, FOL_SPARE1)
                    && reader.parse_integer(follower.spare1);
            }

            if (key == "spare2") {
                return mark_member_seen(seen_fields, FOL_SPARE2)
                    && reader.parse_integer(follower.spare2);
            }

            if (key == "objects") {
                if (!mark_member_seen(seen_fields, FOL_OBJECTS)) {
                    return false;
                }

                return reader.parse_array([&]() -> bool {
                    auto& item = follower.objects.emplace_back();
                    return read_object(reader, item, ObjectLimits::INVENTORY);
                });
            }

            return false;
        });
        if (!parsed || seen_fields != REQUIRED_FOLLOWER_FIELDS) {
            return false;
        }

        follower.source_element.assign(reader.slice_from(element_start));
        return true;
    }
} // namespace

bool direct_encode(const InventoryBundleRecord& record, std::string& out_json)
{
    if (!validate_inventory(record)) {
        return false;
    }

    std::size_t capacity_hint = INVENTORY_BASE_HINT + record.objects.size() * OBJECT_BYTES_HINT
        + record.aliases.size() * ALIAS_BYTES_HINT + record.followers.size() * FOLLOWER_BYTES_HINT;
    if (!record.source_json.empty()) {
        capacity_hint = record.source_json.size() + EDITED_OUTPUT_HEADROOM;
    }

    JsonWriter writer(capacity_hint);
    if (!write_aliases(writer, record)) {
        return false;
    }

    writer.literal("],\"board_points\":[");
    for (std::size_t index = 0; index < BOARD_POINT_COUNT; ++index) {
        if (index != 0) {
            writer.raw(',');
        }

        writer.integer(record.board_points[index]);
    }

    if (!write_followers(writer, record)) {
        return false;
    }

    writer.literal("],\"objects\":[");
    for (std::size_t index = 0; index < record.objects.size(); ++index) {
        if (index != 0) {
            writer.raw(',');
        }

        if (!write_object(writer, record.objects[index], ObjectLimits::INVENTORY)) {
            return false;
        }
    }

    write_rent_and_version(writer, record);
    out_json = writer.take();
    return true;
}

bool try_direct_decode(std::string_view input, InventoryBundleRecord& out_record)
{
    JsonStreamReader reader(input);
    std::uint32_t root_seen = 0;
    out_record = InventoryBundleRecord { };

    const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
        if (key == "version") {
            return mark_member_seen(root_seen, INV_VERSION)
                && reader.parse_integer(out_record.schema_version)
                && (out_record.schema_version == 1 || out_record.schema_version == 2);
        }

        if (key == "rent") {
            return mark_member_seen(root_seen, INV_RENT) && read_rent(reader, out_record);
        }

        if (key == "objects") {
            if (!mark_member_seen(root_seen, INV_OBJECTS)) {
                return false;
            }

            return reader.parse_array([&]() -> bool {
                auto& item = out_record.objects.emplace_back();
                return read_object(reader, item, ObjectLimits::INVENTORY);
            });
        }

        if (key == "board_points") {
            if (!mark_member_seen(root_seen, INV_BOARD_POINTS)) {
                return false;
            }

            std::size_t point_index = 0;
            const bool points_parsed = reader.parse_array([&]() -> bool {
                if (point_index >= BOARD_POINT_COUNT) {
                    return false;
                }

                const bool ok = reader.parse_integer(out_record.board_points[point_index])
                    && fits_short(out_record.board_points[point_index]);
                ++point_index;
                return ok;
            });
            return points_parsed && point_index == BOARD_POINT_COUNT;
        }

        if (key == "aliases") {
            if (!mark_member_seen(root_seen, INV_ALIASES)) {
                return false;
            }

            return reader.parse_array([&]() -> bool { return read_alias(reader, out_record); });
        }

        if (key == "followers") {
            if (!mark_member_seen(root_seen, INV_FOLLOWERS)) {
                return false;
            }

            return reader.parse_array([&]() -> bool { return read_follower(reader, out_record); });
        }

        return false;
    });

    reader.skip_whitespace();
    return parsed && reader.at_end()
        && (root_seen & REQUIRED_INVENTORY_ROOT_FIELDS) == REQUIRED_INVENTORY_ROOT_FIELDS;
}

} // namespace rots::persistence_codec::detail
