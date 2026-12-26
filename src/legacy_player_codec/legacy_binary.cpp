#include "rots/legacy_player_codec/legacy_migration_adapter.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rots::legacy_player_codec {
using namespace persistence_dto;
namespace {
    // Byte sizes of the records in a .obj file.
    constexpr std::size_t RENT_HEADER_SIZE = 48;
    constexpr std::size_t OBJECT_SIZE = 56;
    constexpr std::size_t ALIAS_KEYWORD_SIZE = 20;
    constexpr std::size_t ALIAS_LENGTH_SIZE = 4;
    constexpr std::size_t FOLLOWER_SIZE = 28;
    // What follows a versioned object: its version. An enchanted one adds four 4-byte enchants.
    constexpr std::size_t VERSION_SIZE = 4;
    constexpr std::size_t ENCHANT_SIZE = 4;
    constexpr std::size_t ENCHANTED_SIZE = VERSION_SIZE + 4 * ENCHANT_SIZE;

    // Values of an object's leading short that are not item numbers. The item number is then the
    // 32-bit field at OBJECT_NUMBER_OFFSET.
    constexpr std::int32_t WIDE_NUMBER_MARKER = -255;
    constexpr std::int32_t VERSIONED_MARKER = -254; // Followed by VERSION_SIZE bytes.
    constexpr std::int32_t ENCHANTED_MARKER = -253; // Followed by ENCHANTED_SIZE bytes.
    constexpr std::size_t OBJECT_NUMBER_OFFSET = 52;

    // The item or mobile number that ends an object or follower section.
    constexpr std::int32_t END_RECORD = -17;

    // Byte size of one exploit record, and of each of its two text fields.
    constexpr std::size_t EXPLOIT_SIZE = 80;
    constexpr std::size_t EXPLOIT_TEXT_SIZE = 30;

    // Returns the width-byte little-endian two's complement integer at offset. record must hold
    // all of it. Decoded arithmetically, so host alignment and byte order do not matter.
    [[nodiscard]] std::int32_t integer(
        std::string_view record, std::size_t offset, unsigned width = 4)
    {
        std::int64_t result = 0;
        for (unsigned index = 0; index < width; ++index) {
            const auto byte = static_cast<unsigned char>(record[offset + index]);
            result |= static_cast<std::int64_t>(byte) << (index * 8);
        }

        const std::int64_t modulus = std::int64_t { 1 } << (8 * width);
        if (result >= modulus / 2) {
            result -= modulus;
        }

        return static_cast<std::int32_t>(result);
    }

    // Returns the text of a NUL-terminated field. The last byte is never text. bytes must not be
    // empty.
    [[nodiscard]] std::string fixed(std::string_view bytes)
    {
        const std::size_t terminator = bytes.find('\0');
        const std::size_t length = std::min(bytes.size() - 1, terminator);
        return std::string(bytes.substr(0, length));
    }

