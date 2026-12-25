#include "canonical_int_diff.h"
#include "character_names.h"
#include "character_schema_rules.h"
#include "encode_path.h"
#include "schema.h"
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <type_traits>
#include <utility>

namespace rots::persistence_codec {
namespace {
    using namespace detail;

    // True for the records whose saves compare canonical texts before editing a document. The
    // other formats always edit theirs.
    template <class Record>
    constexpr bool COMPARES_CANONICAL_TEXT = std::is_same_v<Record, persistence_dto::CharacterRecord>
        || std::is_same_v<Record, persistence_dto::InventoryBundleRecord>;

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

    // Returns the canonical text of a record's projection.
    [[nodiscard]] std::string render_canonical(const Value& projection)
    {
        std::string canonical_json = render(projection);
        canonical_json += "\n";
        return canonical_json;
    }

    // True when a save may replace record's canonical source with new canonical text. False for a
    // skill past the end of SKILLS and for an RGB fallback outside the palette, which only writing
    // corrects. Those saves edit the source, which puts new members after the old ones.
    [[nodiscard]] bool allows_canonical_rewrite(const persistence_dto::CharacterRecord& record)
    {
        if (!validate_character(record)) {
            return false;
        }

        const auto first_unnamed = record.skills.begin() + std::size(SKILLS);
        return std::all_of(first_unnamed, record.skills.end(),
            [](std::int32_t skill_value) -> bool { return skill_value == 0; });
    }

    // Any inventory may replace its canonical source.
    [[nodiscard]] bool allows_canonical_rewrite(const persistence_dto::InventoryBundleRecord&)
    {
        return true;
    }

    // Decodes input into a Record.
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

    // Encodes input_record and sets out_path to how the text was chosen. Fails with
    // INVALID_RECORD when the record or its source_json violates the schema.
    template <class Record>
    [[nodiscard]] Result<std::string> encode_with_path(
        const Record& input_record, EncodePath& out_path)
    {
        // Takes a copy because writing a schema normalizes the record.
        Record record = input_record;
        Value after;
        if (!schema({ after, true }, record)) {
            return Result<std::string>::failure(CodecError::INVALID_RECORD);
        }

        const std::string& source_json = record.source_json;
        if (source_json.empty()) {
            out_path = EncodePath::FRESH;
            return Result<std::string>::success(render_canonical(after));
        }

        // Most saves change nothing or a few integers, and need no look at the source's fields.
        std::string canonical_json;
        if constexpr (COMPARES_CANONICAL_TEXT<Record>) {
            canonical_json = render_canonical(after);
            if (source_json == canonical_json) {
                out_path = EncodePath::UNCHANGED;
                return Result<std::string>::success(std::move(canonical_json));
            }

            if (same_canonical_with_int_edits(source_json, canonical_json)) {
                out_path = EncodePath::INTEGER_EDIT;
                return Result<std::string>::success(std::move(canonical_json));
            }
        }

        Value original;
        Value before;
        Record previous;
        if (!parse_document(source_json, original)) {
            return Result<std::string>::failure(CodecError::INVALID_RECORD);
        }

        if (!read_schema(original, previous)) {
            return Result<std::string>::failure(CodecError::INVALID_RECORD);
        }

        if (!schema({ before, true }, previous)) {
            return Result<std::string>::failure(CodecError::INVALID_RECORD);
        }

        // A canonical source has no unknown fields or custom formatting to keep. Rewriting it
        // whole keeps it canonical, so later saves stay cheap.
        if constexpr (COMPARES_CANONICAL_TEXT<Record>) {
            if (allows_canonical_rewrite(input_record) && allows_canonical_rewrite(previous)
                && render_canonical(before) == source_json) {
                out_path = EncodePath::CANONICAL_REWRITE;
                return Result<std::string>::success(std::move(canonical_json));
            }
        }

        out_path = EncodePath::EDITED;
        Result<std::string> output = edit(source_json, original, before, after);
        // A moved extension may exceed the depth limit at its new location.
        // Revalidate the complete edited record before a store can publish it.
        const std::string* edited = output.value();
        if (edited != nullptr && *edited != source_json) {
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

    // Encodes input_record without reporting how the text was chosen.
    template <class Record>
    [[nodiscard]] Result<std::string> encode(const Record& input_record)
    {
        EncodePath ignored_path = EncodePath::FRESH;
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
