#include "rots/storage_fs/player_files.h"
#include "player_paths.h"
#include "rots/persistence_codec/player_codec.h"
#include "storage_paths.h"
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
    using detail::KEY_PREFIX;
    using detail::valid;
    using detail::vault_path;
    // Owner-only file that creates missing parents and may replace an existing target.
    constexpr WriteOptions PRIVATE_WRITE { FileAccess::PRIVATE, true, false };
    // Shortest account name the server accepts (MIN_ACCOUNT_NAME_LENGTH).
    constexpr std::size_t MIN_ACCOUNT_NAME = 3;

    // Abort the batch and return reason as the failure.
    StoreStatus reject(TransactionGuard& batch, StoreError reason = StoreError::INVALID_ARGUMENT)
    {
        batch.abort();
        return StoreStatus::failure(reason);
    }

    // Read key, seeing the batch's staged bytes when one is given.
    StoreResult<std::string> read_bytes(
        const AtomicFileStore& files, const disk::path& key, const TransactionGuard* batch)
    {
        if (batch) {
            return files.read_for_update(*batch, key);
        }
        return files.read(key);
    }

    // Read and decode key, seeing the batch's staged bytes when one is given.
    // Bytes that do not decode are CORRUPT_DATA.
    template <class Record>
    StoreResult<Record> load(const AtomicFileStore& files, const disk::path& key,
        Result<Record> (*decode)(std::string_view), const TransactionGuard* batch = nullptr)
    {
        const auto bytes = read_bytes(files, key, batch);
        if (!bytes) {
            return StoreResult<Record>::failure(*bytes.error());
        }
        const auto record = decode(*bytes.value());
        if (!record) {
            return StoreResult<Record>::failure(StoreError::CORRUPT_DATA);
        }
        return StoreResult<Record>::success(*record.value());
    }

    // The character record itself, without which its other files are orphans.
    constexpr std::string_view CHARACTER_SUFFIX = ".character.json";
    // Every file owned by a character, including the opaque migration backup.
    constexpr std::string_view CHARACTER_ASSETS[] = {
        CHARACTER_SUFFIX, ".objects.json", ".exploits.json", ".migration.json"
    };

    // Load a character, requiring its stored name to match key and its ID to be nonzero.
    StoreResult<CharacterRecord> character_at(
        const AtomicFileStore& files, CharacterKey key, const TransactionGuard* batch = nullptr)
    {
        using Response = StoreResult<CharacterRecord>;
        if (!valid(key)) {
            return Response::failure(StoreError::INVALID_ARGUMENT);
        }
        const auto path = asset(key, ".character.json");
        auto loaded = load(files, path, decode_character, batch);
        if (loaded
            && (normalize(loaded.value()->name) != normalize(key.name)
                || !loaded.value()->persistent_id.value())) {
            return Response::failure(StoreError::CORRUPT_DATA);
        }
        return loaded;
    }

    // Stage encoded bytes, or abort the batch if encoding failed.
    StoreStatus stage(AtomicFileStore& files, TransactionGuard& batch, const disk::path& key,
        const Result<std::string>& encoded)
    {
        if (!encoded) {
            return reject(batch);
        }
        return files.stage(batch, key, *encoded.value(), PRIVATE_WRITE);
    }

    // Vault file name for a side, or empty for an unknown one.
    std::string_view partition(VaultStore::Side side)
    {
        switch (side) {
        case VaultStore::Side::LIGHT:
            return "vault_light.json";
        case VaultStore::Side::DARK:
            return "vault_dark.json";
        case VaultStore::Side::THIRD:
            return "vault_third.json";
        }
        return { };
    }

    // Succeed for an ID in the legacy range or already issued. Abort the batch for any other
    // ID, or when the issued range cannot be read.
    StoreStatus issued(const AtomicFileStore& files, TransactionGuard& batch, std::uint64_t number)
    {
        if (number > detail::LEGACY_LIMIT) {
            const auto limit = detail::high_water(files);
            if (!limit) {
                return reject(batch, *limit.error());
            }

            if (number > *limit.value()) {
                return reject(batch, StoreError::CONFLICT);
            }
        }
        return StoreStatus::success({ });
    }

    // True for a normalized account name of at least the minimum length.
    bool canonical_name(std::string_view name)
    {
        return name.size() >= MIN_ACCOUNT_NAME && valid_name(name);
    }
} // namespace

