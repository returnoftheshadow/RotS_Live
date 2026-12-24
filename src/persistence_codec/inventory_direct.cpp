#include "direct_json.h"
#include "json_stream_reader.h"
#include "object_schema_rules.h"
#include "rots/json/json_writer.h"
#include "schema_stream_helpers.h"
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <tuple>

namespace rots::persistence_codec::detail {
using namespace persistence_dto;
using json::JsonWriter;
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
    constexpr std::uint32_t OBJ_VALUES = 1u << 0;
    constexpr std::uint32_t OBJ_ITEM_NUMBER = 1u << 1;
    constexpr std::uint32_t OBJ_WEIGHT = 1u << 2;
    constexpr std::uint32_t OBJ_TIMER = 1u << 3;
    constexpr std::uint32_t OBJ_WEAR_POS = 1u << 4;
    constexpr std::uint32_t OBJ_LOADED_BY = 1u << 5;
    constexpr std::uint32_t OBJ_VERSION = 1u << 6; // Optional on read.
    constexpr std::uint32_t OBJ_EXTRA_FLAGS = 1u << 7;
    constexpr std::uint32_t OBJ_BITVECTOR = 1u << 8;
    constexpr std::uint32_t OBJ_ENCHANTS = 1u << 9; // Optional on read.
    constexpr std::uint32_t OBJ_AFFECTS = 1u << 10;

    constexpr std::uint32_t REQUIRED_OBJECT_FIELDS = OBJ_VALUES | OBJ_ITEM_NUMBER | OBJ_WEIGHT
        | OBJ_TIMER | OBJ_WEAR_POS | OBJ_LOADED_BY | OBJ_EXTRA_FLAGS | OBJ_BITVECTOR | OBJ_AFFECTS;

    // Bit masks for ObjectRecord::Enchantment members (all required).
    constexpr std::uint32_t ENCH_TYPE = 1u << 0;
    constexpr std::uint32_t ENCH_ALIGN = 1u << 1;
    constexpr std::uint32_t ENCH_AMOUNT = 1u << 2;

    constexpr std::uint32_t REQUIRED_ENCHANT_FIELDS = ENCH_TYPE | ENCH_ALIGN | ENCH_AMOUNT;

    // Bit masks for ObjectRecord::Affect members (all required).
    constexpr std::uint32_t OBJ_AFF_LOCATION = 1u << 0;
    constexpr std::uint32_t OBJ_AFF_MODIFIER = 1u << 1;

    constexpr std::uint32_t REQUIRED_OBJECT_AFFECT_FIELDS = OBJ_AFF_LOCATION | OBJ_AFF_MODIFIER;

    // Bit masks for InventoryBundleRecord::Alias members (all required).
    constexpr std::uint32_t ALIAS_KEYWORD = 1u << 0;
    constexpr std::uint32_t ALIAS_COMMAND = 1u << 1;

    constexpr std::uint32_t REQUIRED_ALIAS_FIELDS = ALIAS_KEYWORD | ALIAS_COMMAND;

    // Bit masks for InventoryBundleRecord::Follower members (all required).
    constexpr std::uint32_t FOL_VNUM = 1u << 0;
    constexpr std::uint32_t FOL_MOUNT_VNUM = 1u << 1;
    constexpr std::uint32_t FOL_WIMPY = 1u << 2;
    constexpr std::uint32_t FOL_EXP = 1u << 3;
    constexpr std::uint32_t FOL_FLAG_CONFIG = 1u << 4;
    constexpr std::uint32_t FOL_SPARE1 = 1u << 5;
    constexpr std::uint32_t FOL_SPARE2 = 1u << 6;
    constexpr std::uint32_t FOL_OBJECTS = 1u << 7;

    constexpr std::uint32_t REQUIRED_FOLLOWER_FIELDS = FOL_VNUM | FOL_MOUNT_VNUM | FOL_WIMPY
        | FOL_EXP | FOL_FLAG_CONFIG | FOL_SPARE1 | FOL_SPARE2 | FOL_OBJECTS;

