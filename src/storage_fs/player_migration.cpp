#include "rots/storage_fs/player_migration.h"
#include "player_paths.h"
#include "rots/legacy_player_codec/legacy_migration_adapter.h"
#include "rots/persistence_codec/player_codec.h"
#include "rots/storage_fs/game_player_paths.h"
#include "rots/storage_keys/player_file_name.h"
#include "rots/storage_keys/player_paths.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <type_traits>

namespace rots::storage_fs {
using namespace storage_ports;
using namespace legacy_player_codec;
using namespace persistence_codec;
using namespace persistence_dto;
using namespace storage_keys;
namespace disk = std::filesystem;
namespace {
    using namespace detail;
    using Plan = std::map<disk::path, std::string>;
    using Reason = MigrationIssue::Reason;
    // One snapshot file's contents and where it came from.
    struct Input {
        std::string_view bytes; // Borrowed from the original snapshot.
        std::size_t position = 0; // One-based snapshot position, kept when a version is resolved.
    };
    using Source = std::map<std::string, Input, std::less<>>;
    using Identity = domain_ids::PersistentId;
    // File under the root that holds the highest player ID issued or reserved.
    constexpr std::string_view COUNTER = "player-id";

    // Counter file text: the number and its complement, so truncation or a damaged digit is
    // detected.
    std::string checkpoint(std::uint64_t number)
    {
        return std::to_string(number) + " " + std::to_string(~number) + "\n";
    }

    // True when key is either of the two places the server stores this account.
    bool account_key(std::string_view key, const AccountRecord& account)
    {
        const std::string& name = account.account_name;
        const std::string folder = game_account_folder(account.normalized_email);
        if (key == folder + "account.json") {
            return true;
        }
        const std::string flat = filed_path("accounts", name, ".json");
        return key == flat;
    }

    // True when path is basename, optionally below plain subdirectories.
    bool safe_object_key(std::string_view path, std::string_view basename)
    {
        while (true) {
            const std::size_t slash = path.find('/');
            if (slash == path.npos) {
                return path == basename;
            }
            const std::string_view segment = path.substr(0, slash);
            if (segment.empty() || segment == "." || segment == ".."
                || segment.find_first_of("\\:") != segment.npos) {
                return false;
            }
            path.remove_prefix(slash + 1);
        }
    }

    // Builds the complete write plan from a snapshot, consuming each source file exactly once
    // and keeping the first rejection.
    struct Import {
        MigrationIssue issue; // First rejection. Until then, the position of the current account.
        Source sources; // Borrowed bytes indexed by canonical source path.
        Plan outputs; // Validated, uniquely addressed private destinations.
        std::set<std::string> accounts; // Each account name may appear once.
        std::set<std::string> roster; // A character may have only one owner.
        std::set<std::uint64_t> ids; // Identity collisions block publication.
        std::uint64_t highest = LEGACY_LIMIT; // Reserve even retired legacy IDs.

        // Record a rejection and return false.
        bool fail(std::size_t position, Reason reason)
        {
            issue = { position, reason };
            return false;
        }

        // Import one character file to destination from its JSON source, or its legacy source when
        // there is none. Having neither is an error only for the player file. JSON must encode back to
        // the same bytes. A nonzero indexed_id must match the ID in the player record.
        template <class Record>
        bool asset_file(CharacterKey key, const disk::path& destination, std::string_view source,
            std::string_view extension, std::string_view legacy, Result<Record> (*decode)(std::string_view),
            Result<Record> (*convert)(std::string_view),
            Result<std::string> (*encode)(const Record&), std::uint64_t indexed_id = 0)
        {
            auto found = sources.find(source);
            const bool current = found != sources.end();
            if (!current) {
                found = sources.find(legacy);
            }

            if (found == sources.end()) {
                if (extension != CHARACTER_SUFFIX) {
                    return true;
                }
                return fail(issue.position, Reason::MISSING_CHARACTER);
            }
            const Input input = found->second;
            Result<Record> (*parse)(std::string_view) = convert;
            if (current) {
                parse = decode;
            }
            const Result<Record> parsed = parse(input.bytes);
            if (!parsed) {
                return fail(input.position, Reason::INVALID_RECORD);
            }
            const Record& record = *parsed.value();
            if (!observe(key, record)) {
                return fail(input.position, Reason::IDENTITY_CONFLICT);
            }

            if constexpr (std::is_same_v<Record, CharacterRecord>) {
                if (indexed_id && record.persistent_id.value() != indexed_id) {
                    return fail(input.position, Reason::IDENTITY_CONFLICT);
                }
            }
            const Result<std::string> encoded = encode(record);
            if (!encoded || (current && *encoded.value() != input.bytes)) {
                return fail(input.position, Reason::INVALID_RECORD);
            }
            sources.erase(found);
            const bool added = outputs.emplace(destination, *encoded.value()).second;
            if (!added) {
                return fail(input.position, Reason::IDENTITY_CONFLICT);
            }
            return true;
        }

