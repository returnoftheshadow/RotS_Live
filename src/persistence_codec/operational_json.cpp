#include "operational_json.h"
#include "rots/json/json_utils.h"
#include "rots/persistence_dto/ban_record.h"
#include "rots/persistence_dto/board_record.h"
#include "rots/persistence_dto/mail_message.h"
#include "rots/persistence_dto/operational_records.h"
#include "rots/persistence_dto/pkill_record.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <limits>
#include <type_traits>
#include <utility>

namespace rots::persistence_codec::operational_json::detail {
namespace {

    using domain_ids::PersistentId;
    constexpr std::size_t MAX_FIELDS = 7;
    constexpr std::size_t MAX_KEY_BYTES = 32;
    constexpr std::size_t MAX_INTEGER_BYTES = 20;
    constexpr std::string_view HEX = "0123456789abcdef";
    constexpr std::string_view SPACE = " \t\r\n";
    constexpr std::uint32_t VERSION = 1;

    // Reads the fixed object/array/entry grammar. Reject other containers at their
    // opening delimiter, so untrusted nesting never adds recursive calls.
    class Reader {
    public:
        // The caller keeps the source alive until decoding finishes.
        explicit Reader(std::string_view input)
            : remaining(input)
        {
        }

        // Consume the v1 root and all entries, keeping original array order.
        template <class Records>
        bool read(const Schema<Records>& schema, Records& out_records)
        {
            bool version_seen = false;
            bool entries_seen = false;
            bool counter_seen = false;
            const auto property = [&](std::string_view name) -> bool {
                if (name == "schema_version" && !version_seen) {
                    version_seen = true;
                    std::int64_t version = 0;
                    if (!integer(version)) {
                        return false;
                    }
                    return version == VERSION || invalid();
                }

                if (name == "entries" && !entries_seen) {
                    entries_seen = true;
                    return entries(schema, out_records);
                }

                if constexpr (std::is_same_v<Records, persistence_dto::BoardRecord>) {
                    if (name == "last_message" && !counter_seen) {
                        counter_seen = true;
                        if (!scalar(out_records.last_message, 0)) {
                            return false;
                        }
                        return out_records.last_message >= 0 || invalid();
                    }
                }
                return invalid();
            };

            if (!object(property)) {
                return false;
            }

            skip_space();
            if (!remaining.empty()) {
                return false;
            }

            constexpr bool BOARD = std::is_same_v<Records, persistence_dto::BoardRecord>;
            return (version_seen && entries_seen && counter_seen == BOARD) || invalid();
        }

        // Return the category after a failed read.
        [[nodiscard]] CodecError error() const { return failure; }

    private:
        // Records a schema/value violation and returns false to halt parsing.
        [[nodiscard]] bool invalid()
        {
            failure = CodecError::INVALID_RECORD;
            return false;
        }

        // Advances remaining past JSON whitespace.
        void skip_space()
        {
            const std::size_t next = remaining.find_first_not_of(SPACE);
            const std::size_t count = std::min(next, remaining.size());
            remaining.remove_prefix(count);
        }

        // Consumes expected if it is the next byte.
        [[nodiscard]] bool take(char expected)
        {
            if (remaining.empty() || remaining.front() != expected) {
                return false;
            }

            remaining.remove_prefix(1);
            return true;
        }

        // A different JSON value has the wrong shape. Missing values and stray
        // delimiters are syntax errors, including a comma followed by a closer.
        [[nodiscard]] bool wrong_type()
        {
            constexpr std::string_view STARTS = R"({["-0123456789)";
            if (remaining.empty()) {
                return false;
            }

            const char first = remaining.front();
            if (STARTS.find(first) != std::string_view::npos) {
                return invalid();
            }

            const std::string_view prefix = remaining.substr(0, 4);
            const std::string_view false_prefix = remaining.substr(0, 5);
            if (prefix == "null" || prefix == "true" || false_prefix == "false") {
                return invalid();
            }

            return false;
        }

