#include "rots/storage_fs/player_import_plan.h"
#include "rots/persistence_codec/identity.h"
#include "rots/persistence_codec/legacy_password.h"
#include "rots/persistence_codec/player_codec.h"
#include "rots/storage_fs/game_player_paths.h"
#include "storage_paths.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <set>
#include <utility>

namespace rots::storage_fs {
using namespace persistence_codec;
using namespace persistence_dto;
namespace {
    using Refusal = PlayerImportRefusal;

    constexpr std::string_view PLAYER = ".character.json";
    constexpr std::string_view INVENTORY = ".objects.json";
    constexpr std::string_view EXPLOITS = ".exploits.json";
    constexpr std::string_view CLAIM = ".claim.json";

    // One snapshot file.
    struct Input {
        std::string_view bytes; // Borrowed from the snapshot.
        std::size_t position = 0; // One-based snapshot position.
    };
    using Sources = std::map<std::string, Input>;

    // A legacy player file name: <name>, or <name>.<level>.<race>.<id>.<login>.<flags>.
    struct LegacyName {
        std::string name; // Character name before the first dot.
        std::uint64_t indexed_id = 0; // ID the server's index takes from the name; 0 for none.
        bool versioned = false; // True for the five-field form.
    };

    // Which of a character's player files the import converts.
    enum class PlayerSource {
        JSON, // The account's own copy.
        LEGACY // The old text file.
    };

    // One character on its way into the plan.
    struct Candidate {
        std::string name; // Normalized.
        std::size_t position = 0; // Snapshot position of its player file, or of its account.
        bool owned = false; // An account lists it.
        bool staff_only = false; // Unowned and without a usable password.
        bool without_inventory = false; // It had no object file.
        bool without_history = false; // It had no exploit file.
        std::uint64_t id = 0; // Player ID; 0 until its player file has been read.
        std::set<std::uint64_t> all_ids; // That ID and any its legacy file names carry.
        std::map<std::filesystem::path, std::string> outputs; // Published only if nothing holds it.
        std::optional<HeldEntry> held; // First problem.
        std::optional<RescuedEntry> rescued; // Set when its inventory lost its end.
    };

    // Splits key into its '/'-separated parts.
    std::vector<std::string> parts(std::string_view key)
    {
        std::vector<std::string> result;
        while (true) {
            const auto slash = key.find('/');
            const auto part = key.substr(0, slash);
            result.emplace_back(part);
            if (slash == key.npos) {
                return result;
            }
            key.remove_prefix(slash + 1);
        }
    }

    // Reads a legacy player file name. Returns nullopt for one the server would index wrongly.
    std::optional<LegacyName> legacy_name(std::string_view file)
    {
        constexpr std::size_t INDEXED_LENGTH = 79; // The server's index reads no further.
        constexpr std::size_t FIELD_COUNT = 5; // Fields after the name.
        constexpr std::size_t ID_FIELD = 2; // Position of the ID among them.
        LegacyName result;
        const auto name_end = file.find('.');
        result.name = file.substr(0, name_end);
        if (file.size() > INDEXED_LENGTH || !valid_name(result.name)) {
            return std::nullopt;
        }

        if (result.name.size() == file.size()) {
            return result;
        }

        result.versioned = true;
        file.remove_prefix(result.name.size() + 1);
        for (std::size_t field = 0; field < FIELD_COUNT; ++field) {
            const auto dot = file.find('.');
            const auto value = file.substr(0, dot);
            const bool last = field + 1 == FIELD_COUNT;
            if (value.empty() || value.find_first_not_of("0123456789") != value.npos
                || last != (dot == file.npos)) {
                return std::nullopt;
            }

            if (field == ID_FIELD) {
                const auto parsed = std::from_chars(
                    value.data(), value.data() + value.size(), result.indexed_id);
                if (parsed.ec != std::errc() || result.indexed_id == 0) {
                    return std::nullopt;
                }
            }

            if (!last) {
                file.remove_prefix(dot + 1);
            }
        }
        return result;
    }

