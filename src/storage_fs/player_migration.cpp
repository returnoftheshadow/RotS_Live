#include "rots/storage_fs/player_migration.h"
#include "player_paths.h"
#include "rots/persistence_codec/legacy_migration_adapter.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <iterator>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <type_traits>

namespace rots::storage_fs {
using namespace storage_ports;
using namespace persistence_codec;
using namespace persistence_dto;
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
    using Source = std::map<std::string, Input>;
    using Identity = domain_ids::PersistentId;
    // File under the root that holds the highest player ID issued or reserved.
    constexpr std::string_view COUNTER = "player-id";

    // Counter file text: the number and its complement, so truncation or a damaged digit is
    // detected.
    std::string checkpoint(std::uint64_t number)
    {
        return std::to_string(number) + " " + std::to_string(~number) + "\n";
    }

    // Server directory that groups names by first letter, or "ZZZ" when it is not a letter.
    std::string bucket(std::string_view name)
    {
        if (name.empty() || name.front() < 'a' || name.front() > 'z') {
            return "ZZZ";
        }
        constexpr std::array<std::string_view, 6> ranges {
            "A-E", "F-J", "K-O", "P-T", "U-Z", "U-Z"
        };
        const auto letter = static_cast<std::size_t>(name.front() - 'a');
        return std::string(ranges[letter / 5]);
    }

    // Server directory of an account's files, with a trailing '/'.
    std::string account_prefix(const AccountRecord& account)
    {
        return "accounts/" + bucket(account.normalized_email) + "/" + account.normalized_email
            + "/";
    }

    // True when key is either of the two places the server stores this account.
    bool account_key(std::string_view key, const AccountRecord& account)
    {
        const auto& name = account.account_name;
        return key == account_prefix(account) + "account.json"
            || key == "accounts/" + bucket(name) + "/" + name + ".json";
    }

