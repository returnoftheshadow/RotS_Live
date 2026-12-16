#include "schema.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace rots::persistence_codec::detail {
using namespace persistence_dto;
namespace {
    // The current binary loader treats this ID as the end of a section.
    constexpr std::int32_t END_RECORD = -17;

    [[nodiscard]] bool fits_short(std::int32_t number)
    {
        return number >= INT16_MIN && number <= INT16_MAX;
    }

    // Maps one enchantment. "ob" is the only supported type.
    [[nodiscard]] bool enchant(Fields fields, ObjectRecord::Enchantment& in_out_item)
    {
        constexpr std::string_view alignments[] = { "neutral", "good", "evil" };
        if (fields.writing
            && (!fits_short(in_out_item.amount) || in_out_item.type != 1
                || in_out_item.alignment < 0 || in_out_item.alignment > 2)) {
            return false;
        }

        std::string type = "ob";
        std::string alignment(alignments[in_out_item.alignment]);
        if (!fields.field("type", type) || type != "ob" || !fields.field("align", alignment)
            || !fields.field("amount", in_out_item.amount)) {
            return false;
        }

        for (int index = 0; index < 3; ++index) {
            if (alignment == alignments[index] && fits_short(in_out_item.amount)) {
                in_out_item.alignment = index;
                in_out_item.type = 1;
                return true;
            }
        }

        return false;
    }

    // Flags are saved as signed 32-bit integers, so bit 31 is written as a negative value.
    [[nodiscard]] bool mask(
        Fields fields, std::string_view key, bit_flags::BitFlags& in_out_bits)
    {
        std::int64_t value = in_out_bits;
        if (value > INT32_MAX) {
            value -= 4294967296LL;
        }

        if (!fields.field(key, value)) {
            return false;
        }

        in_out_bits = static_cast<std::uint32_t>(value);
        return true;
    }

    [[nodiscard]] bool object_affect(Fields fields, ObjectRecord::Affect& in_out_effect)
    {
        return fields.field("location", in_out_effect.location) && in_out_effect.location >= 0
            && in_out_effect.location <= 255 && fields.field("modifier", in_out_effect.modifier);
    }

    [[nodiscard]] bool object(Fields fields, ObjectRecord& in_out_item)
    {
        std::vector<std::int32_t> values(in_out_item.values.begin(), in_out_item.values.end());
        if (!fields.sequence("values", values) || values.size() != in_out_item.values.size()) {
            return false;
        }

        std::copy(values.begin(), values.end(), in_out_item.values.begin());
        return fields.field("item_number", in_out_item.prototype)
            && fields.field("weight", in_out_item.weight)
            && fields.field("timer", in_out_item.timer)
            && fields.field("wear_pos", in_out_item.wear_position)
            && fields.field("loaded_by", in_out_item.loaded_by)
            && fields.field("version", in_out_item.version, Presence::Optional)
            && mask(fields, "extra_flags", in_out_item.extra_flags)
            && mask(fields, "bitvector", in_out_item.bitvector)
            && fields.array("enchants", in_out_item.enchants, enchant, Presence::Optional)
            && in_out_item.enchants.size() <= 4
            && fields.array("affects", in_out_item.affects, object_affect)
            && in_out_item.affects.size() == 2;
    }

    // Only carried equipment and follower gear pass through the old binary
    // layout. Vaults persist the original signed 32-bit object values in JSON.
    [[nodiscard]] bool inventory_object(Fields fields, ObjectRecord& in_out_item)
    {
        return object(fields, in_out_item) && in_out_item.prototype.value() != END_RECORD
            && fits_short(in_out_item.wear_position)
            && std::all_of(in_out_item.values.begin(), in_out_item.values.end(), fits_short);
    }

    [[nodiscard]] bool follower(Fields fields, InventoryBundleRecord::Follower& in_out_companion)
    {
        return fields.field("fol_vnum", in_out_companion.prototype)
            && in_out_companion.prototype.value() != END_RECORD
            && fields.field("mount_vnum", in_out_companion.mount)
            && fields.field("wimpy", in_out_companion.wimpy)
            && fields.field("exp", in_out_companion.experience)
            && fields.field("flag_config", in_out_companion.flag_config)
            && fields.field("spare1", in_out_companion.spare1)
            && fields.field("spare2", in_out_companion.spare2)
            && fields.array("objects", in_out_companion.objects, inventory_object);
    }

