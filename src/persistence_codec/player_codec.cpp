#include "direct_json.h"
#include "schema.h"
#include <type_traits>
#include <utility>

namespace rots::persistence_codec {
namespace {
    using namespace detail;

    // Fills the record from the document. Returns false on an invalid field or an unread integer
    // above INT64_MAX.
    template <class Record>
    [[nodiscard]] bool read_schema(Value& in_out_document, Record& in_out_record)
    {
        if (!schema({ in_out_document, false }, in_out_record)) {
            return false;
        }

        return !has_unclaimed_unsigned(in_out_document);
    }

    // Attempts direct canonical encoding for CharacterRecord and InventoryBundleRecord:
    //   1. Empty source_json: byte-identical to render(schema(record)) + "\n".
    //   2. Byte-equal source_json: unchanged canonical document.
    //   3. Lockstep int diff: byte-identical to the DOM editor (only CANONICAL_INT_EDIT_KEYS
    //      signed-32-bit values changed).
    //   4. Canonical previous source: source_json round-trips identically through the direct
    //      decoder and encoder (no unknown fields or custom formatting to keep). Newly added keys
    //      are written in canonical order.
    // On true, sets out_path to the branch taken; on false, leaves out_path unchanged.
    template <class Record>
    [[nodiscard]] bool try_fast_encode(
        const Record& record, std::string& out_json, EncodePath& out_path)
    {
        if constexpr (std::is_same_v<Record, persistence_dto::CharacterRecord>
            || std::is_same_v<Record, persistence_dto::InventoryBundleRecord>) {
            if (!direct_encode(record, out_json)) {
                return false;
            }

            if (record.source_json.empty()) {
                out_path = EncodePath::DIRECT_EMPTY_SOURCE;
                return true;
            }

            if (record.source_json == out_json) {
                out_path = EncodePath::DIRECT_UNCHANGED;
                return true;
            }

            if (same_canonical_with_int_edits(record.source_json, out_json)) {
                out_path = EncodePath::DIRECT_INT_DIFF;
                return true;
            }

            Record previous;
            std::string previous_canonical;
            if (try_direct_decode(record.source_json, previous)) {
                if (direct_encode(previous, previous_canonical)) {
                    if (previous_canonical == record.source_json) {
                        out_path = EncodePath::DIRECT_CANONICAL_REWRITE;
                        return true;
                    }
                }
            }
        }

        return false;
    }

    // Decodes input into Record, using the direct decoder when eligible and falling back to DOM.
    template <class Record>
    [[nodiscard]] Result<Record> decode(std::string_view input)
    {
        // On true, try_direct_decode produces the exact same fields as parse_document() plus
        // read_schema(); only source_json is assigned here.
        if constexpr (std::is_same_v<Record, persistence_dto::CharacterRecord>
            || std::is_same_v<Record, persistence_dto::InventoryBundleRecord>) {
            Record direct_record;
            if (try_direct_decode(input, direct_record)) {
                direct_record.source_json.assign(input);
                return Result<Record>::success(std::move(direct_record));
            }
        }

        Value document;
        if (!parse_document(input, document)) {
            return Result<Record>::failure(CodecError::MALFORMED);
        }

        Record record;
        if (!read_schema(document, record)) {
            return Result<Record>::failure(CodecError::INVALID_RECORD);
        }

        record.source_json.assign(input);
        return Result<Record>::success(std::move(record));
    }

    // Encodes input_record, trying the direct paths first, and sets out_path to the branch used.
    // Fails with INVALID_RECORD when the record or its source_json violates the schema.
    template <class Record>
    [[nodiscard]] Result<std::string> encode_with_path(
        const Record& input_record, EncodePath& out_path)
    {
        std::string canonical_json;
        if (try_fast_encode(input_record, canonical_json, out_path)) {
            return Result<std::string>::success(std::move(canonical_json));
        }

        out_path = EncodePath::DOM_FALLBACK;

        // Takes a copy because writing a schema normalizes the record.
        Record record = input_record;
        Value after;
        if (!schema({ after, true }, record)) {
            return Result<std::string>::failure(CodecError::INVALID_RECORD);
        }

        if (record.source_json.empty()) {
            std::string fresh = render(after);
            fresh += "\n";
            return Result<std::string>::success(std::move(fresh));
        }

        Value original;
        Value before;
        Record previous;
        if (!parse_document(record.source_json, original)) {
            return Result<std::string>::failure(CodecError::INVALID_RECORD);
        }

        if (!read_schema(original, previous)) {
            return Result<std::string>::failure(CodecError::INVALID_RECORD);
        }

        if (!schema({ before, true }, previous)) {
            return Result<std::string>::failure(CodecError::INVALID_RECORD);
        }

        Result<std::string> output = edit(record.source_json, original, before, after);
        // A moved extension may exceed the depth limit at its new location.
        // Revalidate the complete edited record before a store can publish it.
        const std::string* edited = output.value();
        if (edited != nullptr && *edited != record.source_json) {
            Value checked;
            Record reloaded;
            if (!parse_document(*edited, checked)) {
                return Result<std::string>::failure(CodecError::INVALID_RECORD);
            }

            if (!read_schema(checked, reloaded)) {
                return Result<std::string>::failure(CodecError::INVALID_RECORD);
            }
        }

        return output;
    }

    // Encodes input_record without reporting which internal encode branch ran.
    template <class Record>
    [[nodiscard]] Result<std::string> encode(const Record& input_record)
    {
        EncodePath ignored_path = EncodePath::DOM_FALLBACK;
        return encode_with_path(input_record, ignored_path);
    }
} // namespace

namespace detail {

    Result<std::string> encode_character_with_path(
        const persistence_dto::CharacterRecord& record, EncodePath& out_path)
    {
        return encode_with_path(record, out_path);
    }

    Result<std::string> encode_inventory_with_path(
        const persistence_dto::InventoryBundleRecord& record, EncodePath& out_path)
    {
        return encode_with_path(record, out_path);
    }

} // namespace detail

Result<persistence_dto::AccountRecord> decode_account(std::string_view input)
{
    return decode<persistence_dto::AccountRecord>(input);
}

Result<std::string> encode_account(const persistence_dto::AccountRecord& record)
{
    return encode(record);
}

Result<persistence_dto::CharacterRecord> decode_character(std::string_view input)
{
    return decode<persistence_dto::CharacterRecord>(input);
}

Result<std::string> encode_character(const persistence_dto::CharacterRecord& record)
{
    return encode(record);
}

Result<persistence_dto::InventoryBundleRecord> decode_inventory(std::string_view input)
{
    return decode<persistence_dto::InventoryBundleRecord>(input);
}

Result<std::string> encode_inventory(const persistence_dto::InventoryBundleRecord& record)
{
    return encode(record);
}

Result<persistence_dto::BankVaultRecord> decode_vault(std::string_view input)
{
    return decode<persistence_dto::BankVaultRecord>(input);
}

Result<std::string> encode_vault(const persistence_dto::BankVaultRecord& record)
{
    return encode(record);
}

Result<persistence_dto::ExploitHistory> decode_exploits(std::string_view input)
{
    return decode<persistence_dto::ExploitHistory>(input);
}

Result<std::string> encode_exploits(const persistence_dto::ExploitHistory& record)
{
    return encode(record);
}

Result<persistence_dto::ClaimRecord> decode_claim(std::string_view input)
{
    return decode<persistence_dto::ClaimRecord>(input);
}

Result<std::string> encode_claim(const persistence_dto::ClaimRecord& record)
{
    return encode(record);
}

} // namespace rots::persistence_codec
