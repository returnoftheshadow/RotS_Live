#include "rots/storage_fs/player_files.h"
#include "player_paths.h"
#include "rots/persistence_codec/player_codec.h"
#include "rots/storage_fs/game_player_paths.h"
#include "rots/storage_keys/player_paths.h"
#include <algorithm>
#include <optional>
#include <set>

namespace rots::storage_fs {
using namespace storage_ports;
using namespace persistence_dto;
using namespace persistence_codec;
using storage_keys::CHARACTER_SUFFIX;
using storage_keys::EXPLOITS_SUFFIX;
using storage_keys::INVENTORY_SUFFIX;
using storage_keys::MIGRATION_SUFFIX;
using storage_keys::normalize;
using storage_keys::valid_email;
using storage_keys::valid_name;
namespace disk = std::filesystem;
namespace {
    using detail::account_directory;
    using detail::asset;
    using detail::valid;
    using detail::vault_path;
    // Owner-only file that creates missing parents and may replace an existing target.
    constexpr WriteOptions PRIVATE_WRITE { FileAccess::PRIVATE, true, false };
    // The record in each account's folder.
    constexpr std::string_view ACCOUNT_FILE = "account.json";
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
        const StoreResult<std::string> bytes = read_bytes(files, key, batch);
        if (!bytes) {
            return StoreResult<Record>::failure(*bytes.error());
        }
        const Result<Record> record = decode(*bytes.value());
        if (!record) {
            return StoreResult<Record>::failure(StoreError::CORRUPT_DATA);
        }
        return StoreResult<Record>::success(*record.value());
    }

    // Every file owned by a character, including the opaque migration backup. Without the first,
    // the others are orphans.
    constexpr std::string_view CHARACTER_ASSETS[] = {
        CHARACTER_SUFFIX, INVENTORY_SUFFIX, EXPLOITS_SUFFIX, MIGRATION_SUFFIX
    };

    // Load a character, requiring its stored name to match key and its ID to be nonzero.
    StoreResult<CharacterRecord> character_at(
        const AtomicFileStore& files, CharacterKey key, const TransactionGuard* batch = nullptr)
    {
        using Response = StoreResult<CharacterRecord>;
        if (!valid(key)) {
            return Response::failure(StoreError::INVALID_ARGUMENT);
        }
        const disk::path path = asset(key, CHARACTER_SUFFIX);
        Response loaded = load(files, path, decode_character, batch);
        if (loaded) {
            const std::string stored_name = normalize(loaded.value()->name);
            const std::string expected_name = normalize(key.name);
            if (stored_name != expected_name || !loaded.value()->persistent_id.value()) {
                return Response::failure(StoreError::CORRUPT_DATA);
            }
        }
        return loaded;
    }

    // Load an account, requiring its stored email to match the folder it is in.
    StoreResult<AccountRecord> account_at(const AtomicFileStore& files, std::string_view email)
    {
        const disk::path path = account_directory(email) / ACCOUNT_FILE;
        StoreResult<AccountRecord> loaded = load(files, path, decode_account);
        if (loaded && loaded.value()->normalized_email != email) {
            return StoreResult<AccountRecord>::failure(StoreError::CORRUPT_DATA);
        }
        return loaded;
    }

    // True for an entry the server passes over because its name starts with a dot.
    bool hidden(const disk::path& key)
    {
        const std::string leaf = key.filename().string();
        return leaf.front() == '.';
    }

    // Read the account that one entry of a letter folder holds, or nothing for an empty folder.
    StoreResult<std::optional<AccountRecord>> account_in(
        const AtomicFileStore& files, const DirectoryEntry& entry)
    {
        using Response = StoreResult<std::optional<AccountRecord>>;
        const std::string email = entry.key.filename().string();
        // The server still reads an old record beside the folders. Passing over one would hide an
        // account, and an import gives it a folder.
        if (!entry.directory || !valid_email(email) || account_directory(email) != entry.key) {
            return Response::failure(StoreError::CORRUPT_DATA);
        }

        const StoreResult<AccountRecord> account = account_at(files, email);
        if (account) {
            return Response::success(*account.value());
        }

        if (*account.error() != StoreError::NOT_FOUND) {
            return Response::failure(*account.error());
        }

        // A crash while an account is created can leave a completely empty folder. An import cannot
        // know that of a copy, and refuses one.
        const StoreResult<std::vector<DirectoryEntry>> contents = files.list_bounded(entry.key, 1);
        if (contents && contents.value()->empty()) {
            files.logger().log(diagnostic_log::Severity::WARNING,
                "storage accounts skipped an empty account folder");
            return Response::success(std::nullopt);
        }

        if (!contents && *contents.error() == StoreError::IO_FAILURE) {
            return Response::failure(StoreError::IO_FAILURE);
        }
        return Response::failure(StoreError::CORRUPT_DATA);
    }

