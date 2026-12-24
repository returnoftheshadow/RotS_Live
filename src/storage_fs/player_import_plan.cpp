#include "rots/storage_fs/player_import_plan.h"
#include "rots/persistence_codec/legacy_password.h"
#include "rots/persistence_codec/player_codec.h"
#include "rots/storage_fs/game_player_paths.h"
#include "rots/storage_keys/identity.h"
#include "rots/storage_keys/player_file_name.h"
#include "rots/storage_keys/player_paths.h"
#include "storage_paths.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <set>
#include <utility>

namespace rots::storage_fs {
using namespace persistence_codec;
using namespace persistence_dto;
using namespace storage_keys;
namespace {
    using Refusal = PlayerImportRefusal;

    constexpr std::string_view CLAIM = ".claim.json";

    // One snapshot file.
    struct Input {
        std::string_view bytes; // Borrowed from the snapshot.
        std::size_t position = 0; // One-based snapshot position.
    };
    using Sources = std::map<std::string, Input, std::less<>>;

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
            const std::size_t slash = key.find('/');
            const std::string_view part = key.substr(0, slash);
            result.emplace_back(part);
            if (slash == key.npos) {
                return result;
            }
            key.remove_prefix(slash + 1);
        }
    }

    // Reads a legacy player file name. Returns nullopt for one the server would index wrongly.
    std::optional<LegacyPlayerFileName> legacy_name(std::string_view file)
    {
        constexpr std::size_t INDEXED_LENGTH = 79; // The server's index reads no further.
        const std::optional<LegacyPlayerFileName> name = parse_player_file_name(file);
        if (!name || file.size() > INDEXED_LENGTH || !valid_name(name->name)) {
            return std::nullopt;
        }

        const bool flat = name->fields == PlayerFileFields::NONE;
        const bool versioned = name->fields == PlayerFileFields::NUMBERS && name->indexed_id != 0;
        if (!flat && !versioned) {
            return std::nullopt;
        }
        return name;
    }

    // True for <root>/<bucket>/<file> in a folder the server reads characters from.
    bool holds_characters(const std::vector<std::string>& components)
    {
        return components.size() == 3 && components[1] != OTHER_FOLDER
            && std::find(PLAYER_FOLDERS.begin(), PLAYER_FOLDERS.end(), components[1])
            != PLAYER_FOLDERS.end();
    }

    // True for a hidden file, which the server skips everywhere.
    bool hidden(std::string_view file) { return !file.empty() && file.front() == '.'; }

    // True when text strictly ends with ending.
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
                const SnapshotFile& file = snapshot[index];
                if (!sources.emplace(file.key, Input { file.bytes, index + 1 }).second) {
                    return refuse(index + 1, Refusal::Reason::DUPLICATE_KEY);
                }
            }

            if (!accounts()) {
                return false;
            }

            if (!stray_account_files()) {
                return false;
            }

            if (!unowned_characters()) {
                return false;
            }
            count_remaining();
            hold_shared_ids();
            finish();
            return true;
        }

        // Returns why run() refused the import.
        const Refusal& refusal() const { return problem; }
        // Moves out the completed import plan after run() succeeds.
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
        std::optional<Input> take_source(std::string_view key)
        {
            const auto found = sources.find(key);
            if (found == sources.end()) {
                return std::nullopt;
            }
            const Input input = found->second;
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
            for (const std::pair<const std::string, Input>& source : sources) {
                const std::vector<std::string> components = parts(source.first);
                const std::string& file = components.back();
                const bool flat_record
                    = components.size() == 3 && ends_with(file, ".json") && !hidden(file);
                const bool record
                    = components.front() == "accounts" && (flat_record || file == "account.json");
                if (record) {
                    keys.push_back(source.first);
                }
            }

            for (const std::string& key : keys) {
                const Input input = *take_source(key);
                const Result<AccountRecord> parsed = decode_account(input.bytes);
                if (!parsed) {
                    return refuse(input.position, Refusal::Reason::INVALID_ACCOUNT);
                }

                const AccountRecord& account = *parsed.value();
                const Result<std::string> encoded = encode_account(account);
                const std::string folder = game_account_folder(account.normalized_email);
                const std::string& name = account.account_name;
                const std::string flat = filed_path("accounts", name, ".json");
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

            for (const std::pair<AccountRecord, std::size_t>& owner : owners) {
                const std::string folder = game_account_folder(owner.first.normalized_email);
                if (!owned_characters(owner.first, owner.second)) {
                    return false;
                }

                if (!vaults(folder)) {
                    return false;
                }
            }
            return true;
        }

        // Convert or copy everyone on one account's list.
        bool owned_characters(const AccountRecord& account, std::size_t position)
        {
            const std::string folder = game_account_folder(account.normalized_email);
            for (const AccountRecord::Link& link : account.character_links) {
                Candidate character;
                character.name = normalize(link.character_name);
                character.position = position;
                character.owned = true;
                if (link.character_path != character.name + CHARACTER_SUFFIX
                    || link.exploits_path != character.name + EXPLOITS_SUFFIX
                    || !owned_asset_path(link.object_path, character.name + INVENTORY_SUFFIX)) {
                    return refuse(position, Refusal::Reason::INVALID_ACCOUNT);
                }

                if (!owned.insert(character.name).second) {
                    return refuse(position, Refusal::Reason::SHARED_CHARACTER);
                }

                PlayerSource source = PlayerSource::LEGACY;
                if (sources.count(folder + link.character_path)) {
                    source = PlayerSource::JSON;
                }
                const std::optional<LegacyPlayer> legacy = legacy_player(character, source);
                player(character, folder + link.character_path, legacy);
                inventory(character, folder + link.object_path, source);
                exploits(character, folder + link.exploits_path, source);
                // An early conversion's backup can hold the whole legacy file, with its
                // recoverable password, so it is never published.
                const std::optional<Input> backup = take_source(folder + character.name + MIGRATION_SUFFIX);
                plan.counts.leftovers += backup.has_value();
                characters.push_back(std::move(character));
            }
            return true;
        }

        // Check and copy one account's vaults.
        bool vaults(std::string_view folder)
        {
            constexpr std::array<std::string_view, 3> VAULT_FILES {
                "vault_light.json", "vault_dark.json", "vault_third.json"
            };
            for (const std::string_view file : VAULT_FILES) {
                std::string key(folder);
                key.append(file);
                const std::optional<Input> input = take_source(key);
                if (!input) {
                    continue;
                }

                const Result<BankVaultRecord> parsed = decode_vault(input->bytes);
                if (!parsed) {
                    return refuse(input->position, Refusal::Reason::INVALID_VAULT);
                }
                const Result<std::string> encoded = encode_vault(*parsed.value());
                if (!encoded || *encoded.value() != input->bytes) {
                    return refuse(input->position, Refusal::Reason::INVALID_VAULT);
                }
                plan.outputs.emplace(std::move(key), input->bytes);
                ++plan.counts.vaults;
            }
            return true;
        }

        // Deal with what the accounts left in their folders. Returns false for a folder without
        // an account record, whose lost list could make its characters look unowned.
        bool stray_account_files()
        {
            std::vector<std::string> keys;
            for (const std::pair<const std::string, Input>& source : sources) {
                const std::vector<std::string> components = parts(source.first);
                if (components.front() == "accounts") {
                    keys.push_back(source.first);
                }
            }

            for (const std::string& key : keys) {
                const Input input = *take_source(key);
                const std::vector<std::string> components = parts(key);
                const std::string& file = components.back();
                if (hidden(file)) {
                    ++plan.counts.unrelated;
                    continue;
                }

                if (components.size() > 3) {
                    const std::string folder
                        = components[0] + "/" + components[1] + "/" + components[2] + "/";
                    if (!account_folders.count(folder)) {
                        return refuse(input.position, Refusal::Reason::MISSING_ACCOUNT);
                    }
                }

                plan.held.push_back({ input.position, HoldReason::UNEXPECTED_FILE });
                const std::size_t name_end = file.find('.');
                const std::string_view stem = std::string_view(file).substr(0, name_end);
                std::string name = normalize(stem);
                strays.emplace(std::move(name), input.position);
            }

            for (Candidate& character : characters) {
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
            std::string_view folder, std::string_view name, std::string_view extension)
        {
            if (player_folder(name) == OTHER_FOLDER) {
                return std::nullopt;
            }
            const std::string key = filed_path(folder, name, extension);
            return take_source(key);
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
            const std::string flat = filed_path("players", in_out_character.name, "");
            std::vector<std::string> keys;
            const std::string prefix = flat + ".";
            if (player_folder(in_out_character.name) != OTHER_FOLDER) {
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
            for (const std::string& key : keys) {
                const Input input = *take_source(key);
                const std::size_t file_start = key.rfind('/') + 1;
                const std::string file = key.substr(file_start);
                const std::optional<LegacyPlayerFileName> name = legacy_name(file);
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

            const std::optional<Input> unversioned = take_legacy("players", in_out_character.name, "");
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
        void player(Candidate& in_out_character, std::string_view destination,
            const std::optional<LegacyPlayer>& legacy)
        {
            const std::optional<Input> current = take_source(destination);
            if (!current && !legacy) {
                hold(in_out_character, in_out_character.position, HoldReason::MISSING_PLAYER);
                return;
            }

            Input input;
            std::uint64_t indexed_id = 0;
            Result<CharacterRecord> (*parse)(std::string_view) = LegacyMigrationAdapter::player;
            if (current) {
                input = *current;
                parse = decode_character;
            } else {
                input = legacy->input;
                indexed_id = legacy->indexed_id;
            }

            in_out_character.position = input.position;
            const Result<CharacterRecord> parsed = parse(input.bytes);
            if (!parsed) {
                hold(in_out_character, input.position, HoldReason::INVALID_PLAYER);
                return;
            }

            const CharacterRecord& record = *parsed.value();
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

            const Result<std::string> encoded = encode_character(record);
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
            Candidate& in_out_character, std::string_view destination, PlayerSource source)
        {
            constexpr std::int32_t CRASH_SAVE = 1; // RENT_CRASH in structs.h.
            const std::optional<Input> legacy = take_legacy("plrobjs", in_out_character.name, LEGACY_INVENTORY_SUFFIX);
            if (const std::optional<Input> current = take_source(destination)) {
                plan.counts.leftovers += legacy.has_value();
                const Result<InventoryBundleRecord> parsed = decode_inventory(current->bytes);
                copy(in_out_character, destination, *current, parsed, encode_inventory,
                    HoldReason::INVALID_INVENTORY);
                return;
            }

            InventoryBundleRecord record;
            Input input { { }, in_out_character.position };
            if (legacy) {
                input = *legacy;
                const Result<InventoryBundleRecord> parsed = LegacyMigrationAdapter::inventory(input.bytes);
                if (parsed) {
                    record = *parsed.value();
                } else {
                    const Result<RescuedInventory> rescued = LegacyMigrationAdapter::rescue_inventory(input.bytes);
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

            const Result<std::string> encoded = encode_inventory(record);
            if (!encoded) {
                hold(in_out_character, input.position, HoldReason::INVALID_INVENTORY);
                return;
            }
            publish(in_out_character, destination, input, *encoded.value());
        }

        // Publish the exploit history from its JSON, or else from the legacy file. A character
        // from a legacy player file that has neither gets an empty history.
        void exploits(
            Candidate& in_out_character, std::string_view destination, PlayerSource source)
        {
            const std::optional<Input> legacy = take_legacy("exploits", in_out_character.name, LEGACY_EXPLOITS_SUFFIX);
            if (const std::optional<Input> current = take_source(destination)) {
                plan.counts.leftovers += legacy.has_value();
                const Result<ExploitHistory> parsed = decode_exploits(current->bytes);
                copy(in_out_character, destination, *current, parsed, encode_exploits,
                    HoldReason::INVALID_EXPLOITS);
                return;
            }

            ExploitHistory history;
            Input input { { }, in_out_character.position };
            if (legacy) {
                input = *legacy;
                const Result<ExploitHistory> parsed = LegacyMigrationAdapter::exploits(input.bytes);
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

            const Result<std::string> encoded = encode_exploits(history);
            if (!encoded) {
                hold(in_out_character, input.position, HoldReason::INVALID_EXPLOITS);
                return;
            }
            publish(in_out_character, destination, input, *encoded.value());
        }

        // Publish a JSON file unchanged once its record encodes back to the same bytes.
        template <class Record>
        static void copy(Candidate& in_out_character, std::string_view destination,
            const Input& input, const Result<Record>& parsed,
            Result<std::string> (*encode)(const Record&), HoldReason reason)
        {
            if (!parsed) {
                hold(in_out_character, input.position, reason);
                return;
            }
            const Result<std::string> encoded = encode(*parsed.value());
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
            for (const std::pair<const std::string, Input>& source : sources) {
                const std::vector<std::string> components = parts(source.first);
                const bool in_players
                    = components.front() == "players" && holds_characters(components);
                if (!in_players || hidden(components[2])) {
                    continue;
                }

                const std::optional<LegacyPlayerFileName> name = legacy_name(components[2]);
                if (name && player_folder(name->name) == components[1]) {
                    names.insert(name->name);
                } else {
                    unexpected.push_back(source.first);
                }
            }

            for (const std::string& key : unexpected) {
                const Input input = *take_source(key);
                plan.held.push_back({ input.position, HoldReason::UNEXPECTED_FILE });
            }

            for (const std::string& name : names) {
                Candidate character;
                character.name = name;
                const std::optional<LegacyPlayer> legacy = legacy_player(character, PlayerSource::LEGACY);
                const std::string player_path = unclaimed_file(name, CHARACTER_SUFFIX);
                const std::string inventory_path = unclaimed_file(name, INVENTORY_SUFFIX);
                const std::string exploits_path = unclaimed_file(name, EXPLOITS_SUFFIX);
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
            if (const std::optional<std::string> password = recover_legacy_password(player_file.bytes)) {
                std::optional<std::string> verifier = hash_password(*password);
                if (!verifier) {
                    return refuse(player_file.position, Refusal::Reason::HASH_FAILED);
                }
                record.method = ClaimRecord::Method::LEGACY_PASSWORD;
                record.password_hash = std::move(*verifier);
                in_out_character.staff_only = false;
            }

            const Result<std::string> encoded = encode_claim(record);
            if (!encoded) {
                return refuse(player_file.position, Refusal::Reason::HASH_FAILED);
            }
            const std::string destination = unclaimed_file(in_out_character.name, CLAIM);
            publish(in_out_character, destination, player_file, *encoded.value());
            return true;
        }

        // Account for every file no character used.
        void count_remaining()
        {
            for (const std::pair<const std::string, Input>& source : sources) {
                const std::vector<std::string> components = parts(source.first);
                const std::string& top = components.front();
                const std::string& file = components.back();
                if (top == "legacy_archive"
                    || (components.size() == 3 && components[1] == OTHER_FOLDER)) {
                    ++plan.counts.archived;
                } else if (holds_characters(components)
                    && ((top == "plrobjs" && ends_with(file, LEGACY_INVENTORY_SUFFIX))
                        || (top == "exploits" && ends_with(file, LEGACY_EXPLOITS_SUFFIX)))) {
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
            for (const Candidate& character : characters) {
                for (const std::uint64_t id : character.all_ids) {
                    Uses& entry = uses[id];
                    entry.owned += character.owned;
                    ++entry.all;
                }
            }
            uses.erase(0); // A flat file name carries no ID.

            for (Candidate& character : characters) {
                for (const std::uint64_t id : character.all_ids) {
                    const auto entry = uses.find(id);
                    if (entry == uses.end()) {
                        continue;
                    }

                    std::size_t rivals = entry->second.all;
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
            for (Candidate& character : characters) {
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
    const std::vector<std::string> components = parts(key);
    const std::string& top = components.front();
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
