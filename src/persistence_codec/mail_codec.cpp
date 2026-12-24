#include "rots/persistence_codec/mail_codec.h"
#include "legacy_word.h"
#include "operational_json.h"
#include "rots/persistence_codec/operational_limits.h"
#include <algorithm>
#include <map>
#include <optional>

namespace rots::persistence_codec {
namespace {
    using persistence_dto::MailMessage;

    constexpr std::size_t MAX_NAME = 15;
    constexpr std::size_t BLOCK_SIZE = 100;
    constexpr std::size_t HEADER_LINK = 4;
    constexpr std::size_t SENDER = 8;
    constexpr std::size_t RECIPIENT = 24;
    constexpr std::size_t TIMESTAMP = 40;
    constexpr std::size_t HEADER_TEXT = 44;
    constexpr std::size_t CONTINUATION_TEXT = 4;
    constexpr std::int32_t HEADER = -1;
    constexpr std::int32_t LAST = -2;
    constexpr std::int32_t DELETED = -3;

    constexpr operational_json::Field<MailMessage> FIELDS[] = {
        { "sender", &MailMessage::sender },
        { "recipient", &MailMessage::recipient },
        { "sender_name_hex", &MailMessage::sender_name, MAX_NAME },
        { "recipient_name_hex", &MailMessage::recipient_name, MAX_NAME },
        { "sent_at", &MailMessage::sent_at },
        { "body_hex", &MailMessage::body, MAX_MAIL_BODY_BYTES }
    };

    // True when name is non-empty, fits MAX_NAME, and contains no NUL byte.
    [[nodiscard]] bool valid_name(std::string_view name)
    {
        return !name.empty() && name.size() <= MAX_NAME && name.find('\0') == std::string_view::npos;
    }

    // True when name is a valid ASCII recipient key.
    [[nodiscard]] bool valid_recipient(std::string_view name)
    {
        if (!valid_name(name)) {
            return false;
        }

        return std::all_of(name.begin(), name.end(), [](unsigned char byte) -> bool { return byte < 128; });
    }

    // True when records satisfies schema version, capacity, name, body, and ID invariants.
    [[nodiscard]] bool valid_mailbox(const MailRecords& records)
    {
        if (records.entries.size() > MAX_ENTRIES || records.schema_version != 1) {
            return false;
        }

        for (const MailMessage& message : records.entries) {
            if (!valid_name(message.sender_name)) {
                return false;
            }

            if (!valid_recipient(message.recipient_name)) {
                return false;
            }

            if (message.body.empty() || message.body.size() > MAX_MAIL_BODY_BYTES || message.body.find('\0') != std::string::npos) {
                return false;
            }

            if (message.sender && message.sender->value() == 0) {
                return false;
            }

            if (message.recipient && message.recipient->value() == 0) {
                return false;
            }
        }

        return true;
    }

    // Orders mail messages by ascending send timestamp.
    [[nodiscard]] bool earlier(const MailMessage& left, const MailMessage& right)
    {
        return left.sent_at < right.sent_at;
    }

    // Only initially unclaimed continuations can be traversed.
    enum class Block {
        HEADER_RECORD, // Starts a new letter.
        FREE, // Deleted block; payload is ignored.
        UNCLAIMED, // Eligible target of one link.
        CLAIMED, // Already consumed by a chain.
        UNKNOWN // Unrecognised tag; payload is ignored.
    };

    // Maps a legacy block header tag to its initial ownership classification.
    [[nodiscard]] Block classify(std::int32_t tag)
    {
        if (tag == HEADER) {
            return Block::HEADER_RECORD;
        }

        if (tag == DELETED) {
            return Block::FREE;
        }

        if (tag == LAST || tag >= 0) {
            return Block::UNCLAIMED;
        }

        return Block::UNKNOWN;
    }

    // Keep source provenance attached while sorting a recipient's letters.
    struct LocatedLetter {
        MailMessage message; // Owned fields from a complete chain.
        std::size_t offset; // Original header position in bytes.
    };

    // Verify exclusive block ownership while assembling one immutable snapshot.
    class MailScan {
    public:
        // Both inputs stay with the caller throughout this scan.
        MailScan(std::string_view bytes, DecodeIssues* out_issues)
            : input(bytes)
            , collector(out_issues)
        {
        }

