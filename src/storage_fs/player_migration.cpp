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
    using Source = std::map<std::string, std::string_view>;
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
        Source sources; // Borrowed bytes indexed by canonical source path.
        Plan outputs; // Validated, uniquely addressed private destinations.
        std::set<std::string> accounts; // Account names also key vaults.
        std::set<std::string> roster; // A character may have only one owner.
        std::set<std::uint64_t> ids; // Identity collisions block publication.
        std::uint64_t highest = LEGACY_LIMIT; // Reserve even retired legacy IDs.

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
                return extension != ".character.json";
            }
            const auto parsed = current ? decode(found->second) : convert(found->second);
            if (!parsed || !observe(key, *parsed.value())) {
                return false;
            }
            auto record = *parsed.value();
            if constexpr (std::is_same_v<Record, CharacterRecord>) {
                if (indexed_id && record.persistent_id.value() != indexed_id) {
                    return false;
                }
            }
            if constexpr (std::is_same_v<Record, InventoryBundleRecord>) {
                if (!current) {
                    // The first login infers unrecorded enchants only on converted v1 files.
                    record.schema_version = 1;
                }
            }
            const auto encoded = encode(record);
            if (!encoded || (current && *encoded.value() != found->second)) {
                return false;
            }
            sources.erase(found);
            return outputs.emplace(asset(key, extension), *encoded.value()).second;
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
                return false;
            }
            auto suffix = std::string_view(first->first).substr(prefix.size());
            for (int index = 0; index < 5; ++index) {
                const auto dot = suffix.find('.');
                const auto value = suffix.substr(0, dot);
                if (value.empty() || value.find_first_not_of("0123456789") != value.npos || ((index == 4) != (dot == suffix.npos))) {
                    return false;
                }
                if (index == 2) {
                    // The legacy player table takes its identity from the filename.
                    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), out_indexed_id);
                    if (parsed.ec != std::errc() || !out_indexed_id || out_indexed_id > LEGACY_LIMIT) {
                        return false;
                    }
                }
                if (index < 4) {
                    suffix.remove_prefix(dot + 1);
                }
            }
            auto next = std::next(first);
            if (next != sources.end() && next->first.find(prefix) == 0) {
                return false;
            }
            sources[flat] = first->second;
            sources.erase(first);
            return true;
        }

        bool character(const AccountRecord& owner, const AccountRecord::Link& link)
        {
            const auto& name = link.character_name;
            if (link.character_path != name + ".character.json" || link.exploits_path != name + ".exploits.json" || !safe_object_key(link.object_path, name + ".objects.json")) {
                return false;
            }
            const CharacterKey key { owner.normalized_email, name };
            const auto prefix = account_prefix(owner);
            const auto tail = "/" + bucket(name) + "/" + name;
            std::uint64_t indexed_id = 0;
            if (!resolve_version("players" + tail, indexed_id)) {
                return false;
            }
            const bool legacy = sources.count("players" + tail) != 0;
            if (!roster.insert(name).second
                || !asset_file(key, prefix + link.character_path, ".character.json", "players" + tail, decode_character, LegacyMigrationAdapter::player, encode_character, indexed_id)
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
                    return false;
                }
                outputs.try_emplace(asset(key, ".objects.json"), *inventory.value());
                outputs.try_emplace(asset(key, ".exploits.json"), *history.value());
            }
            const auto snapshot = sources.find(prefix + name + ".migration.json");
            if (snapshot != sources.end()) {
                outputs.emplace(asset(key, ".migration.json"), snapshot->second);
                sources.erase(snapshot);
            }
            return true;
        }

        bool account(const SnapshotFile& file)
        {
            const auto parsed = decode_account(file.bytes);
            if (!parsed) {
                return false;
            }
            const auto& owner = *parsed.value();
            const auto encoded = encode_account(owner);
            if (!encoded || *encoded.value() != file.bytes || !valid_email(owner.normalized_email) || !account_key(file.key, owner)
                || !accounts.insert(owner.account_name).second || !outputs.emplace(account_directory(owner.normalized_email) / "account.json", file.bytes).second) {
                return false;
            }
            // Decoding adds links for every roster entry. Remaining extras have no owner.
            if (owner.characters.size() != owner.character_links.size()) {
                return false;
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
                    const auto loaded = decode_vault(vault->second);
                    if (!loaded) {
                        return false;
                    }
                    highest = std::max(highest, largest_loader(*loaded.value()));
                    const auto saved = encode_vault(*loaded.value());
                    if (!saved || *saved.value() != vault->second) {
                        return false;
                    }
                    outputs.emplace(vault_path(owner.account_name, side), vault->second);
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
            return StoreStatus::failure(StoreError::RecoveryRequired);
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

StoreStatus migrate_players(AtomicFileStore& scratch, const std::vector<SnapshotFile>& snapshot)
{
    Import importer;
    for (const auto& file : snapshot) {
        if (!importer.sources.emplace(file.key, file.bytes).second) {
            return StoreStatus::failure(StoreError::Conflict);
        }
    }
    for (const auto& file : snapshot) {
        if (file.key.find("accounts/") != 0) {
            continue;
        }
        const auto separators = std::count(file.key.begin(), file.key.end(), '/');
        if ((separators == 2 || file.key.substr(file.key.rfind('/') + 1) == "account.json") && !importer.account(file)) {
            return StoreStatus::failure(StoreError::CorruptData);
        }
    }
    if (!importer.sources.empty() || importer.accounts.empty()) {
        return StoreStatus::failure(StoreError::Conflict);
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
        return Response::failure(StoreError::RecoveryRequired);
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