    // Maps one alias. Reading truncates the keyword to 19 bytes; writing a longer one fails.
    [[nodiscard]] bool alias(Fields fields, InventoryBundleRecord::Alias& in_out_entry)
    {
        if (!fields.field("keyword", in_out_entry.keyword)
            || !fields.field("command", in_out_entry.command)) {
            return false;
        }

        if (!fields.writing && in_out_entry.keyword.size() > 19) {
            in_out_entry.keyword.resize(19);
        }

        return !in_out_entry.keyword.empty() && in_out_entry.keyword.size() <= 19
            && !in_out_entry.command.empty() && in_out_entry.command.size() < INT32_MAX;
    }

    // Maps one deposit: an item at depth 0, then its contents, each at most one level deeper than
    // the object before it.
    [[nodiscard]] bool slot(Fields fields, BankVaultRecord::Slot& in_out_entry)
    {
        if (!fields.field("deposited", in_out_entry.deposited) || in_out_entry.deposited < 0
            || !fields.array("objects", in_out_entry.objects, object)
            || in_out_entry.objects.empty() || in_out_entry.objects.front().wear_position != 0) {
            return false;
        }

        for (std::size_t index = 1; index < in_out_entry.objects.size(); ++index) {
            const auto depth = in_out_entry.objects[index].wear_position;
            if (depth < 1 || depth - 1 > in_out_entry.objects[index - 1].wear_position) {
                return false;
            }
        }

        return true;
    }

    // Maps one event. Reading truncates victim_name to 29 bytes.
    [[nodiscard]] bool exploit(Fields fields, ExploitEntry& in_out_entry)
    {
        if (!fields.field("type", in_out_entry.type, Presence::Optional)
            || !fields.field("chtime", in_out_entry.time_text, Presence::Optional)
            || !fields.field("victim_name", in_out_entry.victim_name, Presence::Optional)
            || !fields.field("victim_level", in_out_entry.victim_level, Presence::Optional)
            || !fields.field("killer_level", in_out_entry.killer_level, Presence::Optional)
            || !fields.field("int_param", in_out_entry.detail, Presence::Optional)
            || !fields.field("victim_id", in_out_entry.victim, Presence::Optional)) {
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
        for (std::size_t index = 0; index < in_out_record.spare.size(); ++index) {
            const std::string key = "spare" + std::to_string(index);
            if (!rent.field(key, in_out_record.spare[index], Presence::Optional)) {
                return false;
            }
        }

        return rent.field("time", in_out_record.saved_at, Presence::Optional)
            && rent.field("rentcode", in_out_record.rent_code, Presence::Optional)
            && rent.field(
                "net_cost_per_hour", in_out_record.net_cost_per_hour, Presence::Optional)
            && rent.field("gold", in_out_record.gold, Presence::Optional)
            && rent.field("nitems", in_out_record.item_count, Presence::Optional);
    };
    return fields.field("version", in_out_record.schema_version, Presence::Optional)
        && (in_out_record.schema_version == 1 || in_out_record.schema_version == 2)
        && fields.member("rent", rent_fields)
        && fields.array("objects", in_out_record.objects, inventory_object)
        && fields.sequence("board_points", in_out_record.board_points)
        && in_out_record.board_points.size() == 22
        && std::all_of(
            in_out_record.board_points.begin(), in_out_record.board_points.end(), fits_short)
        && std::all_of(
            in_out_record.spare.begin(), in_out_record.spare.begin() + 3, fits_short)
        && fields.array("aliases", in_out_record.aliases, alias)
        && fields.array("followers", in_out_record.followers, follower);
}

bool schema(Fields fields, BankVaultRecord& in_out_record)
{
    return fields.field("version", in_out_record.schema_version)
        && in_out_record.schema_version == 1 && fields.field("coins", in_out_record.coins)
        && in_out_record.coins >= 0 && fields.array("slots", in_out_record.slots, slot);
}

bool schema(Fields fields, ExploitHistory& in_out_record)
{
    return fields.field("version", in_out_record.schema_version, Presence::Optional)
        && in_out_record.schema_version == 1
        && fields.array("records", in_out_record.entries, exploit, Presence::Optional);
}
} // namespace rots::persistence_codec::detail