        // Raise highest to cover the record's player IDs. A character must also match key
        // and have an unused, nonzero ID.
        bool observe(CharacterKey key, const CharacterRecord& record)
        {
            const std::uint64_t number = record.persistent_id.value();
            const std::uint64_t owner = referenced_id(record.owner);
            highest = std::max({ highest, number, owner });
            if (number == 0) {
                return false;
            }
            const std::string normalized_name = normalize(record.name);
            if (normalized_name != key.name) {
                return false;
            }
            const bool inserted = ids.insert(number).second;
            return inserted;
        }

        // Raise highest to cover any victim IDs referenced in the exploit history.
        bool observe(CharacterKey, const ExploitHistory& history)
        {
            for (const ExploitEntry& entry : history.entries) {
                const std::uint64_t victim = referenced_id(entry.victim);
                highest = std::max(highest, victim);
            }
            return true;
        }

        // Raise highest to cover any loader IDs referenced in the inventory or its followers.
        bool observe(CharacterKey, const InventoryBundleRecord& inventory)
        {
            const std::uint64_t loader = largest_loader(inventory);
            highest = std::max(highest, loader);
            return true;
        }

        // Replace flat's entry with its one versioned player file, named
        // <name>.<level>.<race>.<id>.<time>.<flags>, and set out_indexed_id from that name.
        // Without one, changes nothing. A bad name or a second version is rejected.
        bool resolve_version(const std::string& flat, std::uint64_t& out_indexed_id)
        {
            // The server's player index reads only this many bytes of a filename. Never
            // attribute a longer, partially indexed name to an ID.
            constexpr std::size_t INDEXED_NAME_LENGTH = 79;
            const std::string prefix = flat + ".";
            const auto first = sources.lower_bound(prefix);
            if (first == sources.end() || first->first.find(prefix) != 0) {
                return true;
            }
            const std::size_t basename = first->first.rfind('/') + 1;
            if (first->first.size() - basename > INDEXED_NAME_LENGTH) {
                return fail(first->second.position, Reason::INVALID_RECORD);
            }
            // The legacy player table takes its identity from the filename.
            // Reading from the player's own name on refuses a file inside a folder named like one.
            const std::size_t file_start = flat.rfind('/') + 1;
            const std::string_view file_name = std::string_view(first->first).substr(file_start);
            const std::optional<LegacyPlayerFileName> name = parse_player_file_name(file_name);
            if (!name || name->fields != PlayerFileFields::NUMBERS || name->indexed_id == 0
                || name->indexed_id > LEGACY_LIMIT) {
                return fail(first->second.position, Reason::INVALID_RECORD);
            }
            out_indexed_id = name->indexed_id;

            const auto next = std::next(first);
            if (next != sources.end() && next->first.find(prefix) == 0) {
                return fail(next->second.position, Reason::AMBIGUOUS_VERSION);
            }
            sources[flat] = first->second;
            sources.erase(first);
            return true;
        }

