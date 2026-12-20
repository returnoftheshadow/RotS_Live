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
        return schema({ in_out_document, false }, in_out_record)
            && !has_unclaimed_unsigned(in_out_document);
    }

    // Attempts direct canonical encoding when the result is guaranteed byte-identical to the DOM
    // editor path:
    //   1. Empty source_json: direct_encode matches render(schema(record)) + "\n".
    //   2. Byte-equal source_json: unchanged canonical document.
    //   3. Lockstep int diff: source_json differs only in CANONICAL_INT_EDIT_KEYS int32 values.
    //   4. Canonical previous source: source_json round-trips identically through the direct
    //      decoder and encoder, proving it had no unknown fields or custom formatting to keep.
    template <class Record>
    [[nodiscard]] bool try_fast_encode(const Record& record, std::string& out_json)
    {
        if constexpr (std::is_same_v<Record, persistence_dto::CharacterRecord>
            || std::is_same_v<Record, persistence_dto::InventoryBundleRecord>) {
            if (!direct_encode(record, out_json)) {
                return false;
            }

            if (record.source_json.empty() || record.source_json == out_json
                || same_canonical_with_int_edits(record.source_json, out_json)) {
                return true;
            }

            Record previous;
            std::string previous_canonical;
            if (try_direct_decode(record.source_json, previous)
                && direct_encode(previous, previous_canonical)
                && previous_canonical == record.source_json) {
                return true;
            }
        }

        return false;
    }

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

    template <class Record>
    [[nodiscard]] Result<std::string> encode(const Record& input_record)
    {
        std::string canonical_json;
        if (try_fast_encode(input_record, canonical_json)) {
            return Result<std::string>::success(std::move(canonical_json));
        }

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
        if (!parse_document(record.source_json, original) || !read_schema(original, previous)
            || !schema({ before, true }, previous)) {
            return Result<std::string>::failure(CodecError::INVALID_RECORD);
        }

        auto output = edit(record.source_json, original, before, after);
        // A moved extension may exceed the depth limit at its new location.
        // Revalidate the complete edited record before a store can publish it.
        if (output && *output.value() != record.source_json) {
            Value checked;
            Record reloaded;
            if (!parse_document(*output.value(), checked) || !read_schema(checked, reloaded)) {
                return Result<std::string>::failure(CodecError::INVALID_RECORD);
            }
        }

        return output;
    }
} // namespace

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

} // namespace rots::persistence_codec
