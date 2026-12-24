#include "rots/storage_fs/mail_files.h"
#include "operational_files.h"
#include "rots/persistence_codec/mail_codec.h"
#include <string>
#include <string_view>
#include <variant>

namespace rots::storage_fs {
using namespace storage_ports;
namespace {

    // Membership uses only the selected namespace. A present ID rules out name-only delivery.
    bool belongs_to(MailStore::Recipient recipient, const MailStore::Records& records)
    {
        const auto* identifier = std::get_if<domain_ids::PersistentId>(&recipient);
        for (const persistence_dto::MailMessage& letter : records.entries) {
            if (identifier) {
                if (letter.recipient != *identifier) {
                    return false;
                }
                continue;
            }

            if (letter.recipient) {
                return false;
            }

            const persistence_codec::Result<std::string> folded = persistence_codec::folded_name(letter.recipient_name);
            const std::string_view expected_name = std::get<std::string_view>(recipient);
            if (!folded || *folded.value() != expected_name) {
                return false;
            }
        }
        return true;
    }

} // namespace

std::filesystem::path mailbox_key(MailStore::Recipient recipient)
{
    if (const auto* identifier = std::get_if<domain_ids::PersistentId>(&recipient)) {
        const std::uint64_t number = identifier->value();
        if (number == 0) {
            return { };
        }
        return "mail/id-" + std::to_string(number) + ".json";
    }

    const std::string_view name = std::get<std::string_view>(recipient);
    const persistence_codec::Result<std::string> folded = persistence_codec::folded_name(name);
    if (!folded || *folded.value() != name) {
        return { };
    }

    constexpr std::string_view HEX = "0123456789abcdef";
    std::string path = "mail/name-";
    for (const unsigned char byte : name) {
        path.push_back(HEX[byte >> 4]);
        path.push_back(HEX[byte & 0x0f]);
    }
    path += ".json";
    return path;
}

MailFiles::MailFiles(AtomicFileStore& files, std::size_t max_bytes, WriteOptions options)
    : storage(files)
    , limit(max_bytes)
    , policy(options)
{
}

StoreResult<MailFiles::Records> MailFiles::load_mailbox(Recipient recipient) const
{
    const std::filesystem::path key = mailbox_key(recipient);
    if (key.empty()) {
        return StoreResult<Records>::failure(StoreError::INVALID_ARGUMENT);
    }

    StoreResult<persistence_codec::MailRecords> loaded = detail::load_records<Records>(storage, key, limit, persistence_codec::decode_mailbox);
    if (loaded && !belongs_to(recipient, *loaded.value())) {
        return StoreResult<Records>::failure(StoreError::CORRUPT_DATA);
    }
    return loaded;
}

StoreStatus MailFiles::save_mailbox(TransactionGuard& batch, Recipient recipient, const Records& records)
{
    const std::filesystem::path key = mailbox_key(recipient);
    if (key.empty() || !belongs_to(recipient, records)) {
        return detail::invalid_save(batch);
    }
    return detail::stage_records(storage, batch, key, records, limit, policy, persistence_codec::encode_mailbox);
}

} // namespace rots::storage_fs