    // True when path is file, optionally below plain subfolders of the account's folder.
    bool safe_link(std::string_view path, std::string_view file)
    {
        const auto components = parts(path);
        const auto plain = [](const std::string& component) -> bool {
            return !component.empty() && component != "." && component != ".."
                && component.find_first_of("\\:") == component.npos;
        };
        return components.back() == file && std::all_of(components.begin(), components.end(), plain);
    }

    // True for <root>/<bucket>/<file> in a folder the server reads characters from.
    bool holds_characters(const std::vector<std::string>& components)
    {
        constexpr std::array<std::string_view, 5> BUCKETS { "A-E", "F-J", "K-O", "P-T", "U-Z" };
        return components.size() == 3
            && std::find(BUCKETS.begin(), BUCKETS.end(), components[1]) != BUCKETS.end();
    }

    // True for a hidden file, which the server skips everywhere.
    bool hidden(const std::string& file) { return !file.empty() && file.front() == '.'; }

    bool ends_with(std::string_view text, std::string_view ending)
    {
        return text.size() > ending.size() && text.substr(text.size() - ending.size()) == ending;
    }

    // Consumes a snapshot file by file. Whatever is left at the end belongs to no character.
    class Planner {
    public:
        explicit Planner(const ClaimHasher& hasher)
            : hash_password(hasher)
        {
        }

        // Returns false when the whole import must be refused; refusal() then says why.
        bool run(const std::vector<SnapshotFile>& snapshot)
        {
            for (std::size_t index = 0; index < snapshot.size(); ++index) {
                const auto& file = snapshot[index];
                if (!sources.emplace(file.key, Input { file.bytes, index + 1 }).second) {
                    return refuse(index + 1, Refusal::Reason::DUPLICATE_KEY);
                }
            }

            if (!accounts() || !stray_account_files() || !unowned_characters()) {
                return false;
            }
            count_remaining();
            hold_shared_ids();
            finish();
            return true;
        }

        const Refusal& refusal() const { return problem; }
        PlayerImportPlan take() { return std::move(plan); }

    private:
        // Record why the import stops and return false.
        bool refuse(std::size_t position, Refusal::Reason reason)
        {
            problem = { position, reason };
            return false;
        }

        // Record why a character is held out. Keeps the first problem.
        static void hold(Candidate& in_out_character, std::size_t position, HoldReason reason)
        {
            if (!in_out_character.held) {
                in_out_character.held = HeldEntry { position, reason, in_out_character.name };
            }
        }

        // Remove and return a source, or nullopt when the snapshot does not hold it.
        std::optional<Input> take_source(const std::string& key)
        {
            const auto found = sources.find(key);
            if (found == sources.end()) {
                return std::nullopt;
            }
            const auto input = found->second;
            sources.erase(found);
            return input;
        }