StoreResult<AccountRecord> PlayerFiles::load_by_email(std::string_view normalized_email) const
{
    if (!valid_email(normalized_email)) {
        return StoreResult<AccountRecord>::failure(StoreError::INVALID_ARGUMENT);
    }
    const auto path = account_directory(normalized_email) / "account.json";
    auto loaded = load(files, path, decode_account);
    if (loaded && loaded.value()->normalized_email != normalized_email) {
        return StoreResult<AccountRecord>::failure(StoreError::CORRUPT_DATA);
    }
    return loaded;
}

StoreStatus PlayerFiles::save(TransactionGuard& batch, const AccountRecord& account)
{
    if (!valid_email(account.normalized_email) || !canonical_name(account.account_name)) {
        return reject(batch);
    }
    const auto previous = load_by_email(account.normalized_email);
    if (!previous && *previous.error() != StoreError::NOT_FOUND) {
        return reject(batch, *previous.error());
    }

    if (previous && previous.value()->account_name != account.account_name) {
        return reject(batch, StoreError::CONFLICT);
    }
    const auto path = account_directory(account.normalized_email) / "account.json";
    const auto encoded = encode_account(account);
    return stage(files, batch, path, encoded);
}

StoreResult<std::vector<AccountRecord>> PlayerFiles::list_all() const
{
    using Response = StoreResult<std::vector<AccountRecord>>;
    const auto entries = files.list("accounts");
    if (!entries) {
        if (*entries.error() == StoreError::NOT_FOUND && files.list()) {
            return Response::success({ });
        }
        return Response::failure(*entries.error());
    }
    std::vector<AccountRecord> accounts;
    std::set<std::string> names;
    const auto& directories = *entries.value();
    for (const auto& entry : directories) {
        const auto leaf = entry.key.filename().string();
        if (!entry.directory || leaf.find(KEY_PREFIX) != 0) {
            return Response::failure(StoreError::CORRUPT_DATA);
        }
        const auto email = leaf.substr(KEY_PREFIX.size());
        if (!valid_email(email)) {
            return Response::failure(StoreError::CORRUPT_DATA);
        }
        const auto account = load_by_email(email);
        if (!account) {
            if (*account.error() == StoreError::NOT_FOUND) {
                return Response::failure(StoreError::CORRUPT_DATA);
            }
            return Response::failure(*account.error());
        }

        if (!names.insert(account.value()->account_name).second) {
            return Response::failure(StoreError::CONFLICT);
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
        return StoreResult<InventoryBundleRecord>::failure(StoreError::INVALID_ARGUMENT);
    }
    const auto path = asset(key, ".objects.json");
    return load(files, path, decode_inventory);
}

StoreStatus PlayerFiles::save_character(
    TransactionGuard& batch, std::string_view owner_email, const CharacterRecord& character)
{
    const CharacterKey key { owner_email, character.name };
    if (!valid(key) || !character.persistent_id.value()) {
        return reject(batch);
    }
    const auto previous = load_character(key);
    if (!previous && *previous.error() != StoreError::NOT_FOUND) {
        return reject(batch, *previous.error());
    }

    if (previous && previous.value()->persistent_id != character.persistent_id) {
        return reject(batch, StoreError::CONFLICT);
    }

    if (!previous) {
        for (const auto suffix : CHARACTER_ASSETS) {
            if (suffix == CHARACTER_SUFFIX) {
                continue;
            }
            const auto orphan_path = asset(key, suffix);
            const auto orphan = files.read_for_update(batch, orphan_path);
            if (orphan) {
                return reject(batch, StoreError::CONFLICT);
            }

            if (*orphan.error() != StoreError::NOT_FOUND) {
                return reject(batch, *orphan.error());
            }
        }
    }
    const auto owner = referenced_id(character.owner);
    const auto largest = std::max(character.persistent_id.value(), owner);
    const auto allowed = issued(files, batch, largest);
    if (!allowed) {
        return allowed;
    }
    const auto path = asset(key, ".character.json");
    const auto encoded = encode_character(character);
    const auto staged = stage(files, batch, path, encoded);
    if (staged) {
        detail::mark_validated_character(files, batch, path);
    }
    return staged;
}

StoreStatus PlayerFiles::save_inventory(
    TransactionGuard& batch, CharacterKey key, const InventoryBundleRecord& inventory)
{
    if (!valid(key)) {
        return reject(batch);
    }
    const auto character_path = asset(key, CHARACTER_SUFFIX);
    if (!detail::has_validated_character(files, batch, character_path)) {
        const auto character = character_at(files, key, &batch);
        if (!character) {
            return reject(batch, *character.error());
        }
    }
    const auto loader = detail::largest_loader(inventory);
    const auto allowed = issued(files, batch, loader);
    if (!allowed) {
        return allowed;
    }
    const auto path = asset(key, ".objects.json");
    const auto encoded = encode_inventory(inventory);
    return stage(files, batch, path, encoded);
}

StoreStatus PlayerFiles::reserve_unsaved(TransactionGuard& batch, CharacterKey key)
{
    if (!valid(key)) {
        return reject(batch);
    }
    for (const auto suffix : CHARACTER_ASSETS) {
        const auto path = asset(key, suffix);
        const auto existing = files.read(path);
        if (existing) {
            return reject(batch, StoreError::CONFLICT);
        }
        if (*existing.error() != StoreError::NOT_FOUND) {
            return reject(batch, *existing.error());
        }
        const auto reserved = files.reserve_absent(batch, path);
        if (!reserved) {
            return reserved;
        }
    }
    return StoreStatus::success({ });
}

StoreStatus PlayerFiles::delete_character(
    TransactionGuard& batch, CharacterKey key, Removal removal)
{
    if (!valid(key) || (removal != Removal::ARCHIVE && removal != Removal::ERASE)) {
        return reject(batch);
    }
    disk::path archive;
    if (removal == Removal::ARCHIVE) {
        const auto character = load_character(key);
        if (!character) {
            return reject(batch, *character.error());
        }
        archive = disk::path("archive") / std::to_string(character.value()->persistent_id.value());
    }

    for (const auto suffix : CHARACTER_ASSETS) {
        const auto path = asset(key, suffix);
        const auto existing = files.read(path);
        if (!existing) {
            if (*existing.error() == StoreError::NOT_FOUND && suffix != CHARACTER_SUFFIX) {
                const auto reserved = files.reserve_absent(batch, path);
                if (!reserved) {
                    return reserved;
                }

                if (removal == Removal::ARCHIVE) {
                    // An asset this character lacks must be absent from the archive too,
                    // or a leftover would look like part of this archive.
                    const auto destination = archive / path;
                    const auto archived = files.read(destination);
                    if (archived) {
                        return reject(batch, StoreError::CONFLICT);
                    }

                    if (*archived.error() != StoreError::NOT_FOUND) {
                        return reject(batch, *archived.error());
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

        if (removal == Removal::ARCHIVE) {
            const auto archived = files.stage(
                batch, archive / path, *existing.value(), detail::PRIVATE_CREATE);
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
    const auto& owners = *accounts.value();
    for (const auto& account : owners) {
        const auto& email = account.normalized_email;
        const auto directory = account_directory(email);
        const auto entries = files.list(directory);
        if (!entries) {
            return Response::failure(*entries.error());
        }
        const auto& assets = *entries.value();
        for (const auto& entry : assets) {
            const auto leaf = entry.key.filename().string();
            constexpr std::string_view suffix = ".character.json";
            if (leaf.size() < suffix.size()) {
                continue;
            }
            const auto ending = leaf.substr(leaf.size() - suffix.size());
            if (normalize(ending) != suffix) {
                continue;
            }
            constexpr auto affixes = KEY_PREFIX.size() + suffix.size();
            if (leaf.size() <= affixes || leaf.find(KEY_PREFIX) != 0) {
                return Response::failure(StoreError::CORRUPT_DATA);
            }
            const auto name = leaf.substr(KEY_PREFIX.size(), leaf.size() - affixes);
            const CharacterKey key { email, name };
            if (entry.directory || !valid(key) || asset(key, suffix) != entry.key) {
                return Response::failure(StoreError::CORRUPT_DATA);
            }
            const auto character = load_character(key);
            if (!character) {
                return Response::failure(*character.error());
            }
            const auto& record = *character.value();
            if (!names.insert(name).second
                || !identities.insert(record.persistent_id.value()).second) {
                return Response::failure(StoreError::CONFLICT);
            }
            result.push_back({ record.persistent_id, record.name, record.level, email });
        }
    }
    return Response::success(std::move(result));
}

StoreResult<BankVaultRecord> PlayerFiles::load_vault(
    std::string_view normalized_account_name, Side side) const
{
    const auto leaf = partition(side);
    if (!canonical_name(normalized_account_name) || leaf.empty()) {
        return StoreResult<BankVaultRecord>::failure(StoreError::INVALID_ARGUMENT);
    }
    const auto path = vault_path(normalized_account_name, leaf);
    return load(files, path, decode_vault);
}

StoreStatus PlayerFiles::save_vault(TransactionGuard& batch,
    std::string_view normalized_account_name, Side side, const BankVaultRecord& vault)
{
    const auto leaf = partition(side);
    if (!canonical_name(normalized_account_name) || leaf.empty()) {
        return reject(batch);
    }
    const auto loader = detail::largest_loader(vault);
    const auto allowed = issued(files, batch, loader);
    if (!allowed) {
        return allowed;
    }
    const auto path = vault_path(normalized_account_name, leaf);
    const auto encoded = encode_vault(vault);
    return stage(files, batch, path, encoded);
}

StoreResult<ExploitHistory> PlayerFiles::load_history(CharacterKey key) const
{
    if (!valid(key)) {
        return StoreResult<ExploitHistory>::failure(StoreError::INVALID_ARGUMENT);
    }
    const auto path = asset(key, ".exploits.json");
    return load(files, path, decode_exploits);
}

StoreStatus PlayerFiles::append(
    TransactionGuard& batch, CharacterKey key, const std::vector<ExploitEntry>& events)
{
    if (events.empty() || !valid(key)) {
        return reject(batch);
    }
    const auto character_path = asset(key, CHARACTER_SUFFIX);
    if (!detail::has_validated_character(files, batch, character_path)) {
        const auto character = character_at(files, key, &batch);
        if (!character) {
            return reject(batch, *character.error());
        }
    }
    const auto previous = load_history(key);
    if (!previous && *previous.error() != StoreError::NOT_FOUND) {
        return reject(batch, *previous.error());
    }
    ExploitHistory history;
    if (previous) {
        history = *previous.value();
    }
    history.entries.insert(history.entries.begin(), events.begin(), events.end());
    std::uint64_t largest = 0;
    for (const auto& event : history.entries) {
        const auto victim = referenced_id(event.victim);
        largest = std::max(largest, victim);
    }
    const auto allowed = issued(files, batch, largest);
    if (!allowed) {
        return allowed;
    }
    const auto path = asset(key, ".exploits.json");
    const auto encoded = encode_exploits(history);
    return stage(files, batch, path, encoded);
}
} // namespace rots::storage_fs