        // Limit the decoded length before JsonReader allocates a key or value.
        // A single ASCII character can occupy up to six bytes in the source.
        [[nodiscard]] bool quoted(std::string& out_text, std::size_t limit)
        {
            if (remaining.empty() || remaining.front() != '"') {
                return wrong_type();
            }

            std::size_t length = 0;
            for (std::size_t offset = 1; offset < remaining.size(); ++offset) {
                if (remaining[offset] == '"') {
                    json::JsonReader parser(remaining);
                    const json::JsonResult<std::string> parsed_string = parser.parse_string();
                    if (!parsed_string) {
                        return false;
                    }

                    out_text = *parsed_string.value();
                    remaining = parser.remaining();
                    return true;
                }

                if (++length > limit || static_cast<unsigned char>(remaining[offset]) > 0x7f) {
                    return invalid();
                }

                if (remaining[offset] == '\\') {
                    if (++offset == remaining.size()) {
                        return false;
                    }

                    if (remaining[offset] == 'u') {
                        const std::string_view digits = remaining.substr(offset + 1, 4);
                        if (digits.size() != 4 || digits.find_first_not_of("0123456789abcdefABCDEF") != std::string_view::npos) {
                            return false;
                        }

                        const std::string_view high_hex = digits.substr(0, 2);
                        if (high_hex != "00" || digits[2] > '7') {
                            return invalid();
                        }

                        offset += 4;
                    }
                }
            }

            return false;
        }

        // Parses a JSON object, invoking property(key) positioned at each member's value.
        template <class Property>
        [[nodiscard]] bool object(const Property& property)
        {
            skip_space();
            if (!take('{')) {
                return wrong_type();
            }

            skip_space();
            if (take('}')) {
                return true;
            }

            std::string key;
            do {
                skip_space();
                if (remaining.empty() || remaining.front() != '"') {
                    return false;
                }

                if (!quoted(key, MAX_KEY_BYTES)) {
                    return false;
                }

                skip_space();
                if (!take(':')) {
                    return false;
                }

                skip_space();
                if (!property(key)) {
                    return false;
                }

                skip_space();
            } while (take(','));
            return take('}');
        }

        // Consumes one or more ASCII decimal digits; returns false if none are present.
        [[nodiscard]] bool digits()
        {
            const std::size_t end = remaining.find_first_not_of("0123456789");
            const std::size_t length = std::min(end, remaining.size());
            remaining.remove_prefix(length);
            return length != 0;
        }

        // The shared numeric reader accepts a prefix. Require a complete JSON
        // integer and distinguish a valid floating token from broken syntax.
        template <class Integer>
        [[nodiscard]] bool integer(Integer& out_number)
        {
            const std::string_view start = remaining;
            const bool negative = take('-');
            bool has_digits = take('0');
            if (!has_digits) {
                has_digits = digits();
            }

            if (!has_digits) {
                if (negative) {
                    return false;
                }

                return wrong_type();
            }

            const bool fraction = take('.');
            if (fraction) {
                if (!digits()) {
                    return false;
                }
            }

            bool exponent = take('e');
            if (!exponent) {
                exponent = take('E');
            }

            if (exponent) {
                if (!take('+')) {
                    (void)take('-');
                }

                if (!digits()) {
                    return false;
                }
            }

            constexpr std::string_view BOUNDARY = ",}] \t\r\n";
            if (remaining.empty()) {
                return false;
            }

            const char next = remaining.front();
            if (BOUNDARY.find(next) == std::string_view::npos) {
                return false;
            }

            const std::size_t length = start.size() - remaining.size();
            if (fraction || exponent || length > MAX_INTEGER_BYTES) {
                return invalid();
            }

            const std::string_view token = start.substr(0, length);
            json::JsonReader parser(token);
            if constexpr (std::is_unsigned_v<Integer>) {
                const json::JsonResult<std::uint64_t> parsed = parser.parse_uint64();
                if (parsed) {
                    out_number = *parsed.value();
                    return true;
                }

                return invalid();
            } else {
                const json::JsonResult<std::int64_t> parsed = parser.parse_int64();
                if (parsed) {
                    out_number = *parsed.value();
                    return true;
                }

                return invalid();
            }
        }

        // Parses a signed 64-bit integer field into out_number.
        [[nodiscard]] bool scalar(std::int64_t& out_number, std::size_t)
        {
            return integer(out_number);
        }

        // Parses a signed 32-bit integer field into out_number.
        [[nodiscard]] bool scalar(std::int32_t& out_number, std::size_t)
        {
            std::int64_t value = 0;
            if (!integer(value)) {
                return false;
            }

            if (value < std::numeric_limits<std::int32_t>::min() || value > std::numeric_limits<std::int32_t>::max()) {
                return invalid();
            }

            out_number = static_cast<std::int32_t>(value);
            return true;
        }

        // Parses a positive 64-bit persistent player ID into out_identifier.
        [[nodiscard]] bool scalar(PersistentId& out_identifier, std::size_t)
        {
            std::uint64_t value = 0;
            if (!integer(value)) {
                return false;
            }

            if (value == 0) {
                return invalid();
            }

            out_identifier = PersistentId { value };
            return true;
        }

        // Parses an optional positive persistent player ID into out_identifier.
        [[nodiscard]] bool scalar(std::optional<PersistentId>& out_identifier, std::size_t)
        {
            PersistentId& identifier = out_identifier.emplace(0u);
            return scalar(identifier, 0);
        }