        // Read every account before any character, so no owned character can look unowned.
        bool accounts()
        {
            std::vector<std::pair<AccountRecord, std::size_t>> owners;
            std::set<std::string> names;
            std::set<std::string> emails;
            std::vector<std::string> keys;
            for (const auto& source : sources) {
                const auto components = parts(source.first);
                const auto& file = components.back();
                const bool flat_record
                    = components.size() == 3 && ends_with(file, ".json") && !hidden(file);
                const bool record
                    = components.front() == "accounts" && (flat_record || file == "account.json");
                if (record) {
                    keys.push_back(source.first);
                }
            }

            for (const auto& key : keys) {
                const auto input = *take_source(key);
                const auto parsed = decode_account(input.bytes);
                if (!parsed) {
                    return refuse(input.position, Refusal::Reason::INVALID_ACCOUNT);
                }

                const auto& account = *parsed.value();
                const auto encoded = encode_account(account);
                const auto folder = game_account_folder(account.normalized_email);
                const auto& name = account.account_name;
                const auto flat = "accounts/" + game_bucket(name) + "/" + name + ".json";
                if (!encoded || *encoded.value() != input.bytes
                    || !valid_email(account.normalized_email)
                    || (key != folder + "account.json" && key != flat)
                    || account.characters.size() != account.character_links.size()) {
                    return refuse(input.position, Refusal::Reason::INVALID_ACCOUNT);
                }

                const bool new_name = names.insert(name).second;
                const bool new_email = emails.insert(account.normalized_email).second;
                if (!new_name || !new_email) {
                    return refuse(input.position, Refusal::Reason::SHARED_ACCOUNT);
                }

                const std::filesystem::path destination = folder + "account.json";
                if (!detail::valid_key(destination)) {
                    return refuse(input.position, Refusal::Reason::UNPORTABLE_NAME);
                }
                plan.outputs.emplace(destination, input.bytes);
                ++plan.counts.accounts;
                account_folders.insert(folder);
                owners.emplace_back(account, input.position);
            }

            for (const auto& owner : owners) {
                const auto folder = game_account_folder(owner.first.normalized_email);
                if (!owned_characters(owner.first, owner.second) || !vaults(folder)) {
                    return false;
                }
            }
            return true;
        }

        // Convert or copy everyone on one account's list.
        bool owned_characters(const AccountRecord& account, std::size_t position)
        {
            const auto folder = game_account_folder(account.normalized_email);
            for (const auto& link : account.character_links) {
                Candidate character;
                character.name = normalize(link.character_name);
                character.position = position;
                character.owned = true;
                if (link.character_path != character.name + std::string(PLAYER)
                    || link.exploits_path != character.name + std::string(EXPLOITS)
                    || !safe_link(link.object_path, character.name + std::string(INVENTORY))) {
                    return refuse(position, Refusal::Reason::INVALID_ACCOUNT);
                }

                if (!owned.insert(character.name).second) {
                    return refuse(position, Refusal::Reason::SHARED_CHARACTER);
                }

                auto source = PlayerSource::LEGACY;
                if (sources.count(folder + link.character_path)) {
                    source = PlayerSource::JSON;
                }
                const auto legacy = legacy_player(character, source);
                player(character, folder + link.character_path, legacy);
                inventory(character, folder + link.object_path, source);
                exploits(character, folder + link.exploits_path, source);
                // An early conversion's backup can hold the whole legacy file, with its
                // recoverable password, so it is never published.
                const auto backup = take_source(folder + character.name + ".migration.json");
                plan.counts.leftovers += backup.has_value();
                characters.push_back(std::move(character));
            }
            return true;
        }

        // Check and copy one account's vaults.
        bool vaults(const std::string& folder)
        {
            for (const std::string file :
                { "vault_light.json", "vault_dark.json", "vault_third.json" }) {
                const auto input = take_source(folder + file);
                if (!input) {
                    continue;
                }

                const auto parsed = decode_vault(input->bytes);
                if (!parsed) {
                    return refuse(input->position, Refusal::Reason::INVALID_VAULT);
                }
                const auto encoded = encode_vault(*parsed.value());
                if (!encoded || *encoded.value() != input->bytes) {
                    return refuse(input->position, Refusal::Reason::INVALID_VAULT);
                }
                plan.outputs.emplace(folder + file, input->bytes);
                ++plan.counts.vaults;
            }
            return true;
        }

