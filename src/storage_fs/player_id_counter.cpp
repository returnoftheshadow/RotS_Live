#include "rots/storage_fs/player_id_counter.h"
#include "player_id_text.h"
#include "rots/text_formatting/ascii.h"
#include <algorithm>
#include <charconv>
#include <optional>
#include <string>
#include <system_error>

namespace rots::storage_fs {
using namespace storage_ports;
using domain_ids::PersistentId;
namespace {
    // Replace the record, or create it for its owner only.
    StoreStatus write_record(AtomicFileStore& files, PersistentId player_id)
    {
        constexpr WriteOptions RECORD_WRITE { FileAccess::PRESERVE, true, false };
        const std::string text = detail::player_id_to_text(player_id);
        const StoreStatus written = files.replace(PlayerIdCounter::RECORD_PATH, text, RECORD_WRITE);
        // A replacement of one file conflicts only with what an unfinished write left behind.
        if (!written && *written.error() == StoreError::CONFLICT) {
            return StoreStatus::failure(StoreError::RECOVERY_REQUIRED);
        }
        return written;
    }
} // namespace

std::string detail::player_id_to_text(PersistentId player_id)
{
    return std::to_string(player_id.value()) + "\n";
}

std::optional<PersistentId> detail::player_id_from_text(std::string_view text)
{
    const std::string_view digits = ascii::trim(text);
    const char* const end = digits.data() + digits.size();
    std::uint64_t number = 0;
    const std::from_chars_result parsed = std::from_chars(digits.data(), end, number);
    if (parsed.ec != std::errc() || parsed.ptr != end) {
        return std::nullopt;
    }

    if (number < LOWEST_RECORDED_ID || number > HIGHEST_PLAYER_ID) {
        return std::nullopt;
    }
    return PersistentId { number };
}

StoreResult<PersistentId> PlayerIdCounter::highest() const
{
    using Response = StoreResult<PersistentId>;
    const StoreResult<std::string> text = files.read(RECORD_PATH);
    if (!text) {
        return Response::failure(*text.error());
    }

    const std::optional<PersistentId> player_id = detail::player_id_from_text(*text.value());
    if (!player_id) {
        return Response::failure(StoreError::CORRUPT_DATA);
    }
    return Response::success(*player_id);
}

StoreResult<PersistentId> PlayerIdCounter::allocate()
{
    using Response = StoreResult<PersistentId>;
    const StoreResult<PersistentId> recorded = highest();
    if (!recorded) {
        return recorded;
    }

    const std::uint64_t highest_id = recorded.value()->value();
    if (highest_id == HIGHEST_PLAYER_ID) {
        return Response::failure(StoreError::CONFLICT);
    }

    const PersistentId next_id { highest_id + 1 };
    const StoreStatus written = write_record(files, next_id);
    if (!written) {
        return Response::failure(*written.error());
    }
    return Response::success(next_id);
}

StoreStatus PlayerIdCounter::raise_to(PersistentId player_id)
{
    if (player_id.value() > HIGHEST_PLAYER_ID) {
        return StoreStatus::failure(StoreError::CONFLICT);
    }

    const std::uint64_t lowest_allowed = std::max(player_id.value(), detail::LOWEST_RECORDED_ID);
    const StoreResult<PersistentId> recorded = highest();
    if (recorded && recorded.value()->value() >= lowest_allowed) {
        return StoreStatus::success({ });
    }

    const bool damaged = !recorded && *recorded.error() == StoreError::CORRUPT_DATA;
    const bool missing = !recorded && *recorded.error() == StoreError::NOT_FOUND;
    if (!recorded && !damaged && !missing) {
        return StoreStatus::failure(*recorded.error());
    }

    const StoreStatus written = write_record(files, PersistentId { lowest_allowed });
    if (damaged && published(written)) {
        files.logger().log(diagnostic_log::Severity::WARNING,
            "storage replaced a damaged record of the highest player ID");
    }
    return written;
}

} // namespace rots::storage_fs