        // Import one roster entry with its inventory, exploits and migration backup.
        bool character(const AccountRecord& owner, const AccountRecord::Link& link)
        {
            const std::string& name = link.character_name;
            if (link.character_path != name + CHARACTER_SUFFIX
                || link.exploits_path != name + EXPLOITS_SUFFIX
                || !safe_object_key(link.object_path, name + INVENTORY_SUFFIX)) {
                return fail(issue.position, Reason::INVALID_LINK);
            }
            const CharacterKey key { owner.normalized_email, name };
            const std::string prefix = game_account_folder(owner.normalized_email);
            const std::string player_file = filed_path("players", name, "");
            std::uint64_t indexed_id = 0;
            if (!resolve_version(player_file, indexed_id)) {
                return false;
            }
            const bool legacy = sources.count(player_file) != 0;
            if (!roster.insert(name).second) {
                return fail(issue.position, Reason::IDENTITY_CONFLICT);
            }

            const std::string character_source = prefix + link.character_path;
            const disk::path character_path = asset(key, CHARACTER_SUFFIX);
            const bool imported_character = asset_file(key, character_path, character_source,
                CHARACTER_SUFFIX, player_file, decode_character, LegacyMigrationAdapter::player,
                encode_character, indexed_id);
            if (!imported_character) {
                return false;
            }

            const std::string object_source = prefix + link.object_path;
            const std::string legacy_inventory
                = filed_path("plrobjs", name, LEGACY_INVENTORY_SUFFIX);
            // The account record is published as it is, so gear belongs where its link says.
            const disk::path inventory_path = object_source;
            const bool imported_inventory = asset_file(key, inventory_path, object_source,
                INVENTORY_SUFFIX, legacy_inventory, decode_inventory, LegacyMigrationAdapter::inventory,
                encode_inventory);
            if (!imported_inventory) {
                return false;
            }

            const std::string exploits_source = prefix + link.exploits_path;
            const std::string legacy_exploits
                = filed_path("exploits", name, LEGACY_EXPLOITS_SUFFIX);
            const disk::path history_path = asset(key, EXPLOITS_SUFFIX);
            const bool imported_exploits = asset_file(key, history_path, exploits_source,
                EXPLOITS_SUFFIX, legacy_exploits, decode_exploits, LegacyMigrationAdapter::exploits,
                encode_exploits);
            if (!imported_exploits) {
                return false;
            }

            if (legacy) {
                // The server's own account migration gives a character without these files an
                // empty crash save and an empty history.
                constexpr std::int32_t CRASH_SAVE_CODE = 1; // RENT_CRASH in structs.h.
                InventoryBundleRecord empty;
                empty.rent_code = CRASH_SAVE_CODE;
                const Result<std::string> inventory = encode_inventory(empty);
                const Result<std::string> history = encode_exploits({ });
                if (!inventory || !history) {
                    return fail(issue.position, Reason::INVALID_RECORD);
                }
                outputs.try_emplace(inventory_path, *inventory.value());
                outputs.try_emplace(history_path, *history.value());
            }
            const auto backup = sources.find(prefix + name + MIGRATION_SUFFIX);
            if (backup != sources.end()) {
                const disk::path path = asset(key, MIGRATION_SUFFIX);
                outputs.emplace(path, backup->second.bytes);
                sources.erase(backup);
            }
            return true;
        }