        // Deal with what the accounts left in their folders. Returns false for a folder without
        // an account record, whose lost list could make its characters look unowned.
        bool stray_account_files()
        {
            std::vector<std::string> keys;
            for (const auto& source : sources) {
                if (parts(source.first).front() == "accounts") {
                    keys.push_back(source.first);
                }
            }

            for (const auto& key : keys) {
                const auto input = *take_source(key);
                const auto components = parts(key);
                const auto& file = components.back();
                if (hidden(file)) {
                    ++plan.counts.unrelated;
                    continue;
                }

                if (components.size() > 3) {
                    const auto folder
                        = components[0] + "/" + components[1] + "/" + components[2] + "/";
                    if (!account_folders.count(folder)) {
                        return refuse(input.position, Refusal::Reason::MISSING_ACCOUNT);
                    }
                }

                plan.held.push_back({ input.position, HoldReason::UNEXPECTED_FILE });
                const auto name_end = file.find('.');
                const auto name = normalize(file.substr(0, name_end));
                strays.emplace(name, input.position);
            }

            for (auto& character : characters) {
                const auto stray = strays.find(character.name);
                if (stray != strays.end()) {
                    hold(character, stray->second, HoldReason::STRAY_FILE);
                }
            }
            return true;
        }

        // Remove and return <folder>/<bucket>/<name><extension>, or nullopt when there is none.
        // A name that does not start with a letter has no legacy files of its own: its folder is
        // the one for deleted characters.
        std::optional<Input> take_legacy(
            const std::string& folder, const std::string& name, const std::string& extension)
        {
            const auto bucket = game_bucket(name);
            if (bucket == "ZZZ") {
                return std::nullopt;
            }
            return take_source(folder + "/" + bucket + "/" + name + extension);
        }

        // A character's legacy player file and the ID its name carries.
        struct LegacyPlayer {
            Input input; // The file the server's index prefers.
            std::uint64_t indexed_id = 0; // 0 when the name has no ID.
        };

        // Take the character's legacy player files and return the one to convert: the versioned
        // file, or a flat one without it. The others are leftovers, and so are all of them when
        // source is JSON. Holds a character with several versions.
        std::optional<LegacyPlayer> legacy_player(Candidate& in_out_character, PlayerSource source)
        {
            const bool superseded = source == PlayerSource::JSON;
            const auto flat = "players/" + game_bucket(in_out_character.name) + "/"
                + in_out_character.name;
            std::vector<std::string> keys;
            const auto prefix = flat + ".";
            if (game_bucket(in_out_character.name) != "ZZZ") {
                auto entry = sources.lower_bound(prefix);
                while (entry != sources.end() && entry->first.find(prefix) == 0) {
                    // A file inside a folder named like a player file is not one of its versions.
                    if (entry->first.find('/', prefix.size()) == std::string::npos) {
                        keys.push_back(entry->first);
                    }
                    ++entry;
                }
            }

            std::optional<LegacyPlayer> versioned;
            for (const auto& key : keys) {
                const auto input = *take_source(key);
                const auto file_start = key.rfind('/') + 1;
                const auto file = key.substr(file_start);
                const auto name = legacy_name(file);
                if (name && !superseded) {
                    in_out_character.all_ids.insert(name->indexed_id);
                }

                if (!name) {
                    plan.held.push_back({ input.position, HoldReason::UNEXPECTED_FILE });
                } else if (superseded) {
                    ++plan.counts.leftovers;
                } else if (versioned) {
                    hold(in_out_character, input.position, HoldReason::AMBIGUOUS_VERSION);
                } else {
                    versioned = LegacyPlayer { input, name->indexed_id };
                }
            }

            const auto unversioned = take_legacy("players", in_out_character.name, "");
            if (unversioned && !superseded && !versioned) {
                return LegacyPlayer { *unversioned, 0 };
            }
            plan.counts.leftovers += unversioned.has_value();
            return versioned;
        }

        // Add one converted or copied file to the character. Holds it when the name cannot be
        // published everywhere.
        static void publish(Candidate& in_out_character, const std::filesystem::path& destination,
            const Input& source, std::string bytes)
        {
            if (!detail::valid_key(destination)) {
                hold(in_out_character, source.position, HoldReason::UNPORTABLE_NAME);
                return;
            }
            in_out_character.outputs.emplace(destination, std::move(bytes));
        }