    // Appends records to out_objects up to the end marker and advances past it. Returns false when
    // the data ends first.
    [[nodiscard]] bool objects(
        std::string_view& in_out_bytes, std::vector<ObjectRecord>& out_objects)
    {
        while (in_out_bytes.size() >= OBJECT_SIZE) {
            const std::string_view record = in_out_bytes.substr(0, OBJECT_SIZE);
            in_out_bytes.remove_prefix(OBJECT_SIZE);
            const std::int32_t marker = integer(record, 0, 2);
            ObjectRecord item;
            if (marker == VERSIONED_MARKER || marker == ENCHANTED_MARKER) {
                std::size_t count = ENCHANTED_SIZE;
                if (marker == VERSIONED_MARKER) {
                    count = VERSION_SIZE;
                }

                if (in_out_bytes.size() < count) {
                    return false;
                }

                item.version = integer(in_out_bytes, 0);
                for (std::size_t offset = VERSION_SIZE; offset < count; offset += ENCHANT_SIZE) {
                    const auto type = static_cast<unsigned char>(in_out_bytes[offset]);
                    const auto alignment = static_cast<unsigned char>(in_out_bytes[offset + 1]);
                    if (type == 1 && alignment <= 2) {
                        const std::int32_t amount = integer(in_out_bytes, offset + 2, 2);
                        item.enchants.push_back({ type, alignment, amount });
                    }
                }

                in_out_bytes.remove_prefix(count);
            }

            std::int32_t prototype = marker;
            if (marker == WIDE_NUMBER_MARKER || marker == VERSIONED_MARKER
                || marker == ENCHANTED_MARKER) {
                prototype = integer(record, OBJECT_NUMBER_OFFSET);
            }

            if (prototype == END_RECORD) {
                return true;
            }

            item.prototype = domain_ids::ObjVnum { prototype };
            for (std::size_t index = 0; index < item.values.size(); ++index) {
                item.values[index] = integer(record, 2 + index * 2, 2);
            }

            const std::int32_t raw_extra = integer(record, 12);
            item.extra_flags = static_cast<std::uint32_t>(raw_extra);
            item.weight = integer(record, 16);
            item.timer = integer(record, 20);
            const std::int32_t raw_bitvector = integer(record, 24);
            item.bitvector = static_cast<std::uint32_t>(raw_bitvector);
            for (std::size_t index = 0; index < 2; ++index) {
                const auto location = static_cast<unsigned char>(record[28 + index * 8]);
                const std::int32_t modifier = integer(record, 32 + index * 8);
                item.affects[index] = { location, modifier };
            }

            item.wear_position = integer(record, 44, 2);
            const std::int32_t loader = integer(record, 48);
            item.loaded_by = legacy_reference(loader);
            out_objects.push_back(std::move(item));
        }

        return false;
    }

    // Appends aliases up to the empty keyword and advances past it. Returns false on a bad length,
    // an embedded NUL or data that ends first.
    [[nodiscard]] bool aliases(std::string_view& in_out_bytes, InventoryBundleRecord& out_record)
    {
        while (in_out_bytes.size() >= ALIAS_KEYWORD_SIZE) {
            const std::string_view keyword_field = in_out_bytes.substr(0, ALIAS_KEYWORD_SIZE);
            const std::string keyword = fixed(keyword_field);
            in_out_bytes.remove_prefix(ALIAS_KEYWORD_SIZE);
            if (keyword.empty()) {
                return true;
            }

            if (in_out_bytes.size() < ALIAS_LENGTH_SIZE) {
                return false;
            }

            const std::int32_t length = integer(in_out_bytes, 0);
            in_out_bytes.remove_prefix(ALIAS_LENGTH_SIZE);
            if (length <= 0 || length == INT32_MAX
                || static_cast<std::size_t>(length) > in_out_bytes.size()) {
                return false;
            }

            const std::string_view command = in_out_bytes.substr(0, length);
            if (command.find('\0') != command.npos) {
                return false;
            }

            out_record.aliases.push_back({ keyword, std::string(command) });
            in_out_bytes.remove_prefix(length);
        }

        return false;
    }

    // Appends followers and their gear. Returns false unless the end marker is the last record.
    [[nodiscard]] bool followers(std::string_view bytes, InventoryBundleRecord& out_record)
    {
        while (bytes.size() >= FOLLOWER_SIZE) {
            const std::int32_t prototype = integer(bytes, 0);
            if (prototype == END_RECORD) {
                return bytes.size() == FOLLOWER_SIZE;
            }

            InventoryBundleRecord::Follower& follower = out_record.followers.emplace_back();
            follower.prototype = domain_ids::MobVnum { prototype };
            const std::int32_t mount_id = integer(bytes, 4);
            follower.mount = domain_ids::MobVnum { mount_id };
            follower.wimpy = integer(bytes, 8);
            follower.experience = integer(bytes, 12);
            follower.flag_config = integer(bytes, 16);
            follower.spare1 = integer(bytes, 20);
            follower.spare2 = integer(bytes, 24);
            bytes.remove_prefix(FOLLOWER_SIZE);
            if (!objects(bytes, follower.objects)) {
                return false;
            }
        }

        return false;
    }

