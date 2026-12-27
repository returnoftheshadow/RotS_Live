#include "rots/storage_fs/player_import_plan.h"
#include "rots/legacy_player_codec/legacy_password.h"
#include "rots/legacy_player_codec/legacy_player_id.h"
#include "rots/persistence_codec/player_codec.h"
#include "rots/storage_fs/game_player_paths.h"
#include "rots/storage_keys/identity.h"
#include "rots/storage_keys/player_file_name.h"
#include "rots/storage_keys/player_paths.h"
#include "rots/text_formatting/ascii.h"
#include "storage_paths.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <set>
#include <utility>

namespace rots::storage_fs {
using namespace legacy_player_codec;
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

    // Returns the IDs a legacy player file carries in its name and in its text, without zeros.
    std::set<std::uint64_t> legacy_ids(std::uint64_t indexed_id, std::string_view text)
    {
        std::set<std::uint64_t> ids { indexed_id };
        const LegacyPlayerId saved = find_legacy_player_id(text);
        if (saved.id > 0) {
            ids.insert(static_cast<std::uint64_t>(saved.id));
        }
        ids.erase(0);
        return ids;
    }

    // One older legacy player file of a character.
    struct SupersededFile {
        std::size_t position = 0; // One-based snapshot position.
        std::set<std::uint64_t> ids; // Player IDs it carries. Empty when it holds none.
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
        std::vector<SupersededFile> superseded; // Older legacy player files, which are not converted.
        std::map<std::filesystem::path, std::string> outputs; // Published only if nothing holds it.
        std::optional<HeldEntry> held; // First problem.
        std::optional<HoldReason> lost_file; // First file gone beside an account's own copy.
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

    // True for a folder that holds nothing. See SnapshotFile::key.
    bool empty_folder(std::string_view key) { return !key.empty() && key.back() == '/'; }

    // True for a hidden file, which the server skips everywhere.
    bool hidden(std::string_view file) { return !file.empty() && file.front() == '.'; }

    // True for a file or empty folder in a hidden accounts/<letters>/ or accounts/<letters>/<folder>/,
    // which the server skips when it looks for accounts.
    bool in_hidden_account_folder(const std::vector<std::string>& components)
    {
        return components.front() == "accounts"
            && ((components.size() > 2 && hidden(components[1]))
                || (components.size() > 3 && hidden(components[2])));
    }

    // Returns the accounts/<letters>/<folder>/ that a file or empty folder is in or is, given its
    // components, or an empty string for one outside every account folder.
    std::string account_folder_of(const std::vector<std::string>& components)
    {
        if (components.size() <= 3 || components.front() != "accounts"
            || in_hidden_account_folder(components)) {
            return "";
        }
        return components[0] + "/" + components[1] + "/" + components[2] + "/";
    }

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
                Sources& destination = empty_folder(file.key) ? empty_folders : sources;
                if (!destination.emplace(file.key, Input { file.bytes, index + 1 }).second) {
                    return refuse(index + 1, Refusal::Reason::DUPLICATE_KEY);
                }
            }

            refuse_player_files();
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

