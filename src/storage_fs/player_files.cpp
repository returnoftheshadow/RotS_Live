#include "rots/storage_fs/player_files.h"
#include "player_paths.h"
#include "rots/persistence_codec/player_codec.h"
#include <algorithm>
#include <set>

namespace rots::storage_fs {
using namespace storage_ports;
using namespace persistence_dto;
using namespace persistence_codec;
namespace disk = std::filesystem;
namespace {
    using detail::account_directory;
    using detail::asset;
    using detail::valid;
    using detail::vault_path;
    constexpr WriteOptions PRIVATE_WRITE { FileAccess::Private, true, false };
    StoreStatus reject(TransactionGuard& batch, StoreError reason = StoreError::InvalidArgument)
    {
        batch.abort();
        return StoreStatus::failure(reason);
    }

    template <class Record>
    StoreResult<Record> load(const AtomicFileStore& files, const disk::path& key, Result<Record> (*decode)(std::string_view), const TransactionGuard* batch = nullptr)
    {
        const auto bytes = batch ? files.read_for_update(*batch, key) : files.read(key);
        if (!bytes) {
            return StoreResult<Record>::failure(*bytes.error());
        }
        const auto record = decode(*bytes.value());
        if (!record) {
            return StoreResult<Record>::failure(StoreError::CorruptData);
        }
        return StoreResult<Record>::success(*record.value());
    }

    StoreResult<CharacterRecord> character_at(const AtomicFileStore& files, CharacterKey key, const TransactionGuard* batch = nullptr)
    {
        using Response = StoreResult<CharacterRecord>;
        if (!valid(key)) {
            return Response::failure(StoreError::InvalidArgument);
        }
        auto loaded = load(files, asset(key, ".character.json"), decode_character, batch);
        if (loaded && (normalize(loaded.value()->name) != normalize(key.name) || !loaded.value()->persistent_id.value())) {
            return Response::failure(StoreError::CorruptData);
        }
        return loaded;
    }

    StoreStatus stage(AtomicFileStore& files, TransactionGuard& batch, const disk::path& key, const Result<std::string>& encoded)
    {
        if (!encoded) {
            return reject(batch);
        }
        return files.stage(batch, key, *encoded.value(), PRIVATE_WRITE);
    }

    std::string_view partition(VaultStore::Side side)
    {
        switch (side) {
        case VaultStore::Side::Light:
            return "vault_light.json";
        case VaultStore::Side::Dark:
            return "vault_dark.json";
        case VaultStore::Side::Third:
            return "vault_third.json";
        }
        return { };
    }

    StoreStatus issued(const AtomicFileStore& files, TransactionGuard& batch, std::uint64_t number)
    {
        if (number > detail::LEGACY_LIMIT) {
            const auto limit = detail::high_water(files);
            if (!limit || number > *limit.value()) {
                return reject(batch, limit ? StoreError::Conflict : *limit.error());
            }
        }
        return StoreStatus::success({ });
    }