    // Bit masks for InventoryBundleRecord root members; version is optional on read.
    constexpr std::uint32_t INV_VERSION = 1u << 0; // Optional on read.
    constexpr std::uint32_t INV_RENT = 1u << 1;
    constexpr std::uint32_t INV_OBJECTS = 1u << 2;
    constexpr std::uint32_t INV_BOARD_POINTS = 1u << 3;
    constexpr std::uint32_t INV_ALIASES = 1u << 4;
    constexpr std::uint32_t INV_FOLLOWERS = 1u << 5;

    constexpr std::uint32_t REQUIRED_INVENTORY_ROOT_FIELDS
        = INV_RENT | INV_OBJECTS | INV_BOARD_POINTS | INV_ALIASES | INV_FOLLOWERS;

    // Bit masks for InventoryBundleRecord rent members (all optional on read).
    // Bits 0..7 track spare0..spare7 via RENT_SPARE0 << spare_index.
    constexpr std::uint32_t RENT_SPARE0 = 1u << 0;
    constexpr std::uint32_t RENT_TIME = 1u << 8;
    constexpr std::uint32_t RENT_RENTCODE = 1u << 9;
    constexpr std::uint32_t RENT_NET_COST_PER_HOUR = 1u << 10;
    constexpr std::uint32_t RENT_GOLD = 1u << 11;
    constexpr std::uint32_t RENT_NITEMS = 1u << 12;

    // Writes one validated ObjectRecord. Returns false when loaded_by cannot be written as a
    // player reference.
    [[nodiscard]] bool write_object(JsonWriter& writer, const ObjectRecord& item)
    {
        writer.literal("{\"affects\":[");
        for (std::size_t index = 0; index < OBJECT_AFFECT_COUNT; ++index) {
            const ObjectRecord::Affect& affect = item.affects[index];
            if (index != 0) {
                writer.raw(',');
            }

            writer.literal("{\"location\":");
            writer.number(affect.location);
            writer.literal(",\"modifier\":");
            writer.number(affect.modifier);
            writer.raw('}');
        }

        const std::int64_t bitvector_wire = to_signed_mask(item.bitvector);
        writer.literal("],\"bitvector\":");
        writer.number(bitvector_wire);
        writer.literal(",\"enchants\":[");
        for (std::size_t index = 0; index < item.enchants.size(); ++index) {
            const ObjectRecord::Enchantment& enchantment = item.enchants[index];
            if (index != 0) {
                writer.raw(',');
            }

            writer.literal("{\"align\":\"");
            writer.raw(ENCHANT_ALIGNMENTS[enchantment.alignment]);
            writer.literal("\",\"amount\":");
            writer.number(enchantment.amount);
            writer.literal(",\"type\":\"ob\"}");
        }

        const std::int64_t extra_flags_wire = to_signed_mask(item.extra_flags);
        const std::int32_t prototype_number = item.prototype.value();
        writer.literal("],\"extra_flags\":");
        writer.number(extra_flags_wire);
        writer.literal(",\"item_number\":");
        writer.number(prototype_number);
        writer.literal(",\"loaded_by\":");
        if (!write_player_ref(writer, item.loaded_by)) {
            return false;
        }

        writer.literal(",\"timer\":");
        writer.number(item.timer);
        writer.literal(",\"values\":[");
        for (std::size_t index = 0; index < item.values.size(); ++index) {
            if (index != 0) {
                writer.raw(',');
            }

            writer.number(item.values[index]);
        }

        writer.literal("],\"version\":");
        writer.number(item.version);
        writer.literal(",\"wear_pos\":");
        writer.number(item.wear_position);
        writer.literal(",\"weight\":");
        writer.number(item.weight);
        writer.raw('}');
        return true;
    }

    // Opens the root object, writes "aliases":[ and its elements, and leaves the array open.
    void write_aliases(JsonWriter& writer, const InventoryBundleRecord& record)
    {
        writer.literal("{\"aliases\":[");
        for (std::size_t index = 0; index < record.aliases.size(); ++index) {
            const InventoryBundleRecord::Alias& alias = record.aliases[index];
            if (index != 0) {
                writer.raw(',');
            }

            writer.literal("{\"command\":");
            writer.quoted(alias.command);
            writer.literal(",\"keyword\":");
            writer.quoted(alias.keyword);
            writer.raw('}');
        }
    }

