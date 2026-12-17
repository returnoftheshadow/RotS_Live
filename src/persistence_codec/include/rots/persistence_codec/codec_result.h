#ifndef ROTS_PERSISTENCE_CODEC_CODEC_RESULT_H
#define ROTS_PERSISTENCE_CODEC_CODEC_RESULT_H

#include "rots/outcome/outcome.h"

namespace rots::persistence_codec {

// Why a document or legacy save was refused.
enum class CodecError {
    MALFORMED, // Invalid syntax or truncated record.
    INVALID_RECORD // Unsupported schema, field value or shape.
};

// The complete value, or why it was refused.
template <class Value>
using Result = outcome::Outcome<Value, CodecError>;

} // namespace rots::persistence_codec

#endif
