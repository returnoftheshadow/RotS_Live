#ifndef ROTS_STORAGE_FS_BOARD_FILES_H
#define ROTS_STORAGE_FS_BOARD_FILES_H

#include "rots/storage_fs/atomic_file_store.h"
#include "rots/storage_ports/board_store.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>

namespace rots::storage_fs {

// Relative JSON key for a catalogued board's saved record, or empty for an unknown vnum.
[[nodiscard]] std::filesystem::path board_json_key(std::int32_t vnum);
// Relative key for a catalogued board's index projection, or empty for an unknown vnum.
[[nodiscard]] std::filesystem::path board_index_key(std::int32_t vnum);
// Relative key for a catalogued board's HTML projection, or empty for an unknown vnum.
[[nodiscard]] std::filesystem::path board_html_key(std::int32_t vnum);

// Saves a portable board and both private projections in the same batch.
class BoardFiles final : public storage_ports::BoardStore {
public:
    // Borrow the exclusively owned store for this adapter's lifetime. Apply the byte
    // limit to each file separately, and the same publication policy to all three.
    BoardFiles(AtomicFileStore& store, std::size_t max_bytes, WriteOptions options);

    // Read the committed board by object number. An unknown number is INVALID_ARGUMENT.
    // Missing and corrupt records return NOT_FOUND and CORRUPT_DATA respectively.
    [[nodiscard]] storage_ports::StoreResult<Records> load_board(std::int32_t board) const override;

    // Stage the board record and both projections, including when entries are empty.
    // Failures abort the caller's batch before returning or propagating an exception.
    [[nodiscard]] storage_ports::StoreStatus save_board(storage_ports::TransactionGuard& batch,
        std::int32_t board, const Records& records) override;

private:
    AtomicFileStore& files; // Borrowed owner of the caller's batch.
    const std::size_t limit; // Upper bound for any one saved file.
    const WriteOptions policy; // Creation and replacement policy for each target.
};

} // namespace rots::storage_fs

#endif
