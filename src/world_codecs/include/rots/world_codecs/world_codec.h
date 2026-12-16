#pragma once

#include "rots/outcome/outcome.h"
#include "rots/persistence_dto/world_document.h"
#include <string_view>

namespace rots::world_codecs {

// The first rejected field, measured in bytes from the start of the document.
struct Problem {
    std::size_t offset = 0; // Safe location for diagnostics without copying any input.
    std::string_view reason; // Static diagnostic category.
};

// A complete transformation or the first problem encountered.
template <class Value>
using Result = outcome::Outcome<Value, Problem>;

// Decode authored values, retaining original bytes and record boundaries.
[[nodiscard]] Result<persistence_dto::WorldDocument> parse(persistence_dto::WorldFormat format, std::string_view bytes);

// Replace changed fields in an existing document. For tilde-terminated text,
// accept LF or the server's LF-CR spelling. A CR before LF remains part of
// the authored text. Re-reading adds a CR after each retained LF and one
// more CR for each following empty line.
// Reject structural edits, stale offsets and changes that fail verification.
[[nodiscard]] Result<std::string> serialize(const persistence_dto::WorldDocument& document);

} // namespace rots::world_codecs
