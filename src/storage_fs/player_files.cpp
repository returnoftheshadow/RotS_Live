#include "rots/storage_fs/player_files.h"
#include "player_paths.h"
#include "player_scan.h"
#include "rots/persistence_codec/player_codec.h"
#include "rots/storage_fs/game_player_paths.h"
#include "rots/storage_keys/player_paths.h"
#include "rots/text_formatting/ascii.h"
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
using storage_keys::normalize;
using storage_keys::valid_email;
using storage_keys::valid_name;
namespace disk = std::filesystem;
namespace {
    using detail::account_directory;
    using detail::ACCOUNT_FILE;
    using detail::asset;
    using detail::CHARACTER_ASSETS;
    using detail::find_link;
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

    // Return whatever stands at these paths now, unfinished writes included. Lists each folder once.
    // Fails when a folder is there but cannot be listed.
    StoreResult<std::vector<SurveyedEntry>> entries_at(
        const AtomicFileStore& files, const std::vector<disk::path>& paths)
    {
        using Response = StoreResult<std::vector<SurveyedEntry>>;
        std::set<disk::path> folders;
        for (const disk::path& path : paths) {
            folders.insert(path.parent_path());
        }

        std::vector<SurveyedEntry> found;
        for (const disk::path& folder : folders) {
            const Response entries = files.survey(folder);
            if (!entries) {
                if (*entries.error() == StoreError::NOT_FOUND) {
                    continue;
                }
                return entries;
            }

            for (const SurveyedEntry& entry : *entries.value()) {
                if (std::find(paths.begin(), paths.end(), entry.key) != paths.end()) {
                    found.push_back(entry);
                }
            }
        }
        return Response::success(std::move(found));
    }

    bool any_unfinished(const std::vector<SurveyedEntry>& entries)
    {
        return std::any_of(entries.begin(), entries.end(), [](const SurveyedEntry& entry) -> bool {
            return entry.kind == EntryKind::RESERVATION;
        });
    }

    // Return why the file at path could not be read for reason. A folder, link or device there is
    // damage, though the store reports it like a call it cannot accept.
    StoreError character_file_error(
        const AtomicFileStore& files, const disk::path& path, StoreError reason)
    {
        if (reason != StoreError::INVALID_ARGUMENT) {
            return reason;
        }

        const StoreResult<std::vector<SurveyedEntry>> found = entries_at(files, { path });
        const bool damaged = found
            && std::any_of(found.value()->begin(), found.value()->end(),
                [](const SurveyedEntry& entry) -> bool {
                    return entry.kind == EntryKind::FOLDER || entry.kind == EntryKind::LINK
                        || entry.kind == EntryKind::OTHER;
                });
        if (damaged) {
            return StoreError::CORRUPT_DATA;
        }
        return reason;
    }

    // Load a character, requiring its ID to be nonzero, whatever IDs the server can hold. A file
    // that holds another name is used under key's, in lower case with a capital first letter.
    StoreResult<CharacterRecord> decoded_character(
        const AtomicFileStore& files, CharacterKey key, const TransactionGuard* batch = nullptr)
    {
        using Response = StoreResult<CharacterRecord>;
        if (!valid(key)) {
            return Response::failure(StoreError::INVALID_ARGUMENT);
        }
        const disk::path path = asset(key, CHARACTER_SUFFIX);
        Response loaded = load(files, path, decode_character, batch);
        if (!loaded) {
            const StoreError reason = character_file_error(files, path, *loaded.error());
            return Response::failure(reason);
        }

        if (!loaded.value()->persistent_id.value()) {
            return Response::failure(StoreError::CORRUPT_DATA);
        }

        std::string expected_name = normalize(key.name);
        if (normalize(loaded.value()->name) == expected_name) {
            return loaded;
        }
        CharacterRecord renamed = *loaded.value();
        expected_name.front() = ascii::to_upper(expected_name.front());
        renamed.name = std::move(expected_name);
        return Response::success(std::move(renamed));
    }

