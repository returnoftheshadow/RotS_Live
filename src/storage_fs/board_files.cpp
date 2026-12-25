#include "rots/storage_fs/board_files.h"
#include "operational_files.h"
#include "rots/staff_codecs/board_codec.h"
#include <string>
#include <string_view>

namespace rots::storage_fs {
namespace {
    // Build the relative path under boards/ for a board's projection, or empty if unknown.
    std::filesystem::path projection_key(std::int32_t vnum, std::string_view suffix)
    {
        const staff_codecs::BoardDefinition* board = staff_codecs::find_board(vnum);
        if (!board) {
            return { };
        }
        std::string name(board->short_name);
        name.append(suffix);
        return std::filesystem::path("boards") / name;
    }
} // namespace

std::filesystem::path board_json_key(std::int32_t vnum)
{
    if (!staff_codecs::find_board(vnum)) {
        return { };
    }
    const std::string name = std::to_string(vnum) + ".json";
    return std::filesystem::path("boards") / name;
}

std::filesystem::path board_index_key(std::int32_t vnum)
{
    return projection_key(vnum, ".index");
}

std::filesystem::path board_html_key(std::int32_t vnum)
{
    return projection_key(vnum, ".html");
}

BoardFiles::BoardFiles(AtomicFileStore& store, std::size_t max_bytes, WriteOptions options)
    : files(store)
    , limit(max_bytes)
    , policy(options)
{
}

storage_ports::StoreResult<BoardFiles::Records> BoardFiles::load_board(std::int32_t board) const
{
    const staff_codecs::BoardDefinition* definition = staff_codecs::find_board(board);
    if (!definition) {
        return storage_ports::StoreResult<Records>::failure(storage_ports::StoreError::INVALID_ARGUMENT);
    }

    const std::filesystem::path key = board_json_key(board);
    const auto decode = [definition](std::string_view bytes) -> staff_codecs::Result<Records> {
        return staff_codecs::decode_board(bytes, definition->capacity);
    };
    return detail::load_records<Records>(files, key, limit, decode);
}

storage_ports::StoreStatus BoardFiles::save_board(storage_ports::TransactionGuard& batch,
    std::int32_t board, const Records& records)
try {
    const staff_codecs::BoardDefinition* definition = staff_codecs::find_board(board);
    if (!definition) {
        return detail::invalid_save(batch);
    }

    const staff_codecs::Result<staff_codecs::BoardExports> projections = staff_codecs::render_board(*definition, records, limit);
    if (!projections) {
        return detail::invalid_save(batch);
    }

    const std::filesystem::path key = board_json_key(board);
    const auto encode = [definition](const Records& data, std::size_t max_bytes) -> staff_codecs::Result<std::string> {
        return staff_codecs::encode_board(data, max_bytes, definition->capacity);
    };
    const storage_ports::StoreStatus staged = detail::stage_records(files, batch, key, records, limit, policy, encode);
    if (!staged) {
        return staged;
    }

    const std::filesystem::path index_key = board_index_key(board);
    const staff_codecs::BoardExports& exports = *projections.value();
    const storage_ports::StoreStatus indexed = files.stage(batch, index_key, exports.index, policy);
    if (!indexed) {
        return indexed;
    }

    const std::filesystem::path html_key = board_html_key(board);
    return files.stage(batch, html_key, exports.html, policy);
} catch (...) {
    // Abort the batch if an exception escapes after earlier targets were staged.
    batch.abort();
    throw;
}
} // namespace rots::storage_fs