        // Return no groups or positions until all blocks have been accounted for.
        [[nodiscard]] Result<LegacyMail> decode()
        {
            if (input.size() > MAX_LEGACY_BYTES) {
                (void)reject({ }, DecodeField::FILE_SIZE, DecodeReason::LIMIT);
                return Result<LegacyMail>::failure(CodecError::INVALID_RECORD);
            }

            const std::size_t remainder = input.size() % BLOCK_SIZE;
            if (remainder != 0) {
                (void)reject({ { }, { }, input.size() - remainder }, DecodeField::FILE_SIZE, DecodeReason::TRUNCATED);
                return Result<LegacyMail>::failure(CodecError::MALFORMED);
            }

            blocks.reserve(input.size() / BLOCK_SIZE);
            for (std::size_t offset = 0; offset < input.size(); offset += BLOCK_SIZE) {
                // The framing check guarantees a complete word at every fixed field.
                const std::optional<std::int32_t> tag = legacy_word(input, offset);
                const Block type = classify(*tag);
                blocks.push_back(type);
            }

            if (!read_headers()) {
                return Result<LegacyMail>::failure(CodecError::INVALID_RECORD);
            }

            if (!check_ownership()) {
                return Result<LegacyMail>::failure(CodecError::INVALID_RECORD);
            }

            LegacyMail result = collect();
            list_ignored_blocks();
            return Result<LegacyMail>::success(std::move(result));
        }

    private:
        // Field errors can still leave later block boundaries trustworthy.
        void report(SourcePosition source, DecodeField field, DecodeReason reason)
        {
            ++failures;
            if (collector != nullptr) {
                collector->report(source, field, reason);
            }
        }

        // Stop on unsafe links or exhausted limits.
        [[nodiscard]] bool reject(SourcePosition source, DecodeField field, DecodeReason reason)
        {
            report(source, field, reason);
            if (collector != nullptr) {
                collector->complete = false;
            }

            return false;
        }

        // Returns the prefix before the first NUL terminator, or nullopt on truncation.
        [[nodiscard]] std::optional<std::string_view> text(
            std::string_view slot, SourcePosition source, DecodeField field)
        {
            const std::size_t end = slot.find('\0');
            if (end == std::string_view::npos) {
                report(source, field, DecodeReason::TRUNCATED);
                return std::nullopt;
            }

            return slot.substr(0, end);
        }

        // Appends one block's body slice to in_out_body, rejecting payloads exceeding MAX_MAIL_BODY_BYTES.
        [[nodiscard]] bool append_chunk(std::string& in_out_body, std::size_t start, SourcePosition source)
        {
            const std::string_view data = input.substr(*source.block + start, BLOCK_SIZE - start);
            const std::optional<std::string_view> chunk = text(data, source, DecodeField::MAIL_BODY);
            if (!chunk) {
                return true;
            }

            if (chunk->size() > MAX_MAIL_BODY_BYTES - in_out_body.size()) {
                return reject(source, DecodeField::MAIL_BODY, DecodeReason::LIMIT);
            }

            in_out_body.append(*chunk);
            return true;
        }

        // Follows a header's continuation chain and replaces out_body with the assembled text.
        [[nodiscard]] bool body(std::size_t header, std::string& out_body)
        {
            out_body.clear();
            const std::size_t previous_failures = failures;
            SourcePosition source { { }, header, header };
            if (!append_chunk(out_body, HEADER_TEXT, source)) {
                return false;
            }

            const std::optional<std::int32_t> first_link = legacy_word(input, header + HEADER_LINK);
            std::int32_t next = *first_link;
            while (next != LAST) {
                if (next < 0 || static_cast<std::size_t>(next) >= input.size() || next % static_cast<std::int32_t>(BLOCK_SIZE) != 0) {
                    return reject(source, DecodeField::MAIL_LINK, DecodeReason::INVALID_VALUE);
                }

                const auto offset = static_cast<std::size_t>(next);
                source.block = offset;
                Block& block = blocks[offset / BLOCK_SIZE];
                if (block == Block::CLAIMED) {
                    return reject(source, DecodeField::MAIL_LINK, DecodeReason::MAIL_OWNED);
                }

                if (block != Block::UNCLAIMED) {
                    return reject(source, DecodeField::MAIL_LINK, DecodeReason::INVALID_VALUE);
                }

                // Claim before following the next link, bounding all traversals by block count.
                block = Block::CLAIMED;
                if (!append_chunk(out_body, CONTINUATION_TEXT, source)) {
                    return false;
                }

                const std::optional<std::int32_t> next_link = legacy_word(input, offset);
                next = *next_link;
            }

            if (out_body.empty() && failures == previous_failures) {
                report(source, DecodeField::MAIL_BODY, DecodeReason::INVALID_VALUE);
            }

            return true;
        }