        // Parses a hex-encoded byte string without embedded NUL bytes, replacing out_bytes.
        [[nodiscard]] bool scalar(std::string& out_bytes, std::size_t limit)
        {
            std::string encoded;
            const std::size_t bounded_limit = std::min(limit, MAX_JSON_BYTES);
            const std::size_t max_digits = 2 * bounded_limit;
            if (!quoted(encoded, max_digits)) {
                return false;
            }

            if (encoded.size() % 2 != 0) {
                return invalid();
            }

            out_bytes.clear();
            out_bytes.reserve(encoded.size() / 2);
            for (std::size_t offset = 0; offset < encoded.size(); offset += 2) {
                const std::size_t high = HEX.find(encoded[offset]);
                const std::size_t low = HEX.find(encoded[offset + 1]);
                if (high == std::string_view::npos || low == std::string_view::npos || (high == 0 && low == 0)) {
                    return invalid();
                }

                out_bytes.push_back(static_cast<char>(high * 16 + low));
            }

            return true;
        }

        // Parses one entry object according to schema into out_entry.
        template <class Records>
        [[nodiscard]] bool entry(const Schema<Records>& schema, typename Schema<Records>::Entry& out_entry)
        {
            using Entry = typename Schema<Records>::Entry;
            std::array<bool, MAX_FIELDS> seen { };
            const auto assign = [&](std::string_view key) -> bool {
                for (std::size_t index = 0; index < schema.count; ++index) {
                    const Field<Entry>& field = schema.fields[index];
                    if (field.name != key) {
                        continue;
                    }

                    if (seen[index]) {
                        return invalid();
                    }

                    seen[index] = true;
                    const auto parse = [&](auto member) -> bool {
                        return scalar(out_entry.*member, field.max_bytes);
                    };
                    return std::visit(parse, field.member);
                }

                return invalid();
            };

            if (!object(assign)) {
                return false;
            }

            for (std::size_t index = 0; index < schema.count; ++index) {
                const bool is_optional
                    = std::holds_alternative<std::optional<PersistentId> Entry::*>(schema.fields[index].member);
                if (!seen[index] && !is_optional) {
                    return invalid();
                }
            }

            return true;
        }

        // Parses the entries array, replacing out_records.entries while enforcing schema capacity.
        template <class Records>
        [[nodiscard]] bool entries(const Schema<Records>& schema, Records& out_records)
        {
            if (!take('[')) {
                return wrong_type();
            }

            out_records.entries.clear();
            skip_space();
            if (take(']')) {
                return true;
            }

            const std::size_t limit = std::min(schema.capacity, MAX_ENTRIES);
            do {
                if (out_records.entries.size() >= limit) {
                    return invalid();
                }

                typename Schema<Records>::Entry record;
                if (!entry(schema, record)) {
                    return false;
                }

                out_records.entries.push_back(std::move(record));
                skip_space();
            } while (take(','));
            return take(']');
        }

        std::string_view remaining; // Unconsumed suffix of the borrowed document.
        CodecError failure = CodecError::MALFORMED; // Invalid syntax unless a schema check failed.
    };

    // Both preflight and emission charge the same bytes before each append.
    class Writer {
    public:
        // A null output counts only. Otherwise the caller owns the destination.
        Writer(std::size_t max_bytes, std::string* out_json)
            : limit(std::min(max_bytes, MAX_JSON_BYTES))
            , output(out_json)
        {
        }

        // Emit the envelope and each record in caller-supplied order.
        template <class Records>
        [[nodiscard]] bool write(const Schema<Records>& schema, const Records& records)
        {
            const std::size_t entry_limit = std::min(schema.capacity, MAX_ENTRIES);
            if (records.schema_version != VERSION || records.entries.size() > entry_limit) {
                return false;
            }

            if (!append(R"({"schema_version":)")) {
                return false;
            }

            if (!number(VERSION)) {
                return false;
            }

            if constexpr (std::is_same_v<Records, persistence_dto::BoardRecord>) {
                if (records.last_message < 0) {
                    return false;
                }

                if (!append(R"(,"last_message":)")) {
                    return false;
                }

                if (!number(records.last_message)) {
                    return false;
                }
            }

            if (!append(R"(,"entries":[)")) {
                return false;
            }

            bool first = true;
            for (const typename Schema<Records>::Entry& record : records.entries) {
                if (!first) {
                    if (!append(",")) {
                        return false;
                    }
                }

                first = false;
                if (!entry(schema, record)) {
                    return false;
                }
            }

            return append("]}");
        }

        // Exact byte count for a successful write.
        [[nodiscard]] std::size_t size() const { return used; }

