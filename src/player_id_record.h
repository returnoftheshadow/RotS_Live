#ifndef PLAYER_ID_RECORD_H
#define PLAYER_ID_RECORD_H

#include <filesystem>

// The highest player ID ever given out, kept in a file of its own. The player index cannot tell it:
// a deleted character, or one whose file cannot be read, takes its ID out of the index.
namespace player_id_record {

// Where the game keeps the record, relative to its lib directory.
inline constexpr char FILE_PATH[] = "misc/highest_player_id";

// Returns the recorded ID, or 0 when there is no record or it is damaged.
[[nodiscard]] long recall(const std::filesystem::path& record_path);

// Records player_id unless the record already holds it or a higher one. Returns false, leaving any
// earlier record as it was, when the record could not be written or player_id is so high that no
// ID could follow it.
[[nodiscard]] bool remember(const std::filesystem::path& record_path, long player_id);

} // namespace player_id_record

#endif /* PLAYER_ID_RECORD_H */
