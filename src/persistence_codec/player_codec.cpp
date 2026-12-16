#include "schema.h"

namespace rots::persistence_codec {
namespace {
    using namespace detail;
    template <class Record>
    bool read_schema(Value& document, Record& record)
    {
        return schema({ document, false }, record) && !has_unclaimed_unsigned(document);
    }

    template <class Record>
    Result<Record> decode(std::string_view input)
    {
        Value document;
        if (!parse_document(input, document)) {
            return Result<Record>::failure(CodecError::Malformed);
        }
        Record record;
        if (!read_schema(document, record)) {
            return Result<Record>::failure(CodecError::InvalidRecord);
        }
        record.source_json.assign(input);
        return Result<Record>::success(std::move(record));
    }

    template <class Record>
    Result<std::string> encode(Record record)
    {
        Value after;
        if (!schema({ after, true }, record)) {
            return Result<std::string>::failure(CodecError::InvalidRecord);
        }
        if (record.source_json.empty()) {
            return Result<std::string>::success(render(after) + "\n");
        }
        Value original;
        Value before;
        Record previous;
        if (!parse_document(record.source_json, original) || !read_schema(original, previous) || !schema({ before, true }, previous)) {
            return Result<std::string>::failure(CodecError::InvalidRecord);
        }
        auto output = edit(record.source_json, original, before, after);
        // A moved extension may exceed the depth limit at its new location.
        // Revalidate the complete edited record before a store can publish it.
        if (output && *output.value() != record.source_json) {
            Value checked;
            Record reloaded;
            if (!parse_document(*output.value(), checked) || !read_schema(checked, reloaded)) {
                return Result<std::string>::failure(CodecError::InvalidRecord);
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