    // Reads the rent header and the character's own objects, and advances past them. Returns
    // false when either is incomplete.
    [[nodiscard]] bool read_belongings(
        std::string_view& in_out_bytes, InventoryBundleRecord& out_record)
    {
        if (in_out_bytes.size() < RENT_HEADER_SIZE) {
            return false;
        }

        // First login infers enchantments only on converted schema 1 saves.
        out_record.schema_version = 1;
        out_record.saved_at = integer(in_out_bytes, 0);
        out_record.rent_code = integer(in_out_bytes, 4);
        out_record.net_cost_per_hour = integer(in_out_bytes, 8);
        out_record.gold = integer(in_out_bytes, 12);
        out_record.item_count = integer(in_out_bytes, 16);
        // The first three spare fields are 16 bits wide; the rest are 32.
        for (std::size_t index = 0; index < 3; ++index) {
            out_record.spare[index] = integer(in_out_bytes, 20 + 2 * index, 2);
        }

        for (std::size_t index = 3; index < out_record.spare.size(); ++index) {
            out_record.spare[index] = integer(in_out_bytes, 28 + 4 * (index - 3));
        }

        in_out_bytes.remove_prefix(RENT_HEADER_SIZE);
        return objects(in_out_bytes, out_record.objects);
    }

    // Reads everything after the character's own objects. Returns false at the first damaged
    // section, names it in out_damaged and leaves nothing of it in out_record, because a reader
    // that lost its place cannot tell real data from noise. A save may end after its aliases.
    [[nodiscard]] bool read_extras(std::string_view bytes, InventoryBundleRecord& out_record,
        std::optional<InventorySection>& out_damaged)
    {
        if (bytes.size() < out_record.board_points.size() * 2) {
            out_damaged = InventorySection::BOARD_POINTS;
            return false;
        }

        for (std::int32_t& point : out_record.board_points) {
            point = integer(bytes, 0, 2);
            bytes.remove_prefix(2);
        }

        if (!aliases(bytes, out_record)) {
            out_record.aliases.clear();
            out_damaged = InventorySection::ALIASES;
            return false;
        }

        if (!bytes.empty()) {
            if (!followers(bytes, out_record)) {
                out_record.followers.clear();
                out_damaged = InventorySection::FOLLOWERS;
                return false;
            }
        }

        return true;
    }
} // namespace

Result<InventoryBundleRecord> LegacyMigrationAdapter::inventory(std::string_view bytes)
{
    InventoryBundleRecord record;
    std::optional<InventorySection> damaged;
    if (!read_belongings(bytes, record)) {
        return Result<InventoryBundleRecord>::failure(CodecError::MALFORMED);
    }

    if (!read_extras(bytes, record, damaged)) {
        return Result<InventoryBundleRecord>::failure(CodecError::MALFORMED);
    }

    return Result<InventoryBundleRecord>::success(std::move(record));
}

Result<RescuedInventory> LegacyMigrationAdapter::rescue_inventory(std::string_view bytes)
{
    using Response = Result<RescuedInventory>;
    RescuedInventory rescued;
    if (!read_belongings(bytes, rescued.record)) {
        return Response::failure(CodecError::MALFORMED);
    }

    std::optional<InventorySection> damaged;
    if (read_extras(bytes, rescued.record, damaged)) {
        return Response::failure(CodecError::INVALID_RECORD);
    }

    rescued.first_lost = *damaged;
    return Response::success(std::move(rescued));
}

Result<ExploitHistory> LegacyMigrationAdapter::exploits(std::string_view bytes)
{
    if (bytes.size() % EXPLOIT_SIZE != 0) {
        return Result<ExploitHistory>::failure(CodecError::MALFORMED);
    }

    ExploitHistory history;
    while (!bytes.empty()) {
        ExploitEntry& entry = history.entries.emplace_back();
        entry.type = integer(bytes, 0);
        const std::string_view time_field = bytes.substr(4, EXPLOIT_TEXT_SIZE);
        entry.time_text = fixed(time_field);
        const std::int32_t victim_id = integer(bytes, 34, 2);
        entry.victim = legacy_reference(victim_id);
        const std::string_view name_field = bytes.substr(36, EXPLOIT_TEXT_SIZE);
        entry.victim_name = fixed(name_field);
        entry.victim_level = integer(bytes, 68);
        entry.killer_level = integer(bytes, 72);
        entry.detail = integer(bytes, 76);
        bytes.remove_prefix(EXPLOIT_SIZE);
    }

    return Result<ExploitHistory>::success(std::move(history));
}
} // namespace rots::legacy_player_codec
