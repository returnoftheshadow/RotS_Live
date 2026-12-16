#include "rots/persistence_codec/legacy_migration_adapter.h"
#include <algorithm>

namespace rots::persistence_codec {
using namespace persistence_dto;
namespace {
    // Each read takes place inside a complete fixed-size record. Decode two's complement
    // arithmetically so neither host alignment nor signed narrowing decides a field value.
    std::int32_t integer(std::string_view record, std::size_t offset, unsigned width = 4)
    {
        std::int64_t result = 0;
        for (unsigned index = 0; index < width; ++index) {
            result |= static_cast<std::int64_t>(static_cast<unsigned char>(record[offset + index])) << (index * 8);
        }
        const auto modulus = std::int64_t { 1 } << (8 * width);
        return static_cast<std::int32_t>(result >= modulus / 2 ? result - modulus : result);
    }

    std::string fixed(std::string_view bytes)
    {
        return std::string(bytes.substr(0, std::min(bytes.size() - 1, bytes.find('\0'))));
    }

    constexpr int END_RECORD = -17;
    bool objects(std::string_view& bytes, std::vector<ObjectRecord>& output)
    {
        while (bytes.size() >= 56) {
            const auto record = bytes.substr(0, 56);
            bytes.remove_prefix(56);
            const auto marker = integer(record, 0, 2);
            ObjectRecord item;
            if (marker == -254 || marker == -253) {
                const std::size_t count = marker == -254 ? 4 : 20;
                if (bytes.size() < count) {
                    return false;
                }
                item.version = integer(bytes, 0);
                for (std::size_t offset = 4; offset < count; offset += 4) {
                    const auto type = static_cast<unsigned char>(bytes[offset]);
                    const auto alignment = static_cast<unsigned char>(bytes[offset + 1]);
                    if (type == 1 && alignment <= 2) {
                        item.enchants.push_back({ type, alignment, integer(bytes, offset + 2, 2) });
                    }
                }
                bytes.remove_prefix(count);
            }
            const auto prototype = (marker == -255 || marker == -254 || marker == -253) ? integer(record, 52) : marker;
            if (prototype == END_RECORD) {
                return true;
            }
            item.prototype = domain_ids::ObjVnum { prototype };
            for (std::size_t index = 0; index < item.values.size(); ++index) {
                item.values[index] = integer(record, 2 + index * 2, 2);
            }
            item.extra_flags = static_cast<std::uint32_t>(integer(record, 12));
            item.weight = integer(record, 16);
            item.timer = integer(record, 20);
            item.bitvector = static_cast<std::uint32_t>(integer(record, 24));
            for (std::size_t index = 0; index < 2; ++index) {
                item.affects[index] = { static_cast<unsigned char>(record[28 + index * 8]), integer(record, 32 + index * 8) };
            }
            item.wear_position = integer(record, 44, 2);
            item.loaded_by = legacy_reference(integer(record, 48));
            output.push_back(std::move(item));
        }
        return false;
    }

    bool aliases(std::string_view& bytes, InventoryBundleRecord& record)
    {
        while (bytes.size() >= 20) {
            const auto keyword = fixed(bytes.substr(0, 20));
            bytes.remove_prefix(20);
            if (keyword.empty()) {
                return true;
            }
            if (bytes.size() < 4) {
                return false;
            }
            const auto length = integer(bytes, 0);
            bytes.remove_prefix(4);
            if (length <= 0 || length == INT32_MAX || static_cast<std::size_t>(length) > bytes.size()) {
                return false;
            }
            const auto command = bytes.substr(0, length);
            if (command.find('\0') != command.npos) {
                return false;
            }
            record.aliases.push_back({ keyword, std::string(command) });
            bytes.remove_prefix(length);
        }
        return false;
    }

    bool followers(std::string_view bytes, InventoryBundleRecord& record)
    {
        while (bytes.size() >= 28) {
            const auto prototype = integer(bytes, 0);
            if (prototype == END_RECORD) {
                return bytes.size() == 28;
            }
            auto& follower = record.followers.emplace_back();
            follower.prototype = domain_ids::MobVnum { prototype };
            follower.mount = domain_ids::MobVnum { integer(bytes, 4) };
            follower.wimpy = integer(bytes, 8);
            follower.experience = integer(bytes, 12);
            follower.flag_config = integer(bytes, 16);
            follower.spare1 = integer(bytes, 20);
            follower.spare2 = integer(bytes, 24);
            bytes.remove_prefix(28);
            if (!objects(bytes, follower.objects)) {
                return false;
            }
        }
        return false;
    }
} // namespace

Result<InventoryBundleRecord> LegacyMigrationAdapter::inventory(std::string_view bytes)
{
    using Response = Result<InventoryBundleRecord>;
    if (bytes.size() < 48) {
        return Response::failure(CodecError::Malformed);
    }
    InventoryBundleRecord record;
    // First login infers enchantments only on converted schema 1 saves.
    record.schema_version = 1;
    record.saved_at = integer(bytes, 0);
    record.rent_code = integer(bytes, 4);
    record.net_cost_per_hour = integer(bytes, 8);
    record.gold = integer(bytes, 12);
    record.item_count = integer(bytes, 16);
    for (std::size_t index = 0; index < record.spare.size(); ++index) {
        record.spare[index] = index < 3 ? integer(bytes, 20 + 2 * index, 2) : integer(bytes, 28 + 4 * (index - 3));
    }
    bytes.remove_prefix(48);
    if (!objects(bytes, record.objects) || bytes.size() < record.board_points.size() * 2) {
        return Response::failure(CodecError::Malformed);
    }
    for (auto& point : record.board_points) {
        point = integer(bytes, 0, 2);
        bytes.remove_prefix(2);
    }
    if (!aliases(bytes, record) || (!bytes.empty() && !followers(bytes, record))) {
        return Response::failure(CodecError::Malformed);
    }
    return Response::success(std::move(record));
}

Result<ExploitHistory> LegacyMigrationAdapter::exploits(std::string_view bytes)
{
    if (bytes.size() % 80) {
        return Result<ExploitHistory>::failure(CodecError::Malformed);
    }
    ExploitHistory history;
    while (!bytes.empty()) {
        auto& entry = history.entries.emplace_back();
        entry.type = integer(bytes, 0);
        entry.time_text = fixed(bytes.substr(4, 30));
        entry.victim = legacy_reference(integer(bytes, 34, 2));
        entry.victim_name = fixed(bytes.substr(36, 30));
        entry.victim_level = integer(bytes, 68);
        entry.killer_level = integer(bytes, 72);
        entry.detail = integer(bytes, 76);
        bytes.remove_prefix(80);
    }
    return Result<ExploitHistory>::success(std::move(history));
}
} // namespace rots::persistence_codec