        // Decodes one header block at offset and files a valid letter into its recipient group.
        [[nodiscard]] bool read_header(std::size_t offset)
        {
            const std::size_t previous_failures = failures;
            const SourcePosition source { { }, offset, offset };
            const std::string_view sender_slot = input.substr(offset + SENDER, MAX_NAME + 1);
            const std::string_view recipient_slot = input.substr(offset + RECIPIENT, MAX_NAME + 1);
            const std::optional<std::string_view> sender = text(sender_slot, source, DecodeField::MAIL_SENDER);
            const std::optional<std::string_view> recipient = text(recipient_slot, source, DecodeField::MAIL_RECIPIENT);
            if (sender) {
                if (!valid_name(*sender)) {
                    report(source, DecodeField::MAIL_SENDER, DecodeReason::INVALID_VALUE);
                }
            }

            if (recipient) {
                if (!valid_recipient(*recipient)) {
                    report(source, DecodeField::MAIL_RECIPIENT, DecodeReason::INVALID_VALUE);
                }
            }

            MailMessage message;
            if (!body(offset, message.body)) {
                return false;
            }

            if (failures != previous_failures) {
                return true;
            }

            const Result<std::string> key = folded_name(*recipient);
            if (!key) {
                return reject(source, DecodeField::MAIL_RECIPIENT, DecodeReason::INVALID_VALUE);
            }

            const std::string& recipient_key = *key.value();
            auto group = groups.find(recipient_key);
            if (group == groups.end()) {
                if (groups.size() >= MAX_MAIL_GROUPS) {
                    return reject(source, DecodeField::MAIL_GROUP, DecodeReason::LIMIT);
                }

                const auto [inserted_group, inserted] = groups.try_emplace(recipient_key);
                (void)inserted;
                group = inserted_group;
            }

            const std::optional<std::int32_t> sent_word = legacy_word(input, offset + TIMESTAMP);
            message.sender_name = *sender;
            message.recipient_name = *recipient;
            message.sent_at = *sent_word;
            group->second.push_back({ std::move(message), offset });
            return true;
        }

        // Scans all classified header blocks in file order, enforcing MAX_ENTRIES.
        [[nodiscard]] bool read_headers()
        {
            for (std::size_t index = 0; index < blocks.size(); ++index) {
                if (blocks[index] != Block::HEADER_RECORD) {
                    continue;
                }

                const std::size_t offset = index * BLOCK_SIZE;
                if (count >= MAX_ENTRIES) {
                    return reject({ { }, offset, offset }, DecodeField::RECORD, DecodeReason::LIMIT);
                }

                ++count;
                if (!read_header(offset)) {
                    return false;
                }
            }

            return true;
        }

        // Reports any unclaimed continuation blocks as orphans and returns true if no errors occurred.
        [[nodiscard]] bool check_ownership()
        {
            for (std::size_t index = 0; index < blocks.size(); ++index) {
                const SourcePosition source { { }, { }, index * BLOCK_SIZE };
                if (blocks[index] == Block::UNCLAIMED) {
                    report(source, DecodeField::MAIL_BLOCK, DecodeReason::MAIL_ORPHAN);
                }
            }

            return failures == 0;
        }

