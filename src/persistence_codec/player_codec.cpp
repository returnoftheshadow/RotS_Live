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

    template <class Record>
    [[nodiscard]] Result<Record> decode(std::string_view input)
    {
        if constexpr (std::is_same_v<Record, persistence_dto::CharacterRecord>
            || std::is_same_v<Record, persistence_dto::InventoryBundleRecord>) {
            Record fast;
            if (try_direct_decode(input, fast)) {
                fast.source_json.assign(input);
                return Result<Record>::success(std::move(fast));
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
        if constexpr (!std::is_same_v<Record, persistence_dto::AccountRecord>) {
            std::string fast_out;
            if (direct_encode(input_record, fast_out)) {
                if (input_record.source_json.empty() || input_record.source_json == fast_out
                    || same_canonical_with_int_edits(input_record.source_json, fast_out)) {
                    return Result<std::string>::success(std::move(fast_out));
                }

                if constexpr (std::is_same_v<Record, persistence_dto::CharacterRecord>
                    || std::is_same_v<Record, persistence_dto::InventoryBundleRecord>) {
                    Record previous;
                    std::string prev_canonical;
                    if (try_direct_decode(input_record.source_json, previous)
                        && direct_encode(previous, prev_canonical)
                        && prev_canonical == input_record.source_json) {
                        return Result<std::string>::success(std::move(fast_out));
                    }
                }
            }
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
        if (output && *output.value() != record.source_json
            && !within_max_depth(*output.value())) {
            return Result<std::string>::failure(CodecError::INVALID_RECORD);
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
