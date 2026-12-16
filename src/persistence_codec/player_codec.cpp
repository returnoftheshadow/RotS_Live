#include "schema.h"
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

    // Takes a copy because writing a schema normalizes the record.
    template <class Record>
    [[nodiscard]] Result<std::string> encode(Record record)
    {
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