        // Import one account with its whole roster and its vaults.
        bool account(const SnapshotFile& file, std::size_t position)
        {
            issue.position = position;
            const Result<AccountRecord> parsed = decode_account(file.bytes);
            if (!parsed) {
                return fail(position, Reason::INVALID_RECORD);
            }
            const AccountRecord& owner = *parsed.value();
            const Result<std::string> encoded = encode_account(owner);
            if (!encoded || *encoded.value() != file.bytes) {
                return fail(position, Reason::INVALID_RECORD);
            }

            if (!valid_email(owner.normalized_email)) {
                return fail(position, Reason::INVALID_LINK);
            }

            if (!account_key(file.key, owner)) {
                return fail(position, Reason::INVALID_LINK);
            }
            const disk::path path = account_directory(owner.normalized_email) / "account.json";
            const bool unique_account = accounts.insert(owner.account_name).second;
            if (!unique_account) {
                return fail(position, Reason::IDENTITY_CONFLICT);
            }

            const bool unique_output = outputs.emplace(path, file.bytes).second;
            if (!unique_output) {
                return fail(position, Reason::IDENTITY_CONFLICT);
            }

            // Decoding adds links for every roster entry. Remaining extras have no owner.
            if (owner.characters.size() != owner.character_links.size()) {
                return fail(position, Reason::INVALID_LINK);
            }
            sources.erase(file.key);
            for (const AccountRecord::Link& link : owner.character_links) {
                if (!character(owner, link)) {
                    return false;
                }
            }
            const std::string prefix = game_account_folder(owner.normalized_email);
            constexpr std::array<std::string_view, 3> VAULT_SIDES {
                "vault_light.json", "vault_dark.json", "vault_third.json"
            };
            for (const std::string_view side : VAULT_SIDES) {
                std::string key = prefix;
                key.append(side);
                const auto vault = sources.find(key);
                if (vault != sources.end()) {
                    const Result<BankVaultRecord> loaded = decode_vault(vault->second.bytes);
                    if (!loaded) {
                        return fail(vault->second.position, Reason::INVALID_RECORD);
                    }
                    const std::uint64_t loader = largest_loader(*loaded.value());
                    highest = std::max(highest, loader);
                    const Result<std::string> saved = encode_vault(*loaded.value());
                    if (!saved || *saved.value() != vault->second.bytes) {
                        return fail(vault->second.position, Reason::INVALID_RECORD);
                    }
                    const disk::path destination = vault_path(owner.normalized_email, side);
                    outputs.emplace(destination, vault->second.bytes);
                    sources.erase(vault);
                }
            }
            return true;
        }
    };