        // Publish the player file from its JSON, or else from the legacy file. Like inventory()
        // and exploits(), it holds the character on a problem and always uses up its sources.
        void player(Candidate& in_out_character, const std::string& destination,
            const std::optional<LegacyPlayer>& legacy)
        {
            const auto current = take_source(destination);
            if (!current && !legacy) {
                hold(in_out_character, in_out_character.position, HoldReason::MISSING_PLAYER);
                return;
            }

            Input input;
            std::uint64_t indexed_id = 0;
            auto parse = LegacyMigrationAdapter::player;
            if (current) {
                input = *current;
                parse = decode_character;
            } else {
                input = legacy->input;
                indexed_id = legacy->indexed_id;
            }

            in_out_character.position = input.position;
            const auto parsed = parse(input.bytes);
            if (!parsed) {
                hold(in_out_character, input.position, HoldReason::INVALID_PLAYER);
                return;
            }

            const auto& record = *parsed.value();
            in_out_character.id = record.persistent_id.value();
            in_out_character.all_ids.insert(in_out_character.id);
            if (normalize(record.name) != in_out_character.name) {
                hold(in_out_character, input.position, HoldReason::NAME_CONFLICT);
                return;
            }

            if (in_out_character.id == 0 || (indexed_id && indexed_id != in_out_character.id)) {
                hold(in_out_character, input.position, HoldReason::ID_CONFLICT);
                return;
            }

            const auto encoded = encode_character(record);
            if (!encoded || (current && *encoded.value() != input.bytes)) {
                hold(in_out_character, input.position, HoldReason::INVALID_PLAYER);
                return;
            }
            publish(in_out_character, destination, input, *encoded.value());
        }

        // Publish the inventory from its JSON, or else from the legacy file, rescuing one whose
        // own objects are whole. A character from a legacy player file that has neither gets the
        // empty crash save the game's own conversion writes.
        void inventory(
            Candidate& in_out_character, const std::string& destination, PlayerSource source)
        {
            constexpr std::int32_t CRASH_SAVE = 1; // RENT_CRASH in structs.h.
            const auto legacy = take_legacy("plrobjs", in_out_character.name, ".obj");
            if (const auto current = take_source(destination)) {
                plan.counts.leftovers += legacy.has_value();
                const auto parsed = decode_inventory(current->bytes);
                copy(in_out_character, destination, *current, parsed, encode_inventory,
                    HoldReason::INVALID_INVENTORY);
                return;
            }

            InventoryBundleRecord record;
            Input input { { }, in_out_character.position };
            if (legacy) {
                input = *legacy;
                const auto parsed = LegacyMigrationAdapter::inventory(input.bytes);
                if (parsed) {
                    record = *parsed.value();
                } else {
                    const auto rescued = LegacyMigrationAdapter::rescue_inventory(input.bytes);
                    if (!rescued) {
                        hold(in_out_character, input.position, HoldReason::INVALID_INVENTORY);
                        return;
                    }
                    record = rescued.value()->record;
                    in_out_character.rescued
                        = RescuedEntry { input.position, rescued.value()->first_lost };
                }
            } else {
                in_out_character.without_inventory = true;
                if (source == PlayerSource::JSON) {
                    return; // The game reads the missing file as empty.
                }
                record.rent_code = CRASH_SAVE;
            }

            const auto encoded = encode_inventory(record);
            if (!encoded) {
                hold(in_out_character, input.position, HoldReason::INVALID_INVENTORY);
                return;
            }
            publish(in_out_character, destination, input, *encoded.value());
        }