    private:
        // Charges fragment bytes against limit and appends them when emitting.
        [[nodiscard]] bool append(std::string_view fragment)
        {
            if (fragment.size() > limit - used) {
                return false;
            }

            used += fragment.size();
            if (output != nullptr) {
                output->append(fragment);
            }

            return true;
        }

        // Formats value in base 10 and appends it within the byte limit.
        template <class Integer>
        [[nodiscard]] bool number(Integer value)
        {
            char digits[MAX_INTEGER_BYTES];
            const std::to_chars_result converted = std::to_chars(digits, digits + sizeof(digits), value);
            if (converted.ec != std::errc { }) {
                return false;
            }

            const auto size = static_cast<std::size_t>(converted.ptr - digits);
            return append({ digits, size });
        }

        // Emits a signed 64-bit integer field.
        [[nodiscard]] bool scalar(std::int64_t value, std::size_t)
        {
            return number(value);
        }

        // Emits a positive persistent player ID field.
        [[nodiscard]] bool scalar(PersistentId identifier, std::size_t)
        {
            const std::uint64_t value = identifier.value();
            if (value == 0) {
                return false;
            }

            return number(value);
        }

        // Emits bytes as a lowercase hex-encoded JSON string within max_bytes.
        [[nodiscard]] bool scalar(std::string_view bytes, std::size_t max_bytes)
        {
            if (bytes.size() > max_bytes || bytes.find('\0') != std::string_view::npos) {
                return false;
            }

            if (!append("\"")) {
                return false;
            }

            if (bytes.size() > (limit - used) / 2) {
                return false;
            }

            used += bytes.size() * 2;
            if (output != nullptr) {
                for (const unsigned char byte : bytes) {
                    output->push_back(HEX[byte >> 4]);
                    output->push_back(HEX[byte & 0x0f]);
                }
            }

            return append("\"");
        }

        // Emits one record object according to schema, omitting absent optional IDs.
        template <class Records>
        [[nodiscard]] bool entry(const Schema<Records>& schema, const typename Schema<Records>::Entry& record)
        {
            using Entry = typename Schema<Records>::Entry;
            if (!append("{")) {
                return false;
            }

            bool first = true;
            for (std::size_t index = 0; index < schema.count; ++index) {
                const Field<Entry>& field = schema.fields[index];
                const auto* optional = std::get_if<std::optional<PersistentId> Entry::*>(&field.member);
                if (optional != nullptr && !(record.*(*optional))) {
                    continue;
                }

                if (!first) {
                    if (!append(",")) {
                        return false;
                    }
                }

                first = false;
                if (!append("\"")) {
                    return false;
                }

                if (!append(field.name)) {
                    return false;
                }

                if (!append("\":")) {
                    return false;
                }

                const auto emit = [&](auto member) -> bool {
                    if constexpr (std::is_same_v<decltype(member), std::optional<PersistentId> Entry::*>) {
                        return scalar(*(record.*member), 0);
                    } else {
                        return scalar(record.*member, field.max_bytes);
                    }
                };
                if (!std::visit(emit, field.member)) {
                    return false;
                }
            }

            return append("}");
        }

        const std::size_t limit; // Maximum bytes in this document.
        std::string* const output; // Borrowed buffer, absent during measurement.
        std::size_t used = 0; // Canonical bytes charged so far.
    };
} // namespace

template <class Records>
Result<Records> Schema<Records>::read(std::string_view input) const
{
    if (input.size() > MAX_JSON_BYTES || count > MAX_FIELDS) {
        return Result<Records>::failure(CodecError::INVALID_RECORD);
    }

    Reader reader(input);
    Records records;
    if (!reader.read(*this, records)) {
        const CodecError error = reader.error();
        return Result<Records>::failure(error);
    }

    return Result<Records>::success(std::move(records));
}

template <class Records>
Result<std::size_t> Schema<Records>::write(const Records& records, std::size_t max_bytes, std::string* out_json) const
{
    Writer writer(max_bytes, out_json);
    if (count > MAX_FIELDS || !writer.write(*this, records)) {
        return Result<std::size_t>::failure(CodecError::INVALID_RECORD);
    }

    const std::size_t written = writer.size();
    return Result<std::size_t>::success(written);
}

template struct Schema<persistence_dto::BoardRecord>;
template struct Schema<persistence_dto::OperationalRecords<persistence_dto::MailMessage>>;
template struct Schema<persistence_dto::OperationalRecords<persistence_dto::PkillRecord>>;
template struct Schema<persistence_dto::OperationalRecords<persistence_dto::BanRecord>>;

} // namespace rots::persistence_codec::operational_json::detail
