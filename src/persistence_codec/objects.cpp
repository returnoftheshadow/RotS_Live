#include "object_schema_rules.h"
#include "schema.h"
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace rots::persistence_codec::detail {
using namespace persistence_dto;
namespace {
    // Maps one enchantment. "ob" is the only supported type.
    [[nodiscard]] bool enchant(Fields fields, ObjectRecord::Enchantment& in_out_item)
    {
        // Only bounds the ENCHANT_ALIGNMENTS index; validate_object_common() checks the rest.
        if (in_out_item.alignment < 0
            || static_cast<std::size_t>(in_out_item.alignment) >= std::size(ENCHANT_ALIGNMENTS)) {
            return false;
        }

        std::string type = "ob";
        std::string alignment(ENCHANT_ALIGNMENTS[in_out_item.alignment]);
        if (!fields.field("type", type)) {
            return false;
        }

        if (type != "ob") {
            return false;
        }

        if (!fields.field("align", alignment)) {
            return false;
        }

        if (!fields.field("amount", in_out_item.amount)) {
            return false;
        }

        if (fields.writing) {
            return true;
        }

        for (std::size_t index = 0; index < std::size(ENCHANT_ALIGNMENTS); ++index) {
            if (alignment == ENCHANT_ALIGNMENTS[index]) {
                in_out_item.alignment = static_cast<std::int32_t>(index);
                in_out_item.type = ENCHANT_TYPE_OB;
                return true;
            }
        }

        return false;
    }

    // Flags are saved as signed 32-bit integers, so bit 31 is written as a negative value.
    [[nodiscard]] bool mask(
        Fields fields, std::string_view key, bit_flags::BitFlags& in_out_bits)
    {
        std::int64_t value = to_signed_mask(in_out_bits);
        if (!fields.field(key, value)) {
            return false;
        }

        in_out_bits = static_cast<std::uint32_t>(value);
        return true;
    }

    // Maps one object affect slot (location and modifier).
    [[nodiscard]] bool object_affect(Fields fields, ObjectRecord::Affect& in_out_effect)
    {
        if (!fields.field("location", in_out_effect.location)) {
            return false;
        }

        return fields.field("modifier", in_out_effect.modifier);
    }

    // Maps one saved object record and its nested enchantments and affects.
    [[nodiscard]] bool object(Fields fields, ObjectRecord& in_out_item)
    {
        if (!fields.fixed_sequence("values", in_out_item.values)) {
            return false;
        }

        if (!fields.field("item_number", in_out_item.prototype)) {
            return false;
        }

        if (!fields.field("weight", in_out_item.weight)) {
            return false;
        }

        if (!fields.field("timer", in_out_item.timer)) {
            return false;
        }

        if (!fields.field("wear_pos", in_out_item.wear_position)) {
            return false;
        }

        if (!fields.field("loaded_by", in_out_item.loaded_by)) {
            return false;
        }

        if (!fields.field("version", in_out_item.version, Presence::OPTIONAL)) {
            return false;
        }

        if (!mask(fields, "extra_flags", in_out_item.extra_flags)) {
            return false;
        }

        if (!mask(fields, "bitvector", in_out_item.bitvector)) {
            return false;
        }

        if (!fields.array("enchants", in_out_item.enchants, enchant, Presence::OPTIONAL)) {
            return false;
        }

        return fields.array("affects", in_out_item.affects, object_affect);
    }

    // Maps one follower companion record and its carried objects.
    [[nodiscard]] bool follower(Fields fields, InventoryBundleRecord::Follower& in_out_companion)
    {
        if (!fields.field("fol_vnum", in_out_companion.prototype)) {
            return false;
        }

        if (!fields.field("mount_vnum", in_out_companion.mount)) {
            return false;
        }

        if (!fields.field("wimpy", in_out_companion.wimpy)) {
            return false;
        }

        if (!fields.field("exp", in_out_companion.experience)) {
            return false;
        }

        if (!fields.field("flag_config", in_out_companion.flag_config)) {
            return false;
        }

        if (!fields.field("spare1", in_out_companion.spare1)) {
            return false;
        }

        if (!fields.field("spare2", in_out_companion.spare2)) {
            return false;
        }

        return fields.array("objects", in_out_companion.objects, object);
    }

    // Maps one alias. Reading truncates the keyword to MAX_ALIAS_KEYWORD_LENGTH bytes; writing
    // keeps it whole.
    [[nodiscard]] bool alias(Fields fields, InventoryBundleRecord::Alias& in_out_entry)
    {
        if (!fields.field("keyword", in_out_entry.keyword)) {
            return false;
        }

        if (!fields.field("command", in_out_entry.command)) {
            return false;
        }

        if (!fields.writing && in_out_entry.keyword.size() > MAX_ALIAS_KEYWORD_LENGTH) {
            in_out_entry.keyword.resize(MAX_ALIAS_KEYWORD_LENGTH);
        }

        return true;
    }

    // Maps one deposit: an item at depth 0, then its contents, each at most one level deeper than
    // the object before it.
    [[nodiscard]] bool slot(Fields fields, BankVaultRecord::Slot& in_out_entry)
    {
        if (!fields.field("deposited", in_out_entry.deposited)) {
            return false;
        }

        if (in_out_entry.deposited < 0) {
            return false;
        }

        if (!fields.array("objects", in_out_entry.objects, object)) {
            return false;
        }

        if (in_out_entry.objects.empty() || in_out_entry.objects.front().wear_position != 0) {
            return false;
        }

        // Vault objects keep 32-bit values and wear positions; only the common rules apply.
        for (const ObjectRecord& item : in_out_entry.objects) {
            if (!validate_object_common(item)) {
                return false;
            }
        }

        for (std::size_t index = 1; index < in_out_entry.objects.size(); ++index) {
            const std::int32_t depth = in_out_entry.objects[index].wear_position;
            if (depth < 1 || depth - 1 > in_out_entry.objects[index - 1].wear_position) {
                return false;
            }
        }

        return true;
    }

    // Maps one event. Reading truncates victim_name to 29 bytes.
    [[nodiscard]] bool exploit(Fields fields, ExploitEntry& in_out_entry)
    {
        if (!fields.field("type", in_out_entry.type, Presence::OPTIONAL)) {
            return false;
        }

        if (!fields.field("chtime", in_out_entry.time_text, Presence::OPTIONAL)) {
            return false;
        }

        if (!fields.field("victim_name", in_out_entry.victim_name, Presence::OPTIONAL)) {
            return false;
        }

        if (!fields.field("victim_level", in_out_entry.victim_level, Presence::OPTIONAL)) {
            return false;
        }

        if (!fields.field("killer_level", in_out_entry.killer_level, Presence::OPTIONAL)) {
            return false;
        }

        if (!fields.field("int_param", in_out_entry.detail, Presence::OPTIONAL)) {
            return false;
        }

        if (!fields.field("victim_id", in_out_entry.victim, Presence::OPTIONAL)) {
            return false;
        }

        if (!fields.writing && in_out_entry.victim_name.size() > 29) {
            in_out_entry.victim_name.resize(29);
        }

        return in_out_entry.time_text.size() <= 29 && in_out_entry.victim_name.size() <= 29;
    }
} // namespace

bool schema(Fields fields, InventoryBundleRecord& in_out_record)
{
    const auto rent_fields = [&](Fields rent) -> bool {
        constexpr std::string_view SPARE_KEYS[] = { "spare0", "spare1", "spare2", "spare3",
            "spare4", "spare5", "spare6", "spare7" };
        static_assert(std::size(SPARE_KEYS) == std::tuple_size_v<decltype(in_out_record.spare)>,
            "SPARE_KEYS must cover every rent spare slot");
        for (std::size_t index = 0; index < in_out_record.spare.size(); ++index) {
            if (!rent.field(SPARE_KEYS[index], in_out_record.spare[index], Presence::OPTIONAL)) {
                return false;
            }
        }

        if (!rent.field("time", in_out_record.saved_at, Presence::OPTIONAL)) {
            return false;
        }

        if (!rent.field("rentcode", in_out_record.rent_code, Presence::OPTIONAL)) {
            return false;
        }

        if (!rent.field("net_cost_per_hour", in_out_record.net_cost_per_hour, Presence::OPTIONAL)) {
            return false;
        }

        if (!rent.field("gold", in_out_record.gold, Presence::OPTIONAL)) {
            return false;
        }

        return rent.field("nitems", in_out_record.item_count, Presence::OPTIONAL);
    };
    if (!fields.field("version", in_out_record.schema_version, Presence::OPTIONAL)) {
        return false;
    }

    if (!fields.member("rent", rent_fields)) {
        return false;
    }

    if (!fields.array("objects", in_out_record.objects, object)) {
        return false;
    }

    if (!fields.sequence("board_points", in_out_record.board_points)) {
        return false;
    }

    if (!fields.array("aliases", in_out_record.aliases, alias)) {
        return false;
    }

    if (!fields.array("followers", in_out_record.followers, follower)) {
        return false;
    }

    return validate_inventory(in_out_record);
}

bool schema(Fields fields, BankVaultRecord& in_out_record)
{
    if (!fields.field("version", in_out_record.schema_version)) {
        return false;
    }

    if (in_out_record.schema_version != 1) {
        return false;
    }

    if (!fields.field("coins", in_out_record.coins)) {
        return false;
    }

    if (in_out_record.coins < 0) {
        return false;
    }

    return fields.array("slots", in_out_record.slots, slot);
}

bool schema(Fields fields, ExploitHistory& in_out_record)
{
    if (!fields.field("version", in_out_record.schema_version, Presence::OPTIONAL)) {
        return false;
    }

    if (in_out_record.schema_version != 1) {
        return false;
    }

    return fields.array("records", in_out_record.entries, exploit, Presence::OPTIONAL);
}
} // namespace rots::persistence_codec::detail
