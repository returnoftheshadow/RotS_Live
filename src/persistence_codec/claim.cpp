#include "schema.h"
#include <string>
#include <string_view>

namespace rots::persistence_codec::detail {
using persistence_dto::ClaimRecord;
namespace {
    constexpr std::string_view LEGACY_PASSWORD = "legacy_password";
    constexpr std::string_view STAFF_ONLY = "staff_only";
    constexpr std::string_view VERIFIER_PREFIX = "$6$"; // SHA-512-crypt.

    // Sets out_method from its name in the document. Returns false for an unknown name.
    [[nodiscard]] bool read_method(std::string_view name, ClaimRecord::Method& out_method)
    {
        if (name == LEGACY_PASSWORD) {
            out_method = ClaimRecord::Method::LEGACY_PASSWORD;
            return true;
        }

        out_method = ClaimRecord::Method::STAFF_ONLY;
        return name == STAFF_ONLY;
    }
} // namespace

bool schema(Fields fields, ClaimRecord& in_out_record)
{
    std::string method;
    if (fields.writing) {
        method = STAFF_ONLY;
        if (in_out_record.method == ClaimRecord::Method::LEGACY_PASSWORD) {
            method = LEGACY_PASSWORD;
        }
    }

    if (!fields.field("version", in_out_record.schema_version)) {
        return false;
    }

    if (!fields.field("persistent_id", in_out_record.persistent_id)) {
        return false;
    }

    if (!fields.field("method", method)) {
        return false;
    }

    if (!fields.field("password_hash", in_out_record.password_hash)) {
        return false;
    }

    if (!read_method(method, in_out_record.method)) {
        return false;
    }

    // A claim without a verifier must never look claimable by typing, or the reverse.
    const bool by_password = in_out_record.method == ClaimRecord::Method::LEGACY_PASSWORD;
    const bool verifier = in_out_record.password_hash.find(VERIFIER_PREFIX) == 0;
    return in_out_record.schema_version == 1 && in_out_record.persistent_id.value() != 0
        && by_password == verifier && by_password != in_out_record.password_hash.empty();
}
} // namespace rots::persistence_codec::detail