    // The link an account has for a character, or null when it does not list one.
    // character_name must be normalized.
    const AccountRecord::Link* find_link(
        const AccountRecord& account, std::string_view character_name)
    {
        for (const AccountRecord::Link& link : account.character_links) {
            if (link.character_name == character_name) {
                return &link;
            }
        }
        return nullptr;
    }

    // The gear path a character's account gives, or the usual one when the account does not list the
    // character yet. An unreadable account fails, because guessing could hide the gear.
    // CORRUPT_DATA for a path that cannot be this character's.
    StoreResult<disk::path> linked_inventory_path(const AtomicFileStore& files, CharacterKey key)
    {
        using Response = StoreResult<disk::path>;
        const disk::path usual = asset(key, INVENTORY_SUFFIX);
        const StoreResult<AccountRecord> owner = account_at(files, key.owner_email);
        if (!owner) {
            if (*owner.error() == StoreError::NOT_FOUND) {
                return Response::success(usual);
            }
            return Response::failure(*owner.error());
        }

        const std::string name = normalize(key.name);
        const AccountRecord::Link* const link = find_link(*owner.value(), name);
        if (link == nullptr || link->object_path.empty()) {
            return Response::success(usual);
        }

        if (!owned_asset_path(link->object_path, name + INVENTORY_SUFFIX)) {
            return Response::failure(StoreError::CORRUPT_DATA);
        }
        return Response::success(account_directory(key.owner_email) / link->object_path);
    }

    // Where a character's gear is: its linked path, or the usual one when nothing is there, as after
    // an older copy of the account is put back.
    StoreResult<disk::path> inventory_path(const AtomicFileStore& files, CharacterKey key)
    {
        const disk::path usual = asset(key, INVENTORY_SUFFIX);
        StoreResult<disk::path> linked = linked_inventory_path(files, key);
        if (!linked || *linked.value() == usual) {
            return linked;
        }

        const StoreResult<std::string> gear = files.read(*linked.value());
        if (!gear && *gear.error() == StoreError::NOT_FOUND) {
            return StoreResult<disk::path>::success(usual);
        }
        return linked;
    }

