#ifndef ROTS_PERSISTENCE_CODEC_ENCODE_PATH_H
#define ROTS_PERSISTENCE_CODEC_ENCODE_PATH_H

// Lets tests see how a character or inventory save chose its text.

#include "rots/persistence_codec/player_codec.h"
#include <string>

namespace rots::persistence_codec::detail {

// How an encode chose the text it returned. Canonical text is the record's schema() rendering and
// a newline.
enum class EncodePath {
    FRESH, // Canonical text of a record with no source_json.
    UNCHANGED, // source_json, which equals the canonical text.
    INTEGER_EDIT, // Canonical text; only CANONICAL_INT_EDIT_KEYS integers differ from source_json.
    CANONICAL_REWRITE, // Canonical text, replacing a source_json that was canonical itself.
    EDITED // source_json with the record's differences applied; unknown fields survive.
};

// Encodes record as encode_character() does. out_path means nothing when the result is a failure.
[[nodiscard]] Result<std::string> encode_character_with_path(
    const persistence_dto::CharacterRecord& record, EncodePath& out_path);
// Encodes record as encode_inventory() does. out_path means nothing when the result is a failure.
[[nodiscard]] Result<std::string> encode_inventory_with_path(
    const persistence_dto::InventoryBundleRecord& record, EncodePath& out_path);

} // namespace rots::persistence_codec::detail

#endif
