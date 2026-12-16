#include "rots/storage_fs/player_migration.h"
#include "player_paths.h"
#include "rots/persistence_codec/legacy_migration_adapter.h"
#include <algorithm>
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
    struct Input {
        std::string_view bytes; // Borrowed from the original snapshot.
        std::size_t position = 0; // Keep the source position even after resolving a version.
    };
    using Source = std::map<std::string, Input>;
    using Identity = domain_ids::PersistentId;
    constexpr const char* COUNTER = "player-id";

    std::string checkpoint(std::uint64_t number)
    {
        // Detect truncation or a damaged digit before allocating another identity.
        return std::to_string(number) + " " + std::to_string(~number) + "\n";
    }

    std::string bucket(std::string_view name)
    {
        if (name.empty() || name.front() < 'a' || name.front() > 'z') {
            return "ZZZ";
        }
        constexpr const char* ranges[] = { "A-E", "F-J", "K-O", "P-T", "U-Z", "U-Z" };
        return ranges[(name.front() - 'a') / 5];
    }

    std::string account_prefix(const AccountRecord& account)
    {
        return "accounts/" + bucket(account.normalized_email) + "/" + account.normalized_email + "/";
    }

    bool account_key(std::string_view key, const AccountRecord& account)
    {
        return key == account_prefix(account) + "account.json" || key == "accounts/" + bucket(account.account_name) + "/" + account.account_name + ".json";
    }

    bool safe_object_key(std::string_view path, std::string_view basename)
    {
        while (true) {
            const auto slash = path.find('/');
            if (slash == path.npos) {
                return path == basename;
            }
            const auto segment = path.substr(0, slash);
            if (segment.empty() || segment == "." || segment == ".." || segment.find_first_of("\\:") != segment.npos) {
                return false;
            }
            path.remove_prefix(slash + 1);
        }
    }

    // Consume each logical source exactly once. Any leftovers fail closed.
    struct Import {
        MigrationIssue issue; // First rejection in validation order.
        Source sources; // Borrowed bytes indexed by canonical source path.
        Plan outputs; // Validated, uniquely addressed private destinations.
        std::set<std::string> accounts; // Account names also key vaults.
        std::set<std::string> roster; // A character may have only one owner.
        std::set<std::uint64_t> ids; // Identity collisions block publication.
        std::uint64_t highest = LEGACY_LIMIT; // Reserve even retired legacy IDs.

        bool fail(std::size_t position, Reason reason)
        {
            issue = { position, reason };
            return false;
        }

        template <class Record>
        bool asset_file(CharacterKey key, const std::string& source, const std::string& extension, const std::string& legacy,
            Result<Record> (*decode)(std::string_view), Result<Record> (*convert)(std::string_view), Result<std::string> (*encode)(const Record&), std::uint64_t indexed_id = 0)
        {
            auto found = sources.find(source);
            const bool current = found != sources.end();
            if (!current) {
                found = sources.find(legacy);
            }
            if (found == sources.end()) {
                return extension != ".character.json" || fail(issue.position, Reason::MissingCharacter);
            }
            const auto input = found->second;
            const auto parsed = current ? decode(input.bytes) : convert(input.bytes);
            if (!parsed) {
                return fail(input.position, Reason::InvalidRecord);
            }
            const auto& record = *parsed.value();
            if (!observe(key, record)) {
                return fail(input.position, Reason::IdentityConflict);
            }
            if constexpr (std::is_same_v<Record, CharacterRecord>) {
                if (indexed_id && record.persistent_id.value() != indexed_id) {
                    return fail(input.position, Reason::IdentityConflict);
                }
            }
            const auto encoded = encode(record);
            if (!encoded || (current && *encoded.value() != input.bytes)) {
                return fail(input.position, Reason::InvalidRecord);
            }
            sources.erase(found);
            return outputs.emplace(asset(key, extension), *encoded.value()).second || fail(input.position, Reason::IdentityConflict);
        }

        bool observe(CharacterKey key, const CharacterRecord& record)
        {
            const auto number = record.persistent_id.value();
            highest = std::max({ highest, number, referenced_id(record.owner) });
            return number && normalize(record.name) == key.name && ids.insert(number).second;
        }

        bool observe(CharacterKey, const ExploitHistory& history)
        {
            for (const auto& entry : history.entries) {
                if (const auto* identity = std::get_if<Identity>(&entry.victim)) {
                    highest = std::max(highest, identity->value());
                }
            }
            return true;
        }

        bool observe(CharacterKey, const InventoryBundleRecord& inventory)
        {
            highest = std::max(highest, largest_loader(inventory));
            return true;
        }

        // Accept a single <name>.<level>.<race>.<id>.<time>.<flags>. As in the
        // existing resolver, retain an obsolete flat copy only in the source snapshot.
        bool resolve_version(const std::string& flat, std::uint64_t& out_indexed_id)
        {
            const auto prefix = flat + ".";
            auto first = sources.lower_bound(prefix);
            if (first == sources.end() || first->first.find(prefix) != 0) {
                return true;
            }
            // The legacy player index examines only the first 79 filename
            // bytes. Never attribute a longer, partially indexed name to an ID.
            const auto basename = first->first.rfind('/') + 1;
            if (first->first.size() - basename > 79) {
                return fail(first->second.position, Reason::InvalidRecord);
            }
            auto suffix = std::string_view(first->first).substr(prefix.size());
            for (int index = 0; index < 5; ++index) {
                const auto dot = suffix.find('.');
                const auto value = suffix.substr(0, dot);
                if (value.empty() || value.find_first_not_of("0123456789") != value.npos || ((index == 4) != (dot == suffix.npos))) {
                    return fail(first->second.position, Reason::InvalidRecord);
                }
                if (index == 2) {
                    // The legacy player table takes its identity from the filename.
                    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), out_indexed_id);
                    if (parsed.ec != std::errc() || !out_indexed_id || out_indexed_id > LEGACY_LIMIT) {
                        return fail(first->second.position, Reason::InvalidRecord);
                    }
                }
                if (index < 4) {
                    suffix.remove_prefix(dot + 1);
                }
            }
            auto next = std::next(first);
            if (next != sources.end() && next->first.find(prefix) == 0) {
                return fail(next->second.position, Reason::AmbiguousVersion);
            }
            sources[flat] = first->second;
            sources.erase(first);
            return true;
        }

        bool character(const AccountRecord& owner, const AccountRecord::Link& link)
        {
            const auto& name = link.character_name;
            if (link.character_path != name + ".character.json" || link.exploits_path != name + ".exploits.json" || !safe_object_key(link.object_path, name + ".objects.json")) {
                return fail(issue.position, Reason::InvalidLink);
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
                return fail(issue.position, Reason::IdentityConflict);
            }
            if (!asset_file(key, prefix + link.character_path, ".character.json", "players" + tail, decode_character, LegacyMigrationAdapter::player, encode_character, indexed_id)
                || !asset_file(key, prefix + link.object_path, ".objects.json", "plrobjs" + tail + ".obj", decode_inventory, LegacyMigrationAdapter::inventory, encode_inventory)
                || !asset_file(key, prefix + link.exploits_path, ".exploits.json", "exploits" + tail + ".exploits", decode_exploits, LegacyMigrationAdapter::exploits, encode_exploits)) {
                return false;
            }
            if (legacy) {
                InventoryBundleRecord empty;
                empty.rent_code = 1;
                const auto inventory = encode_inventory(empty);
                const auto history = encode_exploits({ });
                if (!inventory || !history) {
                    return fail(issue.position, Reason::InvalidRecord);
                }
                outputs.try_emplace(asset(key, ".objects.json"), *inventory.value());
                outputs.try_emplace(asset(key, ".exploits.json"), *history.value());
            }
            const auto snapshot = sources.find(prefix + name + ".migration.json");
            if (snapshot != sources.end()) {
                outputs.emplace(asset(key, ".migration.json"), snapshot->second.bytes);
                sources.erase(snapshot);
            }
            return true;
        }

        bool account(const SnapshotFile& file, std::size_t position)
        {
            issue.position = position;
            const auto parsed = decode_account(file.bytes);
            if (!parsed) {
                return fail(position, Reason::InvalidRecord);
            }
            const auto& owner = *parsed.value();
            const auto encoded = encode_account(owner);
            if (!encoded || *encoded.value() != file.bytes) {
                return fail(position, Reason::InvalidRecord);
            }
            if (!valid_email(owner.normalized_email) || !account_key(file.key, owner)) {
                return fail(position, Reason::InvalidLink);
            }
            if (!accounts.insert(owner.account_name).second || !outputs.emplace(account_directory(owner.normalized_email) / "account.json", file.bytes).second) {
                return fail(position, Reason::IdentityConflict);
            }
            // Decoding adds links for every roster entry. Remaining extras have no owner.
            if (owner.characters.size() != owner.character_links.size()) {
                return fail(position, Reason::InvalidLink);
            }
            sources.erase(file.key);
            for (const auto& link : owner.character_links) {
                if (!character(owner, link)) {
                    return false;
                }
            }
            for (const std::string side : { "vault_light.json", "vault_dark.json", "vault_third.json" }) {
                const auto vault = sources.find(account_prefix(owner) + side);
                if (vault != sources.end()) {
                    const auto loaded = decode_vault(vault->second.bytes);
                    if (!loaded) {
                        return fail(vault->second.position, Reason::InvalidRecord);
                    }
                    highest = std::max(highest, largest_loader(*loaded.value()));
                    const auto saved = encode_vault(*loaded.value());
                    if (!saved || *saved.value() != vault->second.bytes) {
                        return fail(vault->second.position, Reason::InvalidRecord);
                    }
                    outputs.emplace(vault_path(owner.account_name, side), vault->second.bytes);
                    sources.erase(vault);
                }
            }
            return true;
        }
    };

    // A nonempty destination must match the complete plan byte for byte, including
    // directory spelling on case-insensitive hosts. An interrupted subset is never filled in.
    StoreStatus verify(const AtomicFileStore& scratch, const disk::path& directory, const Plan& plan, std::size_t& matched)
    {
        const auto state = scratch.inspect_recovery(directory);
        if (!state || !state.value()->empty()) {
            return StoreStatus::failure(state ? StoreError::RecoveryRequired : *state.error());
        }
        const auto entries = scratch.list(directory);
        if (!entries) {
            return StoreStatus::failure(*entries.error());
        }
        if (!directory.empty() && entries.value()->empty()) {
            return StoreStatus::failure(StoreError::Conflict);
        }
        for (const auto& child : *entries.value()) {
            if (child.directory) {
                const auto first = plan.lower_bound(child.key);
                if (first == plan.end() || (first->first.parent_path() != child.key && first->first.parent_path().parent_path() != child.key)) {
                    return StoreStatus::failure(StoreError::Conflict);
                }
                const auto result = verify(scratch, child.key, plan, matched);
                if (!result) {
                    return result;
                }
            } else {
                const auto found = plan.find(child.key);
                const auto bytes = scratch.read(child.key);
                if (found == plan.end() || !bytes || *bytes.value() != found->second) {
                    return StoreStatus::failure(StoreError::Conflict);
                }
                ++matched;
            }
        }
        return StoreStatus::success({ });
    }
} // namespace