        // Publish the exploit history from its JSON, or else from the legacy file. A character
        // from a legacy player file that has neither gets an empty history.
        void exploits(
            Candidate& in_out_character, const std::string& destination, PlayerSource source)
        {
            const auto legacy = take_legacy("exploits", in_out_character.name, ".exploits");
            if (const auto current = take_source(destination)) {
                plan.counts.leftovers += legacy.has_value();
                const auto parsed = decode_exploits(current->bytes);
                copy(in_out_character, destination, *current, parsed, encode_exploits,
                    HoldReason::INVALID_EXPLOITS);
                return;
            }

            ExploitHistory history;
            Input input { { }, in_out_character.position };
            if (legacy) {
                input = *legacy;
                const auto parsed = LegacyMigrationAdapter::exploits(input.bytes);
                if (!parsed) {
                    hold(in_out_character, input.position, HoldReason::INVALID_EXPLOITS);
                    return;
                }
                history = *parsed.value();
            } else {
                in_out_character.without_history = true;
                if (source == PlayerSource::JSON) {
                    return; // The game reads the missing file as empty.
                }
            }

            const auto encoded = encode_exploits(history);
            if (!encoded) {
                hold(in_out_character, input.position, HoldReason::INVALID_EXPLOITS);
                return;
            }
            publish(in_out_character, destination, input, *encoded.value());
        }

        // Publish a JSON file unchanged once its record encodes back to the same bytes.
        template <class Record>
        static void copy(Candidate& in_out_character, const std::string& destination,
            const Input& input, const Result<Record>& parsed,
            Result<std::string> (*encode)(const Record&), HoldReason reason)
        {
            if (!parsed) {
                hold(in_out_character, input.position, reason);
                return;
            }
            const auto encoded = encode(*parsed.value());
            if (!encoded || *encoded.value() != input.bytes) {
                hold(in_out_character, input.position, reason);
                return;
            }
            publish(in_out_character, destination, input, std::string(input.bytes));
        }

        // Convert every legacy player file no account claimed. Returns false when a password
        // could not be hashed.
        bool unowned_characters()
        {
            std::set<std::string> names;
            std::vector<std::string> unexpected;
            for (const auto& source : sources) {
                const auto components = parts(source.first);
                if (components.front() != "players" || !holds_characters(components)
                    || hidden(components[2])) {
                    continue;
                }

                const auto name = legacy_name(components[2]);
                if (name && game_bucket(name->name) == components[1]) {
                    names.insert(name->name);
                } else {
                    unexpected.push_back(source.first);
                }
            }

            for (const auto& key : unexpected) {
                const auto input = *take_source(key);
                plan.held.push_back({ input.position, HoldReason::UNEXPECTED_FILE });
            }

            for (const auto& name : names) {
                Candidate character;
                character.name = name;
                const auto legacy = legacy_player(character, PlayerSource::LEGACY);
                const auto player_path = unclaimed_file(name, PLAYER);
                const auto inventory_path = unclaimed_file(name, INVENTORY);
                const auto exploits_path = unclaimed_file(name, EXPLOITS);
                player(character, player_path, legacy);
                inventory(character, inventory_path, PlayerSource::LEGACY);
                exploits(character, exploits_path, PlayerSource::LEGACY);
                const auto stray = strays.find(name);
                if (stray != strays.end()) {
                    hold(character, stray->second, HoldReason::POSSIBLY_OWNED);
                }

                if (!character.held && !claim(character, legacy->input)) {
                    return false;
                }
                characters.push_back(std::move(character));
            }
            return true;
        }

        // Add the claim file. Returns false when a usable password could not be hashed, because
        // marking the character staff-only instead would lock its player out silently.
        bool claim(Candidate& in_out_character, const Input& player_file)
        {
            ClaimRecord record;
            record.persistent_id = domain_ids::PersistentId { in_out_character.id };
            in_out_character.staff_only = true;
            if (const auto password = recover_legacy_password(player_file.bytes)) {
                auto verifier = hash_password(*password);
                if (!verifier) {
                    return refuse(player_file.position, Refusal::Reason::HASH_FAILED);
                }
                record.method = ClaimRecord::Method::LEGACY_PASSWORD;
                record.password_hash = std::move(*verifier);
                in_out_character.staff_only = false;
            }

            const auto encoded = encode_claim(record);
            if (!encoded) {
                return refuse(player_file.position, Refusal::Reason::HASH_FAILED);
            }
            const auto destination = unclaimed_file(in_out_character.name, CLAIM);
            publish(in_out_character, destination, player_file, *encoded.value());
            return true;
        }