    bool canonical_name(std::string_view name)
    {
        return name.size() >= 3 && valid_name(name);
    }
} // namespace

StoreResult<AccountRecord> PlayerFiles::load_by_email(std::string_view email) const
{
    if (!valid_email(email)) {
        return StoreResult<AccountRecord>::failure(StoreError::InvalidArgument);
    }
    auto loaded = load(files, account_directory(email) / "account.json", decode_account);
    if (loaded && loaded.value()->normalized_email != email) {
        return StoreResult<AccountRecord>::failure(StoreError::CorruptData);
    }
    return loaded;
}

StoreStatus PlayerFiles::save(TransactionGuard& batch, const AccountRecord& account)
{
    if (!valid_email(account.normalized_email) || !canonical_name(account.account_name)) {
        return reject(batch);
    }
    const auto previous = load_by_email(account.normalized_email);
    if (!previous && *previous.error() != StoreError::NotFound) {
        return reject(batch, *previous.error());
    }
    if (previous && previous.value()->account_name != account.account_name) {
        return reject(batch, StoreError::Conflict);
    }
    return stage(files, batch, account_directory(account.normalized_email) / "account.json", encode_account(account));
}

StoreResult<std::vector<AccountRecord>> PlayerFiles::list_all() const
{
    using Response = StoreResult<std::vector<AccountRecord>>;
    const auto entries = files.list("accounts");
    if (!entries) {
        if (*entries.error() == StoreError::NotFound && files.list()) {
            return Response::success({ });
        }
        return Response::failure(*entries.error());
    }
    std::vector<AccountRecord> accounts;
    std::set<std::string> names;
    for (const auto& entry : *entries.value()) {
        const auto leaf = entry.key.filename().string();
        if (!entry.directory || leaf.find("u-") != 0 || !valid_email(leaf.substr(2))) {
            return Response::failure(StoreError::CorruptData);
        }
        const auto account = load_by_email(leaf.substr(2));
        if (!account) {
            return Response::failure(*account.error() == StoreError::NotFound ? StoreError::CorruptData : *account.error());
        }
        if (!names.insert(account.value()->account_name).second) {
            return Response::failure(StoreError::Conflict);
        }
        accounts.push_back(*account.value());
    }
    return Response::success(std::move(accounts));
}

StoreResult<CharacterRecord> PlayerFiles::load_character(CharacterKey key) const
{
    return character_at(files, key);
}

StoreResult<InventoryBundleRecord> PlayerFiles::load_inventory(CharacterKey key) const
{
    if (!valid(key)) {
        return StoreResult<InventoryBundleRecord>::failure(StoreError::InvalidArgument);
    }
    return load(files, asset(key, ".objects.json"), decode_inventory);
}

StoreStatus PlayerFiles::save_character(TransactionGuard& batch, std::string_view email, const CharacterRecord& character)
{
    const CharacterKey key { email, character.name };
    if (!valid(key) || !character.persistent_id.value()) {
        return reject(batch);
    }
    const auto previous = load_character(key);
    if (!previous && *previous.error() != StoreError::NotFound) {
        return reject(batch, *previous.error());
    }
    if (previous && previous.value()->persistent_id != character.persistent_id) {
        return reject(batch, StoreError::Conflict);
    }
    if (!previous) {
        for (const std::string_view suffix : { ".objects.json", ".exploits.json", ".migration.json" }) {
            const auto orphan = files.read_for_update(batch, asset(key, suffix));
            if (orphan || *orphan.error() != StoreError::NotFound) {
                return reject(batch, orphan ? StoreError::Conflict : *orphan.error());
            }
        }
    }
    const auto allowed = issued(files, batch, std::max(character.persistent_id.value(), referenced_id(character.owner)));
    if (!allowed) {
        return allowed;
    }
    return stage(files, batch, asset(key, ".character.json"), encode_character(character));
}

StoreStatus PlayerFiles::save_inventory(TransactionGuard& batch, CharacterKey key, const InventoryBundleRecord& inventory)
{
    const auto character = character_at(files, key, &batch);
    if (!character) {
        return reject(batch, *character.error());
    }
    const auto allowed = issued(files, batch, detail::largest_loader(inventory));
    if (!allowed) {
        return allowed;
    }
    return stage(files, batch, asset(key, ".objects.json"), encode_inventory(inventory));
}

StoreStatus PlayerFiles::delete_character(TransactionGuard& batch, CharacterKey key, Removal removal)
{
    if (!valid(key) || (removal != Removal::Archive && removal != Removal::Erase)) {
        return reject(batch);
    }
    disk::path archive;
    if (removal == Removal::Archive) {
        const auto character = load_character(key);
        if (!character) {
            return reject(batch, *character.error());
        }
        archive = disk::path("archive") / std::to_string(character.value()->persistent_id.value());
    }
    for (const std::string_view suffix : { ".character.json", ".objects.json", ".exploits.json", ".migration.json" }) {
        const auto path = asset(key, suffix);
        const auto existing = files.read(path);
        if (!existing) {
            if (*existing.error() == StoreError::NotFound && suffix != ".character.json") {
                const auto reserved = files.reserve_absent(batch, path);
                if (!reserved) {
                    return reserved;
                }
                if (removal == Removal::Archive) {
                    // A stale sidecar must never attach to a different character
                    // with the same name. Reserve missing archive paths as a set.
                    const auto destination = archive / path;
                    const auto archived = files.read(destination);
                    if (archived || *archived.error() != StoreError::NotFound) {
                        return reject(batch, archived ? StoreError::Conflict : *archived.error());
                    }
                    const auto claimed = files.reserve_absent(batch, destination);
                    if (!claimed) {
                        return claimed;
                    }
                }
                continue;
            }
            return reject(batch, *existing.error());
        }
        if (removal == Removal::Archive) {
            const auto archived = files.stage(batch, archive / path, *existing.value(), { FileAccess::Private, true, true });
            if (!archived) {
                return archived;
            }
        }
        const auto erased = files.stage_erase(batch, path);
        if (!erased) {
            return erased;
        }
    }
    return StoreStatus::success({ });
}

StoreResult<std::vector<PlayerFiles::Summary>> PlayerFiles::scan_summaries() const
{
    using Response = StoreResult<std::vector<Summary>>;
    const auto accounts = list_all();
    if (!accounts) {
        return Response::failure(*accounts.error());
    }
    std::set<std::string> names;
    std::set<std::uint64_t> identities;
    std::vector<Summary> result;
    for (const auto& account : *accounts.value()) {
        const auto& email = account.normalized_email;
        const auto entries = files.list(account_directory(email));
        if (!entries) {
            return Response::failure(*entries.error());
        }
        for (const auto& entry : *entries.value()) {
            const auto leaf = entry.key.filename().string();
            constexpr std::string_view suffix = ".character.json";
            if (leaf.size() < suffix.size() || normalize(leaf.substr(leaf.size() - suffix.size())) != suffix) {
                continue;
            }
            if (leaf.size() <= 2 + suffix.size() || leaf.find("u-") != 0) {
                return Response::failure(StoreError::CorruptData);
            }
            const auto name = leaf.substr(2, leaf.size() - 2 - suffix.size());
            const CharacterKey key { email, name };
            if (entry.directory || !valid(key) || asset(key, suffix) != entry.key) {
                return Response::failure(StoreError::CorruptData);
            }
            const auto character = load_character(key);
            if (!character) {
                return Response::failure(*character.error());
            }
            const auto& record = *character.value();
            if (!names.insert(name).second || !identities.insert(record.persistent_id.value()).second) {
                return Response::failure(StoreError::Conflict);
            }
            result.push_back({ record.persistent_id, record.name, record.level });
        }
    }
    return Response::success(std::move(result));
}

StoreResult<BankVaultRecord> PlayerFiles::load_vault(std::string_view account, Side side) const
{
    if (!canonical_name(account) || partition(side).empty()) {
        return StoreResult<BankVaultRecord>::failure(StoreError::InvalidArgument);
    }
    return load(files, vault_path(account, partition(side)), decode_vault);
}

StoreStatus PlayerFiles::save_vault(TransactionGuard& batch, std::string_view account, Side side, const BankVaultRecord& vault)
{
    if (!canonical_name(account) || partition(side).empty()) {
        return reject(batch);
    }
    const auto allowed = issued(files, batch, detail::largest_loader(vault));
    if (!allowed) {
        return allowed;
    }
    return stage(files, batch, vault_path(account, partition(side)), encode_vault(vault));
}

StoreResult<ExploitHistory> PlayerFiles::load_history(CharacterKey key) const
{
    if (!valid(key)) {
        return StoreResult<ExploitHistory>::failure(StoreError::InvalidArgument);
    }
    return load(files, asset(key, ".exploits.json"), decode_exploits);
}

StoreStatus PlayerFiles::append(TransactionGuard& batch, CharacterKey key, const std::vector<ExploitEntry>& events)
{
    if (events.empty()) {
        return reject(batch);
    }
    const auto character = character_at(files, key, &batch);
    if (!character) {
        return reject(batch, *character.error());
    }
    const auto previous = load_history(key);
    if (!previous && *previous.error() != StoreError::NotFound) {
        return reject(batch, *previous.error());
    }
    ExploitHistory history = previous ? *previous.value() : ExploitHistory { };
    history.entries.insert(history.entries.begin(), events.begin(), events.end());
    std::uint64_t largest = 0;
    for (const auto& event : history.entries) {
        largest = std::max(largest, referenced_id(event.victim));
    }
    const auto allowed = issued(files, batch, largest);
    if (!allowed) {
        return allowed;
    }
    return stage(files, batch, asset(key, ".exploits.json"), encode_exploits(history));
}
} // namespace rots::storage_fs