        // Append each unknown-tag block's offset to any collector's ignored_blocks.
        // Call only after a clean ownership check, which proves no letter links to these blocks.
        void list_ignored_blocks()
        {
            if (collector == nullptr) {
                return;
            }

            for (std::size_t index = 0; index < blocks.size(); ++index) {
                if (blocks[index] == Block::UNKNOWN) {
                    collector->ignored_blocks.push_back(index * BLOCK_SIZE);
                }
            }
        }

        // Flatten positions in exactly the same order as the exported mailboxes.
        [[nodiscard]] LegacyMail collect()
        {
            LegacyMail result;
            result.reserve(groups.size());
            if (collector != nullptr) {
                collector->positions.reserve(count);
            }

            for (auto& [key, letters] : groups) {
                std::stable_sort(letters.begin(), letters.end(), [](const LocatedLetter& left, const LocatedLetter& right) -> bool {
                    return earlier(left.message, right.message);
                });
                MailRecords records;
                records.entries.reserve(letters.size());
                for (LocatedLetter& letter : letters) {
                    if (collector != nullptr) {
                        collector->positions.push_back({ { }, letter.offset, { } });
                    }

                    records.entries.push_back(std::move(letter.message));
                }

                result.emplace_back(key, std::move(records));
            }

            return result;
        }

        std::string_view input; // Borrowed 100-byte block stream.
        DecodeIssues* collector; // Optional diagnostics and sorted positions for this call.
        std::vector<Block> blocks; // One ownership state per block.
        std::map<std::string, std::vector<LocatedLetter>> groups; // Ordered folded names.
        std::size_t count = 0; // Headers inspected, including invalid letters.
        std::size_t failures = 0; // Independent of the optional detail budget.
    };
} // namespace

Result<std::string> folded_name(std::string_view name)
{
    if (!valid_recipient(name)) {
        return Result<std::string>::failure(CodecError::INVALID_RECORD);
    }

    std::string folded(name);
    for (char& byte : folded) {
        if (byte >= 'A' && byte <= 'Z') {
            byte = static_cast<char>(byte + ('a' - 'A'));
        }
    }

    return Result<std::string>::success(std::move(folded));
}

Result<LegacyMail> decode_legacy_mail(std::string_view bytes, DecodeIssues* out_issues)
{
    MailScan scan(bytes, out_issues);
    return scan.decode();
}

Result<MailRecords> decode_mailbox(std::string_view bytes)
{
    Result<MailRecords> decoded = operational_json::decode<MailRecords>(bytes, FIELDS);
    const MailRecords* records = decoded.value();
    if (records == nullptr) {
        return decoded;
    }

    if (!valid_mailbox(*records)) {
        return Result<MailRecords>::failure(CodecError::INVALID_RECORD);
    }

    const bool already_sorted
        = std::is_sorted(records->entries.begin(), records->entries.end(), earlier);
    if (already_sorted) {
        return decoded;
    }

    MailRecords sorted = *records;
    std::stable_sort(sorted.entries.begin(), sorted.entries.end(), earlier);
    return Result<MailRecords>::success(std::move(sorted));
}

Result<std::string> encode_mailbox(const MailRecords& records, std::size_t max_bytes)
{
    if (!valid_mailbox(records)) {
        return Result<std::string>::failure(CodecError::INVALID_RECORD);
    }

    const bool already_sorted
        = std::is_sorted(records.entries.begin(), records.entries.end(), earlier);
    if (already_sorted) {
        return operational_json::encode(records, FIELDS, max_bytes);
    }

    // Bound the copy before sorting a potentially oversized request.
    const Result<std::size_t> size = operational_json::measure(records, FIELDS, max_bytes);
    if (!size) {
        const CodecError error = *size.error();
        return Result<std::string>::failure(error);
    }

    MailRecords sorted = records;
    std::stable_sort(sorted.entries.begin(), sorted.entries.end(), earlier);
    return operational_json::encode(sorted, FIELDS, max_bytes);
}

Result<std::size_t> measure_mailbox(const MailRecords& records, std::size_t max_bytes)
{
    if (!valid_mailbox(records)) {
        return Result<std::size_t>::failure(CodecError::INVALID_RECORD);
    }
    // The order of the same entries does not change their encoded size.
    return operational_json::measure(records, FIELDS, max_bytes);
}

} // namespace rots::persistence_codec