StoreStatus migrate_players(AtomicFileStore& scratch, const std::vector<SnapshotFile>& snapshot, MigrationIssue* out_issue)
{
    if (out_issue) {
        *out_issue = { };
    }
    const auto refuse = [&](StoreError error, MigrationIssue issue) {
        if (out_issue) {
            *out_issue = issue;
        }
        return StoreStatus::failure(error);
    };
    Import importer;
    for (std::size_t index = 0; index < snapshot.size(); ++index) {
        const auto& file = snapshot[index];
        if (!importer.sources.emplace(file.key, Input { file.bytes, index + 1 }).second) {
            return refuse(StoreError::Conflict, { index + 1, Reason::DuplicateKey });
        }
    }
    for (std::size_t index = 0; index < snapshot.size(); ++index) {
        const auto& file = snapshot[index];
        if (file.key.find("accounts/") != 0) {
            continue;
        }
        const auto separators = std::count(file.key.begin(), file.key.end(), '/');
        if ((separators == 2 || file.key.substr(file.key.rfind('/') + 1) == "account.json") && !importer.account(file, index + 1)) {
            return refuse(StoreError::CorruptData, importer.issue);
        }
    }
    if (!importer.sources.empty()) {
        return refuse(StoreError::Conflict, { importer.sources.begin()->second.position, Reason::Unclaimed });
    }
    if (importer.accounts.empty()) {
        return refuse(StoreError::Conflict, { 0, Reason::MissingAccount });
    }
    auto& plan = importer.outputs;
    plan.emplace(COUNTER, checkpoint(importer.highest));
    std::size_t matched = 0;
    const auto checked = verify(scratch, { }, plan, matched);
    if (!checked || matched == plan.size()) {
        return checked;
    }
    if (matched) {
        return StoreStatus::failure(StoreError::Conflict);
    }
    const auto guard = scratch.begin_write();
    if (!guard) {
        return StoreStatus::failure(*guard.error());
    }
    auto& batch = **guard.value();
    for (auto& item : plan) {
        const auto staged = scratch.stage(batch, item.first, std::move(item.second), { FileAccess::Private, true, true });
        if (!staged) {
            return staged;
        }
    }
    return batch.commit();
}