    // Every place a character can have a file, the character itself first. Gear whose link names
    // another path has two, because a crash while the server moves it leaves both files.
    StoreResult<std::vector<disk::path>> asset_paths(const AtomicFileStore& files, CharacterKey key)
    {
        using Response = StoreResult<std::vector<disk::path>>;
        const StoreResult<disk::path> gear = linked_inventory_path(files, key);
        if (!gear) {
            return Response::failure(*gear.error());
        }

        std::vector<disk::path> paths;
        for (const std::string_view suffix : CHARACTER_ASSETS) {
            paths.push_back(asset(key, suffix));
        }

        if (std::find(paths.begin(), paths.end(), *gear.value()) == paths.end()) {
            paths.push_back(*gear.value());
        }
        return Response::success(std::move(paths));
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
            const StoreResult<std::uint64_t> limit = detail::high_water(files);
            if (!limit) {
                return reject(batch, *limit.error());
            }

            if (number > *limit.value()) {
                return reject(batch, StoreError::CONFLICT);
            }
        }
        return StoreStatus::success({ });
    }

    // Succeed unless updated names another gear path for a character, or no longer lists one, and
    // its gear would stay behind where nothing looks for it. Abort the batch otherwise.
    StoreStatus keeps_gear(const AtomicFileStore& files, TransactionGuard& batch,
        const AccountRecord& previous, const AccountRecord& updated)
    {
        for (const AccountRecord::Link& link : previous.character_links) {
            // Without a link, only the usual path is ever looked at.
            const std::string file = link.character_name + INVENTORY_SUFFIX;
            std::string updated_path = file;
            const AccountRecord::Link* const kept = find_link(updated, link.character_name);
            if (kept != nullptr) {
                updated_path = kept->object_path;
            }

            if (updated_path == link.object_path || !owned_asset_path(link.object_path, file)) {
                continue;
            }

            const disk::path old_path = account_directory(previous.normalized_email) / link.object_path;
            const StoreResult<std::string> gear = files.read_for_update(batch, old_path);
            if (gear) {
                return reject(batch, StoreError::CONFLICT);
            }

            if (*gear.error() != StoreError::NOT_FOUND) {
                return reject(batch, *gear.error());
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
    return account_at(files, normalized_email);
}

StoreStatus PlayerFiles::save(TransactionGuard& batch, const AccountRecord& account)
{
    if (!valid_email(account.normalized_email) || !canonical_name(account.account_name)) {
        return reject(batch);
    }
    const StoreResult<AccountRecord> previous = load_by_email(account.normalized_email);
    if (!previous && *previous.error() != StoreError::NOT_FOUND) {
        return reject(batch, *previous.error());
    }

    if (previous && previous.value()->account_name != account.account_name) {
        return reject(batch, StoreError::CONFLICT);
    }

    if (previous) {
        const StoreStatus kept = keeps_gear(files, batch, *previous.value(), account);
        if (!kept) {
            return kept;
        }
    }
    const disk::path path = account_directory(account.normalized_email) / ACCOUNT_FILE;
    const Result<std::string> encoded = encode_account(account);
    return stage(files, batch, path, encoded);
}

StoreResult<std::vector<AccountRecord>> PlayerFiles::list_all() const
{
    using Response = StoreResult<std::vector<AccountRecord>>;
    const StoreResult<std::vector<DirectoryEntry>> buckets = files.list("accounts");
    if (!buckets) {
        if (*buckets.error() == StoreError::NOT_FOUND) {
            const StoreResult<std::vector<DirectoryEntry>> root_entries = files.list();
            if (root_entries) {
                return Response::success({ });
            }
        }
        return Response::failure(*buckets.error());
    }

    std::vector<AccountRecord> accounts;
    std::set<std::string> names;
    for (const DirectoryEntry& bucket : *buckets.value()) {
        if (!bucket.directory || hidden(bucket.key)) {
            continue;
        }

        const StoreResult<std::vector<DirectoryEntry>> entries = files.list(bucket.key);
        if (!entries) {
            return Response::failure(*entries.error());
        }

        for (const DirectoryEntry& entry : *entries.value()) {
            if (hidden(entry.key) || (!entry.directory && entry.key.extension() != ".json")) {
                continue;
            }

            StoreResult<std::optional<AccountRecord>> account = account_in(files, entry);
            if (!account) {
                return Response::failure(*account.error());
            }

            if (!account.value()->has_value()) {
                continue;
            }

            const AccountRecord& record = **account.value();
            if (!names.insert(record.account_name).second) {
                return Response::failure(StoreError::CONFLICT);
            }
            accounts.push_back(record);
        }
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
    const StoreResult<disk::path> path = inventory_path(files, key);
    if (!path) {
        return StoreResult<InventoryBundleRecord>::failure(*path.error());
    }
    return load(files, *path.value(), decode_inventory);
}

StoreStatus PlayerFiles::save_character(
    TransactionGuard& batch, std::string_view owner_email, const CharacterRecord& character)
{
    const CharacterKey key { owner_email, character.name };
    if (!valid(key) || !character.persistent_id.value()) {
        return reject(batch);
    }
    const StoreResult<CharacterRecord> previous = load_character(key);
    if (!previous && *previous.error() != StoreError::NOT_FOUND) {
        return reject(batch, *previous.error());
    }

    if (previous && previous.value()->persistent_id != character.persistent_id) {
        return reject(batch, StoreError::CONFLICT);
    }

    if (!previous) {
        const StoreResult<std::vector<disk::path>> paths = asset_paths(files, key);
        if (!paths) {
            return reject(batch, *paths.error());
        }

        for (const disk::path& orphan_path : *paths.value()) {
            if (orphan_path == paths.value()->front()) {
                continue;
            }
            const StoreResult<std::string> orphan = files.read_for_update(batch, orphan_path);
            if (orphan) {
                return reject(batch, StoreError::CONFLICT);
            }

            if (*orphan.error() != StoreError::NOT_FOUND) {
                return reject(batch, *orphan.error());
            }
        }
    }
    const std::uint64_t character_id = character.persistent_id.value();
    const std::uint64_t owner = referenced_id(character.owner);
    const std::uint64_t largest = std::max(character_id, owner);
    const StoreStatus allowed = issued(files, batch, largest);
    if (!allowed) {
        return allowed;
    }
    const disk::path path = asset(key, CHARACTER_SUFFIX);
    const Result<std::string> encoded = encode_character(character);
    return stage(files, batch, path, encoded);
}

StoreStatus PlayerFiles::save_inventory(
    TransactionGuard& batch, CharacterKey key, const InventoryBundleRecord& inventory)
{
    const StoreResult<CharacterRecord> character = character_at(files, key, &batch);
    if (!character) {
        return reject(batch, *character.error());
    }
    const std::uint64_t loader = detail::largest_loader(inventory);
    const StoreStatus allowed = issued(files, batch, loader);
    if (!allowed) {
        return allowed;
    }
    const StoreResult<disk::path> linked = linked_inventory_path(files, key);
    if (!linked) {
        return reject(batch, *linked.error());
    }
    const disk::path usual = asset(key, INVENTORY_SUFFIX);
    const Result<std::string> encoded = encode_inventory(inventory);
    const StoreStatus staged = stage(files, batch, usual, encoded);
    if (!staged || *linked.value() == usual) {
        return staged;
    }
    return retire_gear_path(batch, key, *linked.value());
}

StoreStatus PlayerFiles::retire_gear_path(
    TransactionGuard& batch, CharacterKey key, const std::filesystem::path& old_path)
{
    const StoreResult<AccountRecord> owner = load_by_email(key.owner_email);
    if (!owner) {
        return reject(batch, *owner.error());
    }
    AccountRecord account = *owner.value();
    const std::string name = normalize(key.name);
    for (AccountRecord::Link& link : account.character_links) {
        if (link.character_name == name) {
            link.object_path = name + INVENTORY_SUFFIX;
        }
    }

    // Files are published in this order. The account comes before the removal, so that wherever a
    // crash stops the batch, the account names a file that exists.
    const disk::path account_path = account_directory(key.owner_email) / ACCOUNT_FILE;
    const Result<std::string> encoded = encode_account(account);
    const StoreStatus linked = stage(files, batch, account_path, encoded);
    if (!linked) {
        return linked;
    }

    const StoreResult<std::string> gear = files.read(old_path);
    if (gear) {
        return files.stage_erase(batch, old_path);
    }

    if (*gear.error() != StoreError::NOT_FOUND) {
        return reject(batch, *gear.error());
    }
    return StoreStatus::success({ });
}

StoreStatus PlayerFiles::rename_character(
    TransactionGuard& batch, CharacterKey key, const CharacterRecord& renamed)
{
    const StoreResult<CharacterRecord> previous = load_character(key);
    if (!previous) {
        return reject(batch, *previous.error());
    }

    const CharacterKey new_key { key.owner_email, renamed.name };
    const StoreResult<CharacterRecord> occupant = load_character(new_key);
    if (occupant || previous.value()->persistent_id != renamed.persistent_id) {
        return reject(batch, StoreError::CONFLICT);
    }

    if (*occupant.error() != StoreError::NOT_FOUND) {
        return reject(batch, *occupant.error());
    }

    // This also refuses a new name with leftover files.
    const StoreStatus saved = save_character(batch, key.owner_email, renamed);
    if (!saved) {
        return saved;
    }

    const StoreResult<disk::path> gear = inventory_path(files, key);
    if (!gear) {
        return reject(batch, *gear.error());
    }

    const disk::path usual_gear = asset(key, INVENTORY_SUFFIX);
    if (*gear.value() != usual_gear) {
        // With two files, only the character's next save can tell which is right.
        const StoreResult<std::string> second = files.read(usual_gear);
        if (second) {
            return reject(batch, StoreError::CONFLICT);
        }

        if (*second.error() != StoreError::NOT_FOUND) {
            return reject(batch, *second.error());
        }
    }

    for (const std::string_view suffix : CHARACTER_ASSETS) {
        disk::path old_path = asset(key, suffix);
        if (suffix == INVENTORY_SUFFIX) {
            old_path = *gear.value();
        }

        if (suffix != CHARACTER_SUFFIX) {
            const disk::path new_path = asset(new_key, suffix);
            const StoreResult<std::string> existing = files.read(old_path);
            if (!existing) {
                if (*existing.error() != StoreError::NOT_FOUND) {
                    return reject(batch, *existing.error());
                }

                for (const disk::path& path : { old_path, new_path }) {
                    const StoreStatus reserved = files.reserve_absent(batch, path);
                    if (!reserved) {
                        return reserved;
                    }
                }
                continue;
            }

            const StoreStatus moved
                = files.stage(batch, new_path, *existing.value(), detail::PRIVATE_CREATE);
            if (!moved) {
                return moved;
            }
        }

        const StoreStatus erased = files.stage_erase(batch, old_path);
        if (!erased) {
            return erased;
        }
    }
    return StoreStatus::success({ });
}

StoreStatus PlayerFiles::reserve_unsaved(TransactionGuard& batch, CharacterKey key)
{
    if (!valid(key)) {
        return reject(batch);
    }

    const StoreResult<std::vector<disk::path>> paths = asset_paths(files, key);
    if (!paths) {
        return reject(batch, *paths.error());
    }

    for (const disk::path& path : *paths.value()) {
        const StoreResult<std::string> existing = files.read(path);
        if (existing) {
            return reject(batch, StoreError::CONFLICT);
        }

        if (*existing.error() != StoreError::NOT_FOUND) {
            return reject(batch, *existing.error());
        }
        const StoreStatus reserved = files.reserve_absent(batch, path);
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
        const StoreResult<CharacterRecord> character = load_character(key);
        if (!character) {
            return reject(batch, *character.error());
        }
        archive = disk::path("archive") / std::to_string(character.value()->persistent_id.value());
    }

    const StoreResult<std::vector<disk::path>> paths = asset_paths(files, key);
    if (!paths) {
        return reject(batch, *paths.error());
    }

    for (const disk::path& path : *paths.value()) {
        const StoreResult<std::string> existing = files.read(path);
        if (!existing) {
            if (*existing.error() == StoreError::NOT_FOUND && path != paths.value()->front()) {
                const StoreStatus reserved = files.reserve_absent(batch, path);
                if (!reserved) {
                    return reserved;
                }

                if (removal == Removal::ARCHIVE) {
                    // An asset this character lacks must be absent from the archive too,
                    // or a leftover would look like part of this archive.
                    const disk::path destination = archive / path;
                    const StoreResult<std::string> archived = files.read(destination);
                    if (archived) {
                        return reject(batch, StoreError::CONFLICT);
                    }

                    if (*archived.error() != StoreError::NOT_FOUND) {
                        return reject(batch, *archived.error());
                    }
                    const StoreStatus claimed = files.reserve_absent(batch, destination);
                    if (!claimed) {
                        return claimed;
                    }
                }
                continue;
            }
            return reject(batch, *existing.error());
        }

        if (removal == Removal::ARCHIVE) {
            const StoreStatus archived = files.stage(
                batch, archive / path, *existing.value(), detail::PRIVATE_CREATE);
            if (!archived) {
                return archived;
            }
        }
        const StoreStatus erased = files.stage_erase(batch, path);
        if (!erased) {
            return erased;
        }
    }
    return StoreStatus::success({ });
}

StoreResult<std::vector<PlayerFiles::Summary>> PlayerFiles::scan_summaries() const
{
    using Response = StoreResult<std::vector<Summary>>;
    const StoreResult<std::vector<AccountRecord>> accounts = list_all();
    if (!accounts) {
        return Response::failure(*accounts.error());
    }
    std::set<std::string> names;
    std::set<std::uint64_t> identities;
    std::vector<Summary> result;
    const std::vector<AccountRecord>& owners = *accounts.value();
    for (const AccountRecord& account : owners) {
        const std::string& email = account.normalized_email;
        const disk::path directory = account_directory(email);
        const StoreResult<std::vector<DirectoryEntry>> entries = files.list(directory);
        if (!entries) {
            return Response::failure(*entries.error());
        }
        const std::vector<DirectoryEntry>& assets = *entries.value();
        for (const DirectoryEntry& entry : assets) {
            const disk::path filename = entry.key.filename();
            const std::string leaf = filename.string();
            constexpr std::string_view SUFFIX = CHARACTER_SUFFIX;
            if (leaf.size() < SUFFIX.size()) {
                continue;
            }
            const std::string ending = leaf.substr(leaf.size() - SUFFIX.size());
            if (normalize(ending) != SUFFIX) {
                continue;
            }
            const std::string name = leaf.substr(0, leaf.size() - SUFFIX.size());
            const CharacterKey key { email, name };
            if (entry.directory || !valid(key) || asset(key, SUFFIX) != entry.key) {
                return Response::failure(StoreError::CORRUPT_DATA);
            }
            const StoreResult<CharacterRecord> character = load_character(key);
            if (!character) {
                return Response::failure(*character.error());
            }
            const CharacterRecord& record = *character.value();
            const bool unique_name = names.insert(name).second;
            if (!unique_name) {
                return Response::failure(StoreError::CONFLICT);
            }

            const bool unique_id = identities.insert(record.persistent_id.value()).second;
            if (!unique_id) {
                return Response::failure(StoreError::CONFLICT);
            }
            result.push_back({ record.persistent_id, record.name, record.level, email });
        }
    }
    return Response::success(std::move(result));
}

StoreResult<BankVaultRecord> PlayerFiles::load_vault(
    std::string_view normalized_email, Side side) const
{
    const std::string_view leaf = partition(side);
    if (!valid_email(normalized_email) || leaf.empty()) {
        return StoreResult<BankVaultRecord>::failure(StoreError::INVALID_ARGUMENT);
    }
    const disk::path path = vault_path(normalized_email, leaf);
    return load(files, path, decode_vault);
}

StoreStatus PlayerFiles::save_vault(TransactionGuard& batch,
    std::string_view normalized_email, Side side, const BankVaultRecord& vault)
{
    const std::string_view leaf = partition(side);
    if (!valid_email(normalized_email) || leaf.empty()) {
        return reject(batch);
    }
    const std::uint64_t loader = detail::largest_loader(vault);
    const StoreStatus allowed = issued(files, batch, loader);
    if (!allowed) {
        return allowed;
    }
    const disk::path path = vault_path(normalized_email, leaf);
    const Result<std::string> encoded = encode_vault(vault);
    return stage(files, batch, path, encoded);
}

StoreResult<ExploitHistory> PlayerFiles::load_history(CharacterKey key) const
{
    if (!valid(key)) {
        return StoreResult<ExploitHistory>::failure(StoreError::INVALID_ARGUMENT);
    }
    const disk::path path = asset(key, EXPLOITS_SUFFIX);
    return load(files, path, decode_exploits);
}

StoreStatus PlayerFiles::append(
    TransactionGuard& batch, CharacterKey key, const std::vector<ExploitEntry>& events)
{
    if (events.empty()) {
        return reject(batch);
    }
    const StoreResult<CharacterRecord> character = character_at(files, key, &batch);
    if (!character) {
        return reject(batch, *character.error());
    }
    const StoreResult<ExploitHistory> previous = load_history(key);
    if (!previous && *previous.error() != StoreError::NOT_FOUND) {
        return reject(batch, *previous.error());
    }
    ExploitHistory history;
    if (previous) {
        history = *previous.value();
    }
    history.entries.insert(history.entries.begin(), events.begin(), events.end());
    std::uint64_t largest = 0;
    for (const ExploitEntry& event : history.entries) {
        const std::uint64_t victim = referenced_id(event.victim);
        largest = std::max(largest, victim);
    }
    const StoreStatus allowed = issued(files, batch, largest);
    if (!allowed) {
        return allowed;
    }
    const disk::path path = asset(key, EXPLOITS_SUFFIX);
    const Result<std::string> encoded = encode_exploits(history);
    return stage(files, batch, path, encoded);
}
} // namespace rots::storage_fs