    // Closes the aliases array, writes "board_points":[ and its elements, and leaves the array
    // open.
    void write_board_points(JsonWriter& writer, const InventoryBundleRecord& record)
    {
        writer.literal("],\"board_points\":[");
        for (std::size_t index = 0; index < BOARD_POINT_COUNT; ++index) {
            if (index != 0) {
                writer.raw(',');
            }

            writer.number(record.board_points[index]);
        }
    }

    // Closes the board_points array, writes "followers":[ and its elements, and leaves the array
    // open. Returns false when an object's loaded_by cannot be written as a player reference.
    [[nodiscard]] bool write_followers(JsonWriter& writer, const InventoryBundleRecord& record)
    {
        writer.literal("],\"followers\":[");
        for (std::size_t follower_index = 0; follower_index < record.followers.size();
            ++follower_index) {
            const InventoryBundleRecord::Follower& follower = record.followers[follower_index];
            if (follower_index != 0) {
                writer.raw(',');
            }

            const std::int32_t prototype_number = follower.prototype.value();
            const std::int32_t mount_number = follower.mount.value();
            writer.literal("{\"exp\":");
            writer.number(follower.experience);
            writer.literal(",\"flag_config\":");
            writer.number(follower.flag_config);
            writer.literal(",\"fol_vnum\":");
            writer.number(prototype_number);
            writer.literal(",\"mount_vnum\":");
            writer.number(mount_number);
            writer.literal(",\"objects\":[");
            for (std::size_t object_index = 0; object_index < follower.objects.size();
                ++object_index) {
                if (object_index != 0) {
                    writer.raw(',');
                }

                const ObjectRecord& carried_item = follower.objects[object_index];
                if (!write_object(writer, carried_item)) {
                    return false;
                }
            }

            writer.literal("],\"spare1\":");
            writer.number(follower.spare1);
            writer.literal(",\"spare2\":");
            writer.number(follower.spare2);
            writer.literal(",\"wimpy\":");
            writer.number(follower.wimpy);
            writer.raw('}');
        }

        return true;
    }

    // Closes the objects array, writes rent and version, and closes the root object with '\n'.
    void write_rent_and_version(JsonWriter& writer, const InventoryBundleRecord& record)
    {
        writer.literal("],\"rent\":{\"gold\":");
        writer.number(record.gold);
        writer.literal(",\"net_cost_per_hour\":");
        writer.number(record.net_cost_per_hour);
        writer.literal(",\"nitems\":");
        writer.number(record.item_count);
        writer.literal(",\"rentcode\":");
        writer.number(record.rent_code);
        constexpr std::string_view SPARE_PREFIXES[]
            = { ",\"spare0\":", ",\"spare1\":", ",\"spare2\":", ",\"spare3\":", ",\"spare4\":",
                  ",\"spare5\":", ",\"spare6\":", ",\"spare7\":" };
        static_assert(std::size(SPARE_PREFIXES) == std::tuple_size_v<decltype(record.spare)>,
            "SPARE_PREFIXES must cover every rent spare slot");
        for (std::size_t index = 0; index < record.spare.size(); ++index) {
            writer.raw(SPARE_PREFIXES[index]);
            writer.number(record.spare[index]);
        }

        writer.literal(",\"time\":");
        writer.number(record.saved_at);
        writer.literal("},\"version\":");
        writer.number(record.schema_version);
        writer.literal("}\n");
    }

    // Reads one ObjectRecord enchantment element and appends it to in_out_item.enchants.
    [[nodiscard]] bool read_enchantment(JsonStreamReader& reader, ObjectRecord& in_out_item)
    {
        reader.skip_whitespace();
        const std::size_t element_start = reader.offset();
        std::uint32_t seen_fields = 0;
        ObjectRecord::Enchantment enchantment;
        std::string_view type_text;
        std::string_view alignment_text;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "type") {
                if (!mark_member_seen(seen_fields, ENCH_TYPE)) {
                    return false;
                }

                if (!reader.parse_plain_string_view(type_text)) {
                    return false;
                }

                return type_text == "ob";
            }