StoreResult<std::uint64_t> detail::high_water(const AtomicFileStore& scratch)
{
    using Response = StoreResult<std::uint64_t>;
    const auto state = scratch.inspect_recovery();
    if (!state || !state.value()->empty()) {
        return Response::failure(state ? StoreError::RecoveryRequired : *state.error());
    }
    const auto bytes = scratch.read(COUNTER);
    if (!bytes) {
        return Response::failure(*bytes.error());
    }
    const auto& saved = *bytes.value();
    std::uint64_t highest = 0;
    const auto parsed = std::from_chars(saved.data(), saved.data() + saved.size(), highest);
    if (parsed.ec != std::errc() || highest < LEGACY_LIMIT || saved != checkpoint(highest)) {
        return Response::failure(StoreError::CorruptData);
    }
    return Response::success(highest);
}

StoreResult<domain_ids::PersistentId> allocate_player_id(AtomicFileStore& scratch)
{
    using Response = StoreResult<Identity>;
    static std::mutex allocation;
    std::lock_guard<std::mutex> lock(allocation);
    const auto saved = detail::high_water(scratch);
    if (!saved) {
        return Response::failure(*saved.error());
    }
    const auto highest = *saved.value();
    if (highest == std::numeric_limits<std::uint64_t>::max()) {
        return Response::failure(StoreError::Conflict);
    }
    const auto advanced = scratch.replace(COUNTER, checkpoint(highest + 1));
    if (!advanced) {
        return Response::failure(*advanced.error());
    }
    return Response::success(Identity { highest + 1 });
}
} // namespace rots::storage_fs