    // True when path is basename, optionally below plain subdirectories.
    bool safe_object_key(std::string_view path, std::string_view basename)
    {
        while (true) {
            const auto slash = path.find('/');
            if (slash == path.npos) {
                return path == basename;
            }
            const auto segment = path.substr(0, slash);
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
        std::set<std::string> accounts; // Account names also key vaults.
        std::set<std::string> roster; // A character may have only one owner.
        std::set<std::uint64_t> ids; // Identity collisions block publication.
        std::uint64_t highest = LEGACY_LIMIT; // Reserve even retired legacy IDs.

        // Record a rejection and return false.
        bool fail(std::size_t position, Reason reason)
        {
            issue = { position, reason };
            return false;
        }

        // Import one character file from its JSON source, or its legacy source when there is
        // none. Having neither is an error only for the player file. JSON must encode back to
        // the same bytes. A nonzero indexed_id must match the ID in the player record.
        template <class Record>
        bool asset_file(CharacterKey key, const std::string& source, std::string_view extension,
            const std::string& legacy, Result<Record> (*decode)(std::string_view),
            Result<Record> (*convert)(std::string_view),
            Result<std::string> (*encode)(const Record&), std::uint64_t indexed_id = 0)
        {
            auto found = sources.find(source);
            const bool current = found != sources.end();
            if (!current) {
                found = sources.find(legacy);
            }

            if (found == sources.end()) {
                if (extension != ".character.json") {
                    return true;
                }
                return fail(issue.position, Reason::MISSING_CHARACTER);
            }
            const auto input = found->second;
            auto parse = convert;
            if (current) {
                parse = decode;
            }
            const auto parsed = parse(input.bytes);
            if (!parsed) {
                return fail(input.position, Reason::INVALID_RECORD);
            }
            const auto& record = *parsed.value();
            if (!observe(key, record)) {
                return fail(input.position, Reason::IDENTITY_CONFLICT);
            }

            if constexpr (std::is_same_v<Record, CharacterRecord>) {
                if (indexed_id && record.persistent_id.value() != indexed_id) {
                    return fail(input.position, Reason::IDENTITY_CONFLICT);
                }
            }
            const auto encoded = encode(record);
            if (!encoded || (current && *encoded.value() != input.bytes)) {
                return fail(input.position, Reason::INVALID_RECORD);
            }
            sources.erase(found);
            const auto path = asset(key, extension);
            const bool added = outputs.emplace(path, *encoded.value()).second;
            if (!added) {
                return fail(input.position, Reason::IDENTITY_CONFLICT);
            }
            return true;
        }

        // Raise highest to cover the record's player IDs. A character must also match key
        // and have an unused, nonzero ID.
        bool observe(CharacterKey key, const CharacterRecord& record)
        {
            const auto number = record.persistent_id.value();
            const auto owner = referenced_id(record.owner);
            highest = std::max({ highest, number, owner });
            return number && normalize(record.name) == key.name && ids.insert(number).second;
        }

        bool observe(CharacterKey, const ExploitHistory& history)
        {
            for (const auto& entry : history.entries) {
                const auto victim = referenced_id(entry.victim);
                highest = std::max(highest, victim);
            }
            return true;
        }

        bool observe(CharacterKey, const InventoryBundleRecord& inventory)
        {
            const auto loader = largest_loader(inventory);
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
            constexpr std::size_t indexed_name_length = 79;
            constexpr int field_count = 5; // Fields after the name.
            constexpr int id_field = 2; // Position of <id> among those fields.
            const auto prefix = flat + ".";
            const auto first = sources.lower_bound(prefix);
            if (first == sources.end() || first->first.find(prefix) != 0) {
                return true;
            }
            const auto basename = first->first.rfind('/') + 1;
            if (first->first.size() - basename > indexed_name_length) {
                return fail(first->second.position, Reason::INVALID_RECORD);
            }
            auto suffix = std::string_view(first->first).substr(prefix.size());
            for (int index = 0; index < field_count; ++index) {
                const auto dot = suffix.find('.');
                const auto value = suffix.substr(0, dot);
                const bool last = index == field_count - 1;
                if (value.empty() || value.find_first_not_of("0123456789") != value.npos
                    || (last != (dot == suffix.npos))) {
                    return fail(first->second.position, Reason::INVALID_RECORD);
                }

                if (index == id_field) {
                    // The legacy player table takes its identity from the filename.
                    const auto parsed = std::from_chars(
                        value.data(), value.data() + value.size(), out_indexed_id);
                    if (parsed.ec != std::errc() || !out_indexed_id
                        || out_indexed_id > LEGACY_LIMIT) {
                        return fail(first->second.position, Reason::INVALID_RECORD);
                    }
                }

                if (!last) {
                    suffix.remove_prefix(dot + 1);
                }
            }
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
            const auto& name = link.character_name;
            if (link.character_path != name + ".character.json"
                || link.exploits_path != name + ".exploits.json"
                || !safe_object_key(link.object_path, name + ".objects.json")) {
                return fail(issue.position, Reason::INVALID_LINK);
            }
            const CharacterKey key { owner.normalized_email, name };
            const auto prefix = account_prefix(owner);
            const auto tail = "/" + bucket(name) + "/" + name;
            std::uint64_t indexed_id = 0;
            if (!resolve_version("players" + tail, indexed_id)) {
                return false;
            }
            const bool legacy = sources.count("players" + tail) != 0;
            if (!roster.insert(name).second) {
                return fail(issue.position, Reason::IDENTITY_CONFLICT);
            }

            if (!asset_file(key, prefix + link.character_path, ".character.json",
                    "players" + tail, decode_character, LegacyMigrationAdapter::player,
                    encode_character, indexed_id)
                || !asset_file(key, prefix + link.object_path, ".objects.json",
                    "plrobjs" + tail + ".obj", decode_inventory,
                    LegacyMigrationAdapter::inventory, encode_inventory)
                || !asset_file(key, prefix + link.exploits_path, ".exploits.json",
                    "exploits" + tail + ".exploits", decode_exploits,
                    LegacyMigrationAdapter::exploits, encode_exploits)) {
                return false;
            }

            if (legacy) {
                // The server's own account migration gives a character without these files an
                // empty crash save and an empty history.
                constexpr std::int32_t crash_save_code = 1; // RENT_CRASH in structs.h.
                InventoryBundleRecord empty;
                empty.rent_code = crash_save_code;
                const auto inventory = encode_inventory(empty);
                const auto history = encode_exploits({ });
                if (!inventory || !history) {
                    return fail(issue.position, Reason::INVALID_RECORD);
                }
                const auto inventory_path = asset(key, ".objects.json");
                const auto history_path = asset(key, ".exploits.json");
                outputs.try_emplace(inventory_path, *inventory.value());
                outputs.try_emplace(history_path, *history.value());
            }
            const auto backup = sources.find(prefix + name + ".migration.json");
            if (backup != sources.end()) {
                const auto path = asset(key, ".migration.json");
                outputs.emplace(path, backup->second.bytes);
                sources.erase(backup);
            }
            return true;
        }

        // Import one account with its whole roster and its vaults.
        bool account(const SnapshotFile& file, std::size_t position)
        {
            issue.position = position;
            const auto parsed = decode_account(file.bytes);
            if (!parsed) {
                return fail(position, Reason::INVALID_RECORD);
            }
            const auto& owner = *parsed.value();
            const auto encoded = encode_account(owner);
            if (!encoded || *encoded.value() != file.bytes) {
                return fail(position, Reason::INVALID_RECORD);
            }

            if (!valid_email(owner.normalized_email) || !account_key(file.key, owner)) {
                return fail(position, Reason::INVALID_LINK);
            }
            const auto path = account_directory(owner.normalized_email) / "account.json";
            if (!accounts.insert(owner.account_name).second
                || !outputs.emplace(path, file.bytes).second) {
                return fail(position, Reason::IDENTITY_CONFLICT);
            }

            // Decoding adds links for every roster entry. Remaining extras have no owner.
            if (owner.characters.size() != owner.character_links.size()) {
                return fail(position, Reason::INVALID_LINK);
            }
            sources.erase(file.key);
            for (const auto& link : owner.character_links) {
                if (!character(owner, link)) {
                    return false;
                }
            }
            const auto prefix = account_prefix(owner);
            for (const std::string side :
                { "vault_light.json", "vault_dark.json", "vault_third.json" }) {
                const auto vault = sources.find(prefix + side);
                if (vault != sources.end()) {
                    const auto loaded = decode_vault(vault->second.bytes);
                    if (!loaded) {
                        return fail(vault->second.position, Reason::INVALID_RECORD);
                    }
                    const auto loader = largest_loader(*loaded.value());
                    highest = std::max(highest, loader);
                    const auto saved = encode_vault(*loaded.value());
                    if (!saved || *saved.value() != vault->second.bytes) {
                        return fail(vault->second.position, Reason::INVALID_RECORD);
                    }
                    const auto destination = vault_path(owner.account_name, side);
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
        const auto state = scratch.inspect_recovery(directory);
        if (!state) {
            return StoreStatus::failure(*state.error());
        }

        if (!state.value()->empty()) {
            return StoreStatus::failure(StoreError::RECOVERY_REQUIRED);
        }
        const auto entries = scratch.list(directory);
        if (!entries) {
            return StoreStatus::failure(*entries.error());
        }
        const auto& children = *entries.value();
        if (!directory.empty() && children.empty()) {
            return StoreStatus::failure(StoreError::CONFLICT);
        }

        for (const auto& child : children) {
            if (child.directory) {
                const auto first = plan.lower_bound(child.key);
                if (first == plan.end()) {
                    return StoreStatus::failure(StoreError::CONFLICT);
                }
                const auto parent = first->first.parent_path();
                if (parent != child.key && parent.parent_path() != child.key) {
                    return StoreStatus::failure(StoreError::CONFLICT);
                }
                const auto result = verify(scratch, child.key, plan, in_out_matched);
                if (!result) {
                    return result;
                }
            } else {
                const auto found = plan.find(child.key);
                const auto bytes = scratch.read(child.key);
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
        const auto& file = snapshot[index];
        if (!importer.sources.emplace(file.key, Input { file.bytes, index + 1 }).second) {
            return refuse(StoreError::CONFLICT, { index + 1, Reason::DUPLICATE_KEY });
        }
    }

    for (std::size_t index = 0; index < snapshot.size(); ++index) {
        const auto& file = snapshot[index];
        if (file.key.find("accounts/") != 0) {
            continue;
        }
        const auto separators = std::count(file.key.begin(), file.key.end(), '/');
        const auto slash = file.key.rfind('/');
        const auto basename = file.key.substr(slash + 1);
        // The flat layout, accounts/<bucket>/<name>.json, has two separators.
        const bool holds_account = separators == 2 || basename == "account.json";
        if (holds_account && !importer.account(file, index + 1)) {
            return refuse(StoreError::CORRUPT_DATA, importer.issue);
        }
    }

    if (!importer.sources.empty()) {
        const auto position = importer.sources.begin()->second.position;
        return refuse(StoreError::CONFLICT, { position, Reason::UNCLAIMED });
    }

    if (importer.accounts.empty()) {
        return refuse(StoreError::CONFLICT, { 0, Reason::MISSING_ACCOUNT });
    }
    auto& plan = importer.outputs;
    const auto counter = checkpoint(importer.highest);
    plan.emplace(COUNTER, counter);
    std::size_t matched = 0;
    const auto checked = verify(scratch, { }, plan, matched);
    if (!checked || matched == plan.size()) {
        return checked;
    }

    if (matched) {
        return StoreStatus::failure(StoreError::CONFLICT);
    }
    const auto guard = scratch.begin_write();
    if (!guard) {
        return StoreStatus::failure(*guard.error());
    }
    auto& batch = **guard.value();
    for (auto& item : plan) {
        const auto staged = scratch.stage(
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
    const auto state = files.inspect_recovery();
    if (!state) {
        return Response::failure(*state.error());
    }

    if (!state.value()->empty()) {
        return Response::failure(StoreError::RECOVERY_REQUIRED);
    }
    const auto bytes = files.read(COUNTER);
    if (!bytes) {
        return Response::failure(*bytes.error());
    }
    const auto& saved = *bytes.value();
    std::uint64_t highest = 0;
    const auto parsed = std::from_chars(saved.data(), saved.data() + saved.size(), highest);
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
    const auto saved = detail::high_water(scratch);
    if (!saved) {
        return Response::failure(*saved.error());
    }
    const auto highest = *saved.value();
    if (highest == std::numeric_limits<std::uint64_t>::max()) {
        return Response::failure(StoreError::CONFLICT);
    }
    const auto counter = checkpoint(highest + 1);
    const auto advanced = scratch.replace(COUNTER, counter);
    if (!advanced) {
        return Response::failure(*advanced.error());
    }
    return Response::success(Identity { highest + 1 });
}
} // namespace rots::storage_fs