            if (key == "align") {
                if (!mark_member_seen(seen_fields, ENCH_ALIGN)) {
                    return false;
                }

                return reader.parse_plain_string_view(alignment_text);
            }

            if (key == "amount") {
                if (!mark_member_seen(seen_fields, ENCH_AMOUNT)) {
                    return false;
                }

                return reader.parse_integer(enchantment.amount);
            }

            return false;
        });
        if (!parsed || seen_fields != REQUIRED_ENCHANT_FIELDS) {
            return false;
        }

        bool matched_alignment = false;
        for (std::size_t index = 0; index < std::size(ENCHANT_ALIGNMENTS); ++index) {
            if (alignment_text == ENCHANT_ALIGNMENTS[index]) {
                enchantment.alignment = static_cast<std::int32_t>(index);
                matched_alignment = true;
                break;
            }
        }

        if (!matched_alignment) {
            return false;
        }

        enchantment.type = ENCHANT_TYPE_OB;
        const std::string_view slice = reader.slice_from(element_start);
        enchantment.source_element.assign(slice);
        in_out_item.enchants.push_back(std::move(enchantment));
        // Allocation bound; validate_object_common() owns the limit.
        return in_out_item.enchants.size() <= MAX_ENCHANTMENTS;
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
            ObjectRecord::Affect& affect = out_item.affects[count];
            ++count;
            std::uint32_t seen_fields = 0;
            const bool affect_parsed = reader.parse_object([&](std::string_view key) -> bool {
                if (key == "location") {
                    if (!mark_member_seen(seen_fields, OBJ_AFF_LOCATION)) {
                        return false;
                    }

                    return reader.parse_integer(affect.location);
                }

                if (key == "modifier") {
                    if (!mark_member_seen(seen_fields, OBJ_AFF_MODIFIER)) {
                        return false;
                    }

                    return reader.parse_integer(affect.modifier);
                }

                return false;
            });
            if (!affect_parsed || seen_fields != REQUIRED_OBJECT_AFFECT_FIELDS) {
                return false;
            }

            const std::string_view slice = reader.slice_from(element_start);
            affect.source_element.assign(slice);
            return true;
        });
        return parsed && count == OBJECT_AFFECT_COUNT;
    }

    // Reads one ObjectRecord from reader.
    [[nodiscard]] bool read_object(JsonStreamReader& reader, ObjectRecord& out_item)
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

                    const bool parsed_value = reader.parse_integer(out_item.values[value_index]);
                    ++value_index;
                    return parsed_value;
                });
                return values_parsed && value_index == out_item.values.size();
            }

            if (key == "item_number") {
                std::int32_t prototype_number = 0;
                if (!mark_member_seen(seen_fields, OBJ_ITEM_NUMBER)) {
                    return false;
                }

                if (!reader.parse_integer(prototype_number)) {
                    return false;
                }

                out_item.prototype = domain_ids::ObjVnum { prototype_number };
                return true;
            }

            if (key == "weight") {
                if (!mark_member_seen(seen_fields, OBJ_WEIGHT)) {
                    return false;
                }

                return reader.parse_integer(out_item.weight);
            }

            if (key == "timer") {
                if (!mark_member_seen(seen_fields, OBJ_TIMER)) {
                    return false;
                }

                return reader.parse_integer(out_item.timer);
            }

            if (key == "wear_pos") {
                if (!mark_member_seen(seen_fields, OBJ_WEAR_POS)) {
                    return false;
                }

                return reader.parse_integer(out_item.wear_position);
            }

            if (key == "loaded_by") {
                if (!mark_member_seen(seen_fields, OBJ_LOADED_BY)) {
                    return false;
                }

                return read_player_ref(reader, out_item.loaded_by);
            }

            if (key == "version") {
                if (!mark_member_seen(seen_fields, OBJ_VERSION)) {
                    return false;
                }

                return reader.parse_integer(out_item.version);
            }

            if (key == "extra_flags") {
                if (!mark_member_seen(seen_fields, OBJ_EXTRA_FLAGS)) {
                    return false;
                }

                return read_wire_mask(reader, out_item.extra_flags);
            }

            if (key == "bitvector") {
                if (!mark_member_seen(seen_fields, OBJ_BITVECTOR)) {
                    return false;
                }

                return read_wire_mask(reader, out_item.bitvector);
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
        if (!parsed || (seen_fields & REQUIRED_OBJECT_FIELDS) != REQUIRED_OBJECT_FIELDS) {
            return false;
        }

        const std::string_view slice = reader.slice_from(element_start);
        out_item.source_element.assign(slice);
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
                if (!mark_member_seen(seen_fields, spare_bit)) {
                    return false;
                }

                return reader.parse_integer(out_record.spare[spare_index]);
            }

            if (key == "time") {
                if (!mark_member_seen(seen_fields, RENT_TIME)) {
                    return false;
                }

                return reader.parse_integer(out_record.saved_at);
            }

            if (key == "rentcode") {
                if (!mark_member_seen(seen_fields, RENT_RENTCODE)) {
                    return false;
                }

                return reader.parse_integer(out_record.rent_code);
            }

            if (key == "net_cost_per_hour") {
                if (!mark_member_seen(seen_fields, RENT_NET_COST_PER_HOUR)) {
                    return false;
                }

                return reader.parse_integer(out_record.net_cost_per_hour);
            }

            if (key == "gold") {
                if (!mark_member_seen(seen_fields, RENT_GOLD)) {
                    return false;
                }

                return reader.parse_integer(out_record.gold);
            }

            if (key == "nitems") {
                if (!mark_member_seen(seen_fields, RENT_NITEMS)) {
                    return false;
                }

                return reader.parse_integer(out_record.item_count);
            }

            return false;
        });
    }

    // Reads one alias entry and appends it to out_record.aliases.
    [[nodiscard]] bool read_alias(JsonStreamReader& reader, InventoryBundleRecord& out_record)
    {
        reader.skip_whitespace();
        const std::size_t element_start = reader.offset();
        InventoryBundleRecord::Alias& alias = out_record.aliases.emplace_back();
        std::uint32_t seen_fields = 0;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "keyword") {
                if (!mark_member_seen(seen_fields, ALIAS_KEYWORD)) {
                    return false;
                }

                return reader.parse_string(alias.keyword);
            }

            if (key == "command") {
                if (!mark_member_seen(seen_fields, ALIAS_COMMAND)) {
                    return false;
                }

                return reader.parse_string(alias.command);
            }

            return false;
        });
        if (!parsed || seen_fields != REQUIRED_ALIAS_FIELDS) {
            return false;
        }

        // Match objects.cpp alias(): reading truncates keywords beyond MAX_ALIAS_KEYWORD_LENGTH.
        if (alias.keyword.size() > MAX_ALIAS_KEYWORD_LENGTH) {
            alias.keyword.resize(MAX_ALIAS_KEYWORD_LENGTH);
        }

        const std::string_view slice = reader.slice_from(element_start);
        alias.source_element.assign(slice);
        return true;
    }

    // Reads one follower entry and its carried objects, appending to out_record.followers.
    [[nodiscard]] bool read_follower(JsonStreamReader& reader, InventoryBundleRecord& out_record)
    {
        reader.skip_whitespace();
        const std::size_t element_start = reader.offset();
        InventoryBundleRecord::Follower& follower = out_record.followers.emplace_back();
        std::uint32_t seen_fields = 0;
        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "fol_vnum") {
                std::int32_t prototype_number = 0;
                if (!mark_member_seen(seen_fields, FOL_VNUM)) {
                    return false;
                }

                if (!reader.parse_integer(prototype_number)) {
                    return false;
                }

                follower.prototype = domain_ids::MobVnum { prototype_number };
                return true;
            }

            if (key == "mount_vnum") {
                std::int32_t mount_number = 0;
                if (!mark_member_seen(seen_fields, FOL_MOUNT_VNUM)) {
                    return false;
                }

                if (!reader.parse_integer(mount_number)) {
                    return false;
                }

                follower.mount = domain_ids::MobVnum { mount_number };
                return true;
            }

            if (key == "wimpy") {
                if (!mark_member_seen(seen_fields, FOL_WIMPY)) {
                    return false;
                }

                return reader.parse_integer(follower.wimpy);
            }

            if (key == "exp") {
                if (!mark_member_seen(seen_fields, FOL_EXP)) {
                    return false;
                }

                return reader.parse_integer(follower.experience);
            }

            if (key == "flag_config") {
                if (!mark_member_seen(seen_fields, FOL_FLAG_CONFIG)) {
                    return false;
                }

                return reader.parse_integer(follower.flag_config);
            }

            if (key == "spare1") {
                if (!mark_member_seen(seen_fields, FOL_SPARE1)) {
                    return false;
                }

                return reader.parse_integer(follower.spare1);
            }

            if (key == "spare2") {
                if (!mark_member_seen(seen_fields, FOL_SPARE2)) {
                    return false;
                }

                return reader.parse_integer(follower.spare2);
            }

            if (key == "objects") {
                if (!mark_member_seen(seen_fields, FOL_OBJECTS)) {
                    return false;
                }

                return reader.parse_array([&]() -> bool {
                    ObjectRecord& item = follower.objects.emplace_back();
                    return read_object(reader, item);
                });
            }

            return false;
        });
        if (!parsed || seen_fields != REQUIRED_FOLLOWER_FIELDS) {
            return false;
        }

        const std::string_view slice = reader.slice_from(element_start);
        follower.source_element.assign(slice);
        return true;
    }

    // Reads all root members of a canonical InventoryBundleRecord JSON document into out_record.
    [[nodiscard]] bool read_inventory_members(
        std::string_view input, InventoryBundleRecord& out_record)
    {
        JsonStreamReader reader(input);
        reader.skip_edge_whitespace();
        if (!reader.has_more() || reader.peek() != '{') {
            return false;
        }

        std::uint32_t root_seen = 0;
        out_record = InventoryBundleRecord { };

        const bool parsed = reader.parse_object([&](std::string_view key) -> bool {
            if (key == "version") {
                if (!mark_member_seen(root_seen, INV_VERSION)) {
                    return false;
                }

                return reader.parse_integer(out_record.schema_version);
            }

            if (key == "rent") {
                if (!mark_member_seen(root_seen, INV_RENT)) {
                    return false;
                }

                return read_rent(reader, out_record);
            }

            if (key == "objects") {
                if (!mark_member_seen(root_seen, INV_OBJECTS)) {
                    return false;
                }

                return reader.parse_array([&]() -> bool {
                    ObjectRecord& item = out_record.objects.emplace_back();
                    return read_object(reader, item);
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

                    const bool parsed_point
                        = reader.parse_integer(out_record.board_points[point_index]);
                    ++point_index;
                    return parsed_point;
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

                return reader.parse_array(
                    [&]() -> bool { return read_follower(reader, out_record); });
            }

            return false;
        });

        reader.skip_edge_whitespace();
        return parsed && reader.at_end()
            && (root_seen & REQUIRED_INVENTORY_ROOT_FIELDS) == REQUIRED_INVENTORY_ROOT_FIELDS;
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
    write_aliases(writer, record);
    write_board_points(writer, record);
    if (!write_followers(writer, record)) {
        return false;
    }

    writer.literal("],\"objects\":[");
    for (std::size_t index = 0; index < record.objects.size(); ++index) {
        if (index != 0) {
            writer.raw(',');
        }

        if (!write_object(writer, record.objects[index])) {
            return false;
        }
    }

    write_rent_and_version(writer, record);
    out_json = writer.take();
    return true;
}

bool try_direct_decode(std::string_view input, InventoryBundleRecord& out_record)
{
    if (!read_inventory_members(input, out_record)) {
        return false;
    }

    return validate_inventory(out_record);
}

} // namespace rots::persistence_codec::detail