        // Hold every file in the player folders that the server would not index as the character it
        // names. The names are kept, because such a file could be that character's latest save.
        void refuse_player_files()
        {
            std::vector<std::string> keys;
            for (const std::pair<const std::string, Input>& source : sources) {
                const std::vector<std::string> components = parts(source.first);
                const bool in_players
                    = components.front() == "players" && holds_characters(components);
                if (!in_players || hidden(components[2])) {
                    continue;
                }

                const std::optional<LegacyPlayerFileName> name = legacy_name(components[2]);
                if (!name || player_folder(name->name) != components[1]) {
                    keys.push_back(source.first);
                }
            }

            for (const std::string& key : keys) {
                const Input input = *take_source(key);
                plan.held.push_back({ input.position, HoldReason::UNEXPECTED_FILE, "" });
                const std::string file = parts(key).back();
                std::string name = normalize(std::string_view(file).substr(0, file.find('.')));
                refused_players.emplace(std::move(name), input.position);
            }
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
                    = components.front() == "accounts" && !in_hidden_account_folder(components)
                    && (flat_record || file == "account.json");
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

        // Find the folders for the inventories of an account's characters whose names differ only in
        // case. Some systems cannot keep such folders apart.
        void find_ambiguous_folders(const AccountRecord& account)
        {
            const std::string account_folder = game_account_folder(account.normalized_email);
            std::map<std::string, std::string> first_spellings; // By the name in lower case.
            for (const AccountRecord::Link& link : account.character_links) {
                const std::string& inventory = link.object_path;
                for (std::size_t slash = inventory.find('/'); slash != inventory.npos;
                    slash = inventory.find('/', slash + 1)) {
                    const std::string folder = account_folder + inventory.substr(0, slash);
                    std::string lower_case = folder;
                    ascii::to_lower_in_place(lower_case);
                    const auto first = first_spellings.emplace(std::move(lower_case), folder).first;
                    if (first->second != folder) {
                        ambiguous_folders.insert(first->second);
                        ambiguous_folders.insert(folder);
                    }
                }
            }
        }

        // Convert or copy everyone on one account's list.
        bool owned_characters(const AccountRecord& account, std::size_t position)
        {
            find_ambiguous_folders(account);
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
                superseded_players(character);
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
            // An empty folder may have lost its files to an incomplete copy, or be left from an
            // account whose creation was cut short. A copy cannot tell, unlike PlayerFiles::scan_accounts()
            // over the store's own folders, so only the operator can.
            for (const std::pair<const std::string, Input>& empty : empty_folders) {
                const std::string folder = account_folder_of(parts(empty.first));
                if (!folder.empty() && !account_folders.count(folder)) {
                    return refuse(empty.second.position, Refusal::Reason::MISSING_ACCOUNT);
                }
            }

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
                const std::string folder = account_folder_of(components);
                if (!folder.empty() && !account_folders.count(folder)) {
                    return refuse(input.position, Refusal::Reason::MISSING_ACCOUNT);
                }

                if (hidden(file) || in_hidden_account_folder(components)) {
                    ++plan.counts.unrelated;
                    continue;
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

                // A stray file says where the lost one may be, so it is the better reason.
                if (character.lost_file) {
                    hold(character, character.position, *character.lost_file);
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
        // file, or a flat one without it. The others are superseded, and so are all of them when
        // source is JSON. Holds a character to convert that has several versions or whose name a
        // refused file has.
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

            std::optional<LegacyPlayer> chosen;
            for (const std::string& key : keys) {
                const Input input = *take_source(key);
                const std::size_t file_start = key.rfind('/') + 1;
                // refuse_player_files() left only names that can be read.
                const LegacyPlayerFileName name = *legacy_name(key.substr(file_start));
                if (superseded) {
                    in_out_character.superseded.push_back(
                        { input.position, legacy_ids(name.indexed_id, input.bytes) });
                    continue;
                }

                in_out_character.all_ids.insert(name.indexed_id);
                if (chosen) {
                    hold(in_out_character, input.position, HoldReason::AMBIGUOUS_VERSION);
                } else {
                    chosen = LegacyPlayer { input, name.indexed_id };
                }
            }

            const std::optional<Input> flat_file = take_legacy("players", in_out_character.name, "");
            if (flat_file && !superseded && !chosen) {
                chosen = LegacyPlayer { *flat_file, 0 };
            } else if (flat_file) {
                in_out_character.superseded.push_back(
                    { flat_file->position, legacy_ids(0, flat_file->bytes) });
            }

            const auto refused = refused_players.find(in_out_character.name);
            if (chosen && refused != refused_players.end()) {
                hold(in_out_character, refused->second, HoldReason::AMBIGUOUS_VERSION);
            }
            return chosen;
        }

        // Count the character's older player files as leftovers. One with another ID belongs to
        // another player of that name, so it holds the character instead. Call after player().
        void superseded_players(Candidate& in_out_character)
        {
            const std::uint64_t player_id = in_out_character.id;
            for (const SupersededFile& file : in_out_character.superseded) {
                const bool same_player
                    = file.ids.empty() || (file.ids.size() == 1 && file.ids.count(player_id));
                if (player_id == 0 || same_player) {
                    ++plan.counts.leftovers;
                } else {
                    hold(in_out_character, file.position, HoldReason::ID_CONFLICT);
                }
            }
        }

        // Add one converted or copied file to the character. Holds it when the name cannot be
        // published everywhere.
        void publish(Candidate& in_out_character, const std::filesystem::path& destination,
            const Input& source, std::string bytes)
        {
            bool portable = detail::valid_key(destination);
            for (std::filesystem::path folder = destination.parent_path(); portable && !folder.empty();
                folder = folder.parent_path()) {
                portable = ambiguous_folders.count(folder) == 0;
            }

            if (!portable) {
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
        // empty crash save the game's own conversion writes. One from its account's own copy lost
        // the file, which the game always writes.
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
                if (source == PlayerSource::JSON) {
                    in_out_character.lost_file = HoldReason::MISSING_INVENTORY;
                    return;
                }
                in_out_character.without_inventory = true;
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
        // from a legacy player file that has neither gets an empty history. One from its account's
        // own copy lost the file.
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
                if (source == PlayerSource::JSON) {
                    in_out_character.lost_file = in_out_character.lost_file.value_or(HoldReason::MISSING_EXPLOITS);
                    return;
                }
                in_out_character.without_history = true;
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
        void copy(Candidate& in_out_character, std::string_view destination,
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
            for (const std::pair<const std::string, Input>& source : sources) {
                const std::vector<std::string> components = parts(source.first);
                const bool in_players
                    = components.front() == "players" && holds_characters(components);
                if (!in_players || hidden(components[2])) {
                    continue;
                }

                // refuse_player_files() left only names that can be read.
                names.insert(legacy_name(components[2])->name);
            }

            for (const std::string& name : names) {
                Candidate character;
                character.name = name;
                const std::optional<LegacyPlayer> legacy = legacy_player(character, PlayerSource::LEGACY);
                const std::string player_path = unclaimed_file(name, CHARACTER_SUFFIX);
                const std::string inventory_path = unclaimed_file(name, INVENTORY_SUFFIX);
                const std::string exploits_path = unclaimed_file(name, EXPLOITS_SUFFIX);
                player(character, player_path, legacy);
                superseded_players(character);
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
        Sources empty_folders; // Folders that hold nothing.
        std::vector<Candidate> characters; // Every character found, held or not.
        std::set<std::string> owned; // Names on any account's list.
        std::set<std::string> account_folders; // Folders of the accounts read.
        // Inventory folders of one account that differ only in case.
        std::set<std::filesystem::path> ambiguous_folders;
        std::map<std::string, std::size_t> strays; // Unused account files by character name.
        // First refused file in the player folders by the character name it starts with.
        std::map<std::string, std::size_t> refused_players;
        PlayerImportPlan plan; // The result so far.
        Refusal problem; // Why run() returned false.
    };
} // namespace

bool import_reads(std::string_view key)
{
    if (empty_folder(key)) {
        return false;
    }

    const std::vector<std::string> components = parts(key);
    if (hidden(components.back()) || in_hidden_account_folder(components)) {
        return false;
    }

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