    // Return the higher one of the IDs a character's own record gives: its own and its owner's.
    std::uint64_t largest_id(const CharacterRecord& character)
    {
        const std::uint64_t character_id = character.persistent_id.value();
        const std::uint64_t owner_id = referenced_id(character.owner);
        return std::max(character_id, owner_id);
    }

    // Load a character that could be saved again. One with an ID above the server's limit is
    // CORRUPT_DATA.
    StoreResult<CharacterRecord> character_at(
        const AtomicFileStore& files, CharacterKey key, const TransactionGuard* batch = nullptr)
    {
        StoreResult<CharacterRecord> loaded = decoded_character(files, key, batch);
        if (loaded && largest_id(*loaded.value()) > detail::LEGACY_LIMIT) {
            return StoreResult<CharacterRecord>::failure(StoreError::CORRUPT_DATA);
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
        const std::optional<disk::path> linked = detail::linked_gear_path(*owner.value(), name);
        if (!linked) {
            return Response::failure(StoreError::CORRUPT_DATA);
        }
        return Response::success(*linked);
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

    // Succeed when no unfinished write lies beside one of these files. Abort the batch with
    // CONFLICT otherwise.
    StoreStatus no_unfinished_write(const AtomicFileStore& files, TransactionGuard& batch,
        const std::vector<disk::path>& paths)
    {
        const StoreResult<std::vector<SurveyedEntry>> found = entries_at(files, paths);
        if (!found) {
            return reject(batch, *found.error());
        }

        if (any_unfinished(*found.value())) {
            return reject(batch, StoreError::CONFLICT);
        }
        return StoreStatus::success({ });
    }

    // Succeed when the folder of a new account is missing or holds nothing of an earlier one. Abort
    // the batch otherwise.
    StoreStatus folder_is_free(
        const AtomicFileStore& files, TransactionGuard& batch, std::string_view email)
    {
        const StoreResult<std::vector<SurveyedEntry>> entries = files.survey(account_directory(email));
        if (entries && !detail::holds_no_account(*entries.value())) {
            return reject(batch, StoreError::CONFLICT);
        }

        if (!entries && *entries.error() != StoreError::NOT_FOUND) {
            return reject(batch, *entries.error());
        }
        return StoreStatus::success({ });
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
            return detail::LIGHT_VAULT_FILE;
        case VaultStore::Side::DARK:
            return detail::DARK_VAULT_FILE;
        case VaultStore::Side::THIRD:
            return detail::THIRD_VAULT_FILE;
        }
        return { };
    }

    // Succeed for a player ID the server can hold. Abort the batch for a higher one.
    StoreStatus fits_server(TransactionGuard& batch, std::uint64_t player_id)
    {
        if (player_id > detail::LEGACY_LIMIT) {
            return reject(batch, StoreError::CONFLICT);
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
    } else {
        const StoreStatus allowed = folder_is_free(files, batch, account.normalized_email);
        if (!allowed) {
            return allowed;
        }
    }
    const disk::path path = account_directory(account.normalized_email) / ACCOUNT_FILE;
    const Result<std::string> encoded = encode_account(account);
    return stage(files, batch, path, encoded);
}

StoreResult<PlayerFiles::AccountScan> PlayerFiles::scan_accounts() const
{
    detail::PlayerScan scan(files);
    return scan.accounts();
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
    StoreResult<InventoryBundleRecord> inventory = load(files, *path.value(), decode_inventory);
    if (inventory && detail::largest_loader(*inventory.value()) > detail::LEGACY_LIMIT) {
        return StoreResult<InventoryBundleRecord>::failure(StoreError::CORRUPT_DATA);
    }
    return inventory;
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

        const StoreStatus writable = no_unfinished_write(files, batch, *paths.value());
        if (!writable) {
            return writable;
        }
    }
    const StoreStatus allowed = fits_server(batch, largest_id(character));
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
    const StoreStatus allowed = fits_server(batch, loader);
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
    if (!valid(key)) {
        return reject(batch);
    }

    const StoreResult<std::vector<disk::path>> paths = asset_paths(files, key);
    if (!paths) {
        return reject(batch, *paths.error());
    }

    const StoreStatus movable = no_unfinished_write(files, batch, *paths.value());
    if (!movable) {
        return movable;
    }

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
    return no_unfinished_write(files, batch, *paths.value());
}

StoreStatus PlayerFiles::delete_character(
    TransactionGuard& batch, CharacterKey key, Removal removal)
{
    if (!valid(key) || (removal != Removal::ARCHIVE && removal != Removal::ERASE)) {
        return reject(batch);
    }
    const StoreResult<std::vector<disk::path>> paths = asset_paths(files, key);
    if (!paths) {
        return reject(batch, *paths.error());
    }

    const StoreStatus removable = no_unfinished_write(files, batch, *paths.value());
    if (!removable) {
        return removable;
    }

    disk::path archive;
    if (removal == Removal::ARCHIVE) {
        // An ID above the server's limit does not stop an archive, which keeps the files as they are.
        const StoreResult<CharacterRecord> character = decoded_character(files, key);
        if (!character) {
            return reject(batch, *character.error());
        }
        archive = disk::path("archive") / std::to_string(character.value()->persistent_id.value());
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
            const StoreError reason = character_file_error(files, path, *existing.error());
            return reject(batch, reason);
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

StoreResult<PlayerFiles::CharacterScan> PlayerFiles::scan_characters() const
{
    detail::PlayerScan scan(files);
    return scan.characters(*this);
}

StoreStatus PlayerFiles::check_writable(CharacterKey key) const
{
    if (!valid(key)) {
        return StoreStatus::failure(StoreError::INVALID_ARGUMENT);
    }

    const StoreResult<AccountRecord> owner = load_by_email(key.owner_email);
    if (!owner) {
        return StoreStatus::failure(*owner.error());
    }

    const std::string name = normalize(key.name);
    const std::optional<disk::path> linked_gear = detail::linked_gear_path(*owner.value(), name);
    if (!linked_gear) {
        return StoreStatus::failure(StoreError::CORRUPT_DATA);
    }

    const disk::path usual_gear = asset(key, INVENTORY_SUFFIX);
    const disk::path history = asset(key, EXPLOITS_SUFFIX);
    std::vector<disk::path> written { asset(key, CHARACTER_SUFFIX), usual_gear, history };
    if (*linked_gear != usual_gear) {
        // Saving the gear moves it, as retire_gear_path does.
        written.push_back(*linked_gear);
        written.push_back(account_directory(key.owner_email) / ACCOUNT_FILE);
    }

    const StoreResult<std::vector<SurveyedEntry>> found = entries_at(files, written);
    if (!found) {
        return StoreStatus::failure(StoreError::IO_FAILURE);
    }

    if (any_unfinished(*found.value())) {
        return StoreStatus::failure(StoreError::RECOVERY_REQUIRED);
    }

    for (const SurveyedEntry& entry : *found.value()) {
        if (entry.kind == EntryKind::UNKNOWN) {
            return StoreStatus::failure(StoreError::IO_FAILURE);
        }

        // A login does not read the history, so damage there does not keep the player out.
        if (entry.kind != EntryKind::FILE && entry.key != history) {
            return StoreStatus::failure(StoreError::CORRUPT_DATA);
        }
    }
    return StoreStatus::success({ });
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
    const StoreStatus allowed = fits_server(batch, loader);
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
    const StoreStatus allowed = fits_server(batch, largest);
    if (!allowed) {
        return allowed;
    }
    const disk::path path = asset(key, EXPLOITS_SUFFIX);
    const Result<std::string> encoded = encode_exploits(history);
    return stage(files, batch, path, encoded);
}
} // namespace rots::storage_fs
