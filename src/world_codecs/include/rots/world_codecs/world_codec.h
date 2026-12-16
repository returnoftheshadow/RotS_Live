#ifndef ROTS_WORLD_CODECS_WORLD_CODEC_H
#define ROTS_WORLD_CODECS_WORLD_CODEC_H

#include "rots/outcome/outcome.h"
#include "rots/persistence_dto/world_document.h"
#include <string_view>

namespace rots::world_codecs {

// Why a file was refused, and where reading stopped.
struct Problem {
    // Byte offset into the input. From serialize: into the document's original bytes, or into
    // the edited bytes when the edit could not be read back.
    std::size_t offset = 0;
    // A fixed message that never quotes the input, so it is safe to log.
    std::string_view reason;
};

// A complete transformation or the first problem encountered.
template <class Value>
using Result = outcome::Outcome<Value, Problem>;

// Reads one complete world file. Returns its records with the original bytes and each record's
// position, or the first problem when bytes holds a zero byte or is not a complete file of
// format.
[[nodiscard]] Result<persistence_dto::WorldDocument> parse(
    persistence_dto::WorldFormat format, std::string_view bytes);

// Returns the document's original bytes with only the changed fields replaced. Edited text may
// use LF or the server's LF-CR line breaks; parsing the result yields LF-CR. Fails when records
// or their sections were added or removed, a source position is stale, or the edited file would
// not read back as given.
[[nodiscard]] Result<std::string> serialize(const persistence_dto::WorldDocument& document);

} // namespace rots::world_codecs

#endif