        // Account for every file no character used.
        void count_remaining()
        {
            for (const auto& source : sources) {
                const auto components = parts(source.first);
                const auto& top = components.front();
                const auto& file = components.back();
                if (top == "legacy_archive"
                    || (components.size() == 3 && components[1] == "ZZZ")) {
                    ++plan.counts.archived;
                } else if (holds_characters(components)
                    && ((top == "plrobjs" && ends_with(file, ".obj"))
                        || (top == "exploits" && ends_with(file, ".exploits")))) {
                    ++plan.counts.orphans;
                } else {
                    ++plan.counts.unrelated;
                }
            }
        }

        // Hold characters that share a player ID. An owned one keeps its place against unowned
        // ones. Characters held for another reason still count, by the ID in their file name when
        // the file itself cannot be read.
        void hold_shared_ids()
        {
            // How many characters use one ID.
            struct Uses {
                std::size_t owned = 0; // On an account's list.
                std::size_t all = 0; // Anywhere.
            };
            std::map<std::uint64_t, Uses> uses;
            for (const auto& character : characters) {
                for (const auto id : character.all_ids) {
                    auto& entry = uses[id];
                    entry.owned += character.owned;
                    ++entry.all;
                }
            }
            uses.erase(0); // A flat file name carries no ID.

            for (auto& character : characters) {
                for (const auto id : character.all_ids) {
                    const auto entry = uses.find(id);
                    if (entry == uses.end()) {
                        continue;
                    }

                    auto rivals = entry->second.all;
                    if (character.owned) {
                        rivals = entry->second.owned;
                    }

                    if (rivals > 1) {
                        hold(character, character.position, HoldReason::ID_CONFLICT);
                    }
                }
            }
        }

        // Move every character nothing holds into the plan.
        void finish()
        {
            for (auto& character : characters) {
                if (character.held) {
                    plan.held.push_back(*character.held);
                    continue;
                }
                plan.outputs.merge(character.outputs);
                plan.counts.owned += character.owned;
                plan.counts.unclaimed += !character.owned;
                plan.counts.staff_only += character.staff_only;
                plan.counts.without_inventory += character.without_inventory;
                plan.counts.without_history += character.without_history;
                if (character.rescued) {
                    plan.rescued.push_back(*character.rescued);
                }
            }

            const auto earlier = [](const auto& left, const auto& right) -> bool {
                return left.position < right.position;
            };
            std::stable_sort(plan.held.begin(), plan.held.end(), earlier);
            std::stable_sort(plan.rescued.begin(), plan.rescued.end(), earlier);
        }

        const ClaimHasher& hash_password; // Borrowed for one run.
        Sources sources; // Files no step has used yet.
        std::vector<Candidate> characters; // Every character found, held or not.
        std::set<std::string> owned; // Names on any account's list.
        std::set<std::string> account_folders; // Folders of the accounts read.
        std::map<std::string, std::size_t> strays; // Unused account files by character name.
        PlayerImportPlan plan; // The result so far.
        Refusal problem; // Why run() returned false.
    };
} // namespace

bool import_reads(std::string_view key)
{
    const auto components = parts(key);
    const auto& top = components.front();
    if (top == "accounts") {
        return true;
    }
    return holds_characters(components)
        && (top == "players" || top == "plrobjs" || top == "exploits");
}

outcome::Outcome<PlayerImportPlan, PlayerImportRefusal> plan_player_import(
    const std::vector<SnapshotFile>& snapshot, const ClaimHasher& hash_password)
{
    using Response = outcome::Outcome<PlayerImportPlan, PlayerImportRefusal>;
    Planner planner(hash_password);
    if (!planner.run(snapshot)) {
        return Response::failure(planner.refusal());
    }
    return Response::success(planner.take());
}
} // namespace rots::storage_fs