    // A nonempty destination must match the complete plan byte for byte, including
    // directory spelling on case-insensitive hosts. An interrupted subset is never filled in.
    // Adds the number of matching files to in_out_matched.
    StoreStatus verify(const AtomicFileStore& scratch, const disk::path& directory,
        const Plan& plan, std::size_t& in_out_matched)
    {
        const StoreResult<std::vector<Reservation>> state = scratch.inspect_recovery(directory);
        if (!state) {
            return StoreStatus::failure(*state.error());
        }

        if (!state.value()->empty()) {
            return StoreStatus::failure(StoreError::RECOVERY_REQUIRED);
        }
        const StoreResult<std::vector<DirectoryEntry>> entries = scratch.list(directory);
        if (!entries) {
            return StoreStatus::failure(*entries.error());
        }
        const std::vector<DirectoryEntry>& children = *entries.value();
        if (!directory.empty() && children.empty()) {
            return StoreStatus::failure(StoreError::CONFLICT);
        }

        for (const DirectoryEntry& child : children) {
            if (child.directory) {
                const auto first = plan.lower_bound(child.key);
                if (first == plan.end()) {
                    return StoreStatus::failure(StoreError::CONFLICT);
                }
                const auto shared = std::mismatch(child.key.begin(), child.key.end(),
                    first->first.begin(), first->first.end());
                if (shared.first != child.key.end()) {
                    return StoreStatus::failure(StoreError::CONFLICT);
                }
                const StoreStatus result = verify(scratch, child.key, plan, in_out_matched);
                if (!result) {
                    return result;
                }
            } else {
                const auto found = plan.find(child.key);
                const StoreResult<std::string> bytes = scratch.read(child.key);
                if (found == plan.end() || !bytes || *bytes.value() != found->second) {
                    return StoreStatus::failure(StoreError::CONFLICT);
                }
                ++in_out_matched;
            }
        }
        return StoreStatus::success({ });
    }
} // namespace

StoreStatus migrate_players(AtomicFileStore& scratch, const std::vector<SnapshotFile>& snapshot,
    MigrationIssue* out_issue)
{
    if (out_issue) {
        *out_issue = { };
    }
    const auto refuse = [&](StoreError error, MigrationIssue issue) -> StoreStatus {
        if (out_issue) {
            *out_issue = issue;
        }
        return StoreStatus::failure(error);
    };
    Import importer;
    for (std::size_t index = 0; index < snapshot.size(); ++index) {
        const SnapshotFile& file = snapshot[index];
        if (!importer.sources.emplace(file.key, Input { file.bytes, index + 1 }).second) {
            return refuse(StoreError::CONFLICT, { index + 1, Reason::DUPLICATE_KEY });
        }
    }

    for (std::size_t index = 0; index < snapshot.size(); ++index) {
        const SnapshotFile& file = snapshot[index];
        if (file.key.find("accounts/") != 0) {
            continue;
        }
        const std::ptrdiff_t separators = std::count(file.key.begin(), file.key.end(), '/');
        const std::size_t slash = file.key.rfind('/');
        const std::string basename = file.key.substr(slash + 1);
        // The flat layout, accounts/<bucket>/<name>.json, has two separators.
        const bool holds_account = separators == 2 || basename == "account.json";
        if (holds_account && !importer.account(file, index + 1)) {
            return refuse(StoreError::CORRUPT_DATA, importer.issue);
        }
    }

    if (!importer.sources.empty()) {
        const std::size_t position = importer.sources.begin()->second.position;
        return refuse(StoreError::CONFLICT, { position, Reason::UNCLAIMED });
    }

    if (importer.accounts.empty()) {
        return refuse(StoreError::CONFLICT, { 0, Reason::MISSING_ACCOUNT });
    }
    Plan& plan = importer.outputs;
    const std::string counter = checkpoint(importer.highest);
    plan.emplace(COUNTER, counter);
    std::size_t matched = 0;
    const StoreStatus checked = verify(scratch, { }, plan, matched);
    if (!checked || matched == plan.size()) {
        return checked;
    }

    if (matched) {
        return StoreStatus::failure(StoreError::CONFLICT);
    }
    const StoreResult<std::unique_ptr<TransactionGuard>> guard = scratch.begin_write();
    if (!guard) {
        return StoreStatus::failure(*guard.error());
    }
    TransactionGuard& batch = **guard.value();
    for (std::pair<const disk::path, std::string>& item : plan) {
        const StoreStatus staged = scratch.stage(
            batch, item.first, std::move(item.second), PRIVATE_CREATE);
        if (!staged) {
            return staged;
        }
    }
    return scratch.commit_character_change(batch);
}

StoreResult<std::uint64_t> detail::high_water(const AtomicFileStore& files)
{
    using Response = StoreResult<std::uint64_t>;
    const StoreResult<std::vector<Reservation>> state = files.inspect_recovery();
    if (!state) {
        return Response::failure(*state.error());
    }

    if (!state.value()->empty()) {
        return Response::failure(StoreError::RECOVERY_REQUIRED);
    }
    const StoreResult<std::string> bytes = files.read(COUNTER);
    if (!bytes) {
        return Response::failure(*bytes.error());
    }
    const std::string& saved = *bytes.value();
    std::uint64_t highest = 0;
    const std::from_chars_result parsed = std::from_chars(saved.data(), saved.data() + saved.size(), highest);
    if (parsed.ec != std::errc() || highest < LEGACY_LIMIT || saved != checkpoint(highest)) {
        return Response::failure(StoreError::CORRUPT_DATA);
    }
    return Response::success(highest);
}

StoreResult<domain_ids::PersistentId> allocate_player_id(AtomicFileStore& scratch)
{
    using Response = StoreResult<Identity>;
    static std::mutex allocation;
    const std::scoped_lock lock(allocation);
    const StoreResult<std::uint64_t> saved = detail::high_water(scratch);
    if (!saved) {
        return Response::failure(*saved.error());
    }
    const std::uint64_t highest = *saved.value();
    if (highest == std::numeric_limits<std::uint64_t>::max()) {
        return Response::failure(StoreError::CONFLICT);
    }
    const std::string counter = checkpoint(highest + 1);
    const StoreStatus advanced = scratch.replace(COUNTER, counter);
    if (!advanced) {
        return Response::failure(*advanced.error());
    }
    return Response::success(Identity { highest + 1 });
}
} // namespace rots::storage_fs
