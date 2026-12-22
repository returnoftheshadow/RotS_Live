#include "player_id_record.h"

#include <cstdint>
#include <fstream>
#include <limits>
#include <string>
#include <system_error>

namespace player_id_record {
namespace {
    // Saved characters hold their ID in 32 bits. A record at this limit is damaged: no ID could
    // follow it.
    constexpr std::int32_t HIGHEST_POSSIBLE_ID = std::numeric_limits<std::int32_t>::max();
} // namespace

long recall(const std::filesystem::path& record_path)
{
    std::ifstream record(record_path);
    long player_id = 0;
    record >> player_id;
    const bool has_id = !record.fail();
    std::string rest;
    record >> rest;
    const bool in_range = player_id >= 0 && player_id < HIGHEST_POSSIBLE_ID;
    if (!has_id || !rest.empty() || !in_range) {
        return 0;
    }
    return player_id;
}

bool remember(const std::filesystem::path& record_path, long player_id)
{
    if (player_id >= HIGHEST_POSSIBLE_ID) {
        return false;
    }

    if (player_id <= recall(record_path)) {
        return true;
    }

    // Replace the record in one step, so a crash while writing leaves the old one.
    std::filesystem::path new_path = record_path;
    new_path += ".tmp";
    std::ofstream record(new_path, std::ios::trunc);
    record << player_id << '\n';
    record.close();
    bool replaced = false;
    if (record) {
        std::error_code rename_error;
        std::filesystem::rename(new_path, record_path, rename_error);
        replaced = !rename_error;
    }

    if (!replaced) {
        std::error_code ignored;
        std::filesystem::remove(new_path, ignored);
    }
    return replaced;
}

} // namespace player_id_record
