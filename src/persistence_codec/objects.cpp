#include "schema.h"
#include <algorithm>
#include <limits>

namespace rots::persistence_codec::detail {
using namespace persistence_dto;
namespace {
    // The current binary loader treats this ID as the end of a section.
    constexpr std::int32_t END_RECORD = -17;

    bool fits_short(std::int32_t number)
    {
        return number >= INT16_MIN && number <= INT16_MAX;
    }

    bool enchant(Fields fields, ObjectRecord::Enchantment& item)
    {
        constexpr const char* alignments[] = { "neutral", "good", "evil" };
        if (fields.writing && (!fits_short(item.amount) || item.type != 1 || item.alignment < 0 || item.alignment > 2)) {
            return false;
        }
        std::string type = "ob";
        std::string alignment = alignments[item.alignment];
        if (!fields.field("type", type) || type != "ob" || !fields.field("align", alignment) || !fields.field("amount", item.amount)) {
            return false;
        }
        for (int index = 0; index < 3; ++index) {
            if (alignment == alignments[index] && fits_short(item.amount)) {
                item.alignment = index;
                item.type = 1;
                return true;
            }
        }
        return false;
    }

    // Legacy flags were signed 32-bit integers. Preserve bit 31 on every host.
    bool mask(Fields fields, const char* key, bit_flags::BitFlags& bits)
    {
        std::int64_t value = bits;
        if (value > INT32_MAX) {
            value -= 4294967296LL;
        }
        if (!fields.field(key, value)) {
            return false;
        }
        bits = static_cast<std::uint32_t>(value);
        return true;
    }

    bool object(Fields fields, ObjectRecord& item)
    {
        std::vector<std::int32_t> values(item.values.begin(), item.values.end());
        if (!fields.sequence("values", values) || values.size() != item.values.size()) {
            return false;
        }
        std::copy(values.begin(), values.end(), item.values.begin());
        return fields.field("item_number", item.prototype)
            && fields.field("weight", item.weight)
            && fields.field("timer", item.timer)
            && fields.field("wear_pos", item.wear_position)
            && fields.field("loaded_by", item.loaded_by)
            && fields.field("version", item.version, true)
            && mask(fields, "extra_flags", item.extra_flags) && mask(fields, "bitvector", item.bitvector)
            && fields.array("enchants", item.enchants, enchant, true) && item.enchants.size() <= 4
            && fields.array("affects", item.affects, [](Fields entry, ObjectRecord::Affect& effect) {
                   return entry.field("location", effect.location) && effect.location >= 0 && effect.location <= 255
                       && entry.field("modifier", effect.modifier);
               })
            && item.affects.size() == 2;
    }

    // Only carried equipment and follower gear pass through the old binary
    // layout. Vaults persist the original signed 32-bit object values in JSON.
    bool inventory_object(Fields fields, ObjectRecord& item)
    {
        return object(fields, item) && item.prototype.value() != END_RECORD && fits_short(item.wear_position)
            && std::all_of(item.values.begin(), item.values.end(), fits_short);
    }

    bool follower(Fields fields, InventoryBundleRecord::Follower& companion)
    {
        return fields.field("fol_vnum", companion.prototype) && companion.prototype.value() != END_RECORD
            && fields.field("mount_vnum", companion.mount)
            && fields.field("wimpy", companion.wimpy)
            && fields.field("exp", companion.experience)
            && fields.field("flag_config", companion.flag_config)
            && fields.field("spare1", companion.spare1)
            && fields.field("spare2", companion.spare2)
            && fields.array("objects", companion.objects, inventory_object);
    }

    bool alias(Fields fields, InventoryBundleRecord::Alias& entry)
    {
        if (!fields.field("keyword", entry.keyword) || !fields.field("command", entry.command)) {
            return false;
        }
        if (!fields.writing && entry.keyword.size() > 19) {
            entry.keyword.resize(19);
        }
        return !entry.keyword.empty() && entry.keyword.size() <= 19 && !entry.command.empty() && entry.command.size() < INT32_MAX;
    }

    bool slot(Fields fields, BankVaultRecord::Slot& entry)
    {
        if (!fields.field("deposited", entry.deposited) || entry.deposited < 0 || !fields.array("objects", entry.objects, object) || entry.objects.empty() || entry.objects.front().wear_position != 0) {
            return false;
        }
        for (std::size_t index = 1; index < entry.objects.size(); ++index) {
            const auto depth = entry.objects[index].wear_position;
            if (depth < 1 || depth - 1 > entry.objects[index - 1].wear_position) {
                return false;
            }
        }
        return true;
    }

    bool exploit(Fields fields, ExploitEntry& entry)
    {
        if (!(fields.field("type", entry.type, true)
                && fields.field("chtime", entry.time_text, true)
                && fields.field("victim_name", entry.victim_name, true)
                && fields.field("victim_level", entry.victim_level, true)
                && fields.field("killer_level", entry.killer_level, true)
                && fields.field("int_param", entry.detail, true) && fields.field("victim_id", entry.victim, true))) {
            return false;
        }
        if (!fields.writing && entry.victim_name.size() > 29) {
            entry.victim_name.resize(29);
        }
        return entry.time_text.size() <= 29 && entry.victim_name.size() <= 29;
    }
} // namespace

bool schema(Fields fields, InventoryBundleRecord& record)
{
    const auto rent_fields = [&](Fields rent) {
        for (std::size_t index = 0; index < record.spare.size(); ++index) {
            if (!rent.field("spare" + std::to_string(index), record.spare[index], true)) {
                return false;
            }
        }
        return rent.field("time", record.saved_at, true)
            && rent.field("rentcode", record.rent_code, true)
            && rent.field("net_cost_per_hour", record.net_cost_per_hour, true)
            && rent.field("gold", record.gold, true)
            && rent.field("nitems", record.item_count, true);
    };
    return fields.field("version", record.schema_version, true)
        && (record.schema_version == 1 || record.schema_version == 2)
        && fields.member("rent", rent_fields)
        && fields.array("objects", record.objects, inventory_object)
        && fields.sequence("board_points", record.board_points)
        && record.board_points.size() == 22
        && std::all_of(record.board_points.begin(), record.board_points.end(), fits_short)
        && std::all_of(record.spare.begin(), record.spare.begin() + 3, fits_short)
        && fields.array("aliases", record.aliases, alias)
        && fields.array("followers", record.followers, follower);
}

bool schema(Fields fields, BankVaultRecord& record)
{
    return fields.field("version", record.schema_version) && record.schema_version == 1
        && fields.field("coins", record.coins) && record.coins >= 0
        && fields.array("slots", record.slots, slot);
}

bool schema(Fields fields, ExploitHistory& record)
{
    return fields.field("version", record.schema_version, true) && record.schema_version == 1
        && fields.array("records", record.entries, exploit, true);
}
} // namespace rots::persistence_codec::detail
