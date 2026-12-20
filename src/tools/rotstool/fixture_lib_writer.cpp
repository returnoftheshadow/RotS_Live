#include "fixture_lib_writer.h"

#ifdef ROTS_READBACK_PROBE
#include "account_management.h"
#endif
#include "fixture_character_maker.h"
#include "rots/account_domain/identity_rules.h"
#include "rots/dice/stdlib_random_source.h"
#include "rots/persistence_codec/player_codec.h"
#include "rots/text_formatting/ascii.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <crypt.h>
#endif

namespace {

namespace fs = std::filesystem;
using namespace rotstool::publication;
namespace domain = rots::account_domain;
namespace codec = rots::persistence_codec;
namespace dto = rots::persistence_dto;

// Legacy players/ buckets. Counting ZZZ also reserves archived names and raises the next ID.
constexpr std::array<std::string_view, 6> LEGACY_PLAYER_BUCKETS = {"A-E", "F-J", "K-O",
                                                                   "P-T", "U-Z", "ZZZ"};

// Fields in a legacy player file name: name.level.race.idnum.logtime.flags.
constexpr std::size_t LEGACY_PLAYER_FILE_FIELD_COUNT = 6;
constexpr std::size_t LEGACY_PLAYER_FILE_IDNUM_FIELD = 3;

// Largest ID the server boot index can hold (signed 32-bit int).
constexpr std::int64_t LARGEST_IDNUM = std::numeric_limits<std::int32_t>::max();

// Recorded verifier identity on generated fixture accounts.
constexpr const char *EMAIL_VERIFIER = "rotstool";

// Prefix for cleanup warnings emitted when staging removal fails after verified publication.
constexpr std::string_view WARNING_PREFIX = "rotstool fixtures write: ";

// Default crash-save inventory JSON (version 2, zero rent, no items, 22 unread boards).
// Matches the exact bytes expected by both the current server and persistence_codec.
constexpr std::string_view EMPTY_INVENTORY = R"({
  "version": 2,
  "rent": {
    "time": 0,
    "rentcode": 1,
    "net_cost_per_hour": 0,
    "gold": 0,
    "nitems": 0,
    "spare0": 0,
    "spare1": 0,
    "spare2": 0,
    "spare3": 0,
    "spare4": 0,
    "spare5": 0,
    "spare6": 0,
    "spare7": 0
  },
  "objects": [
  ],
  "board_points": [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0],
  "aliases": [
  ],
  "followers": [
  ]
}
)";

// Default empty exploit history JSON (version 1, zero records).
constexpr std::string_view EMPTY_HISTORY = R"({
  "version": 1,
  "records": [
  ]
}
)";

// SHA-512 crypt() implementation of PasswordHasher using std::random_device for salt entropy.
class CryptPasswordHasher final : public domain::PasswordHasher {
  public:
    std::optional<domain::HashedSecret> hash(std::string_view secret) override {
        if (secret.find('\0') != std::string_view::npos) {
            return std::nullopt;
        }
        static constexpr char salt_alphabet[] =
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789./";
        constexpr std::size_t alphabet_size = sizeof(salt_alphabet) - 1;
        constexpr std::size_t salt_length = 16;

        std::string salt;
        salt.reserve(salt_length);
        std::random_device random_source;
        for (std::size_t index = 0; index < salt_length; ++index) {
            salt.push_back(salt_alphabet[random_source() % alphabet_size]);
        }

#ifdef _WIN32
        (void)secret;
        return std::nullopt;
#else
        const std::string salt_spec = "$6$" + salt + "$";
        const std::string secret_text(secret);
        char *hashed = ::crypt(secret_text.c_str(), salt_spec.c_str());
        if (hashed == nullptr) {
            return std::nullopt;
        }
        std::string verifier(hashed);
        if (verifier.rfind("$6$", 0) != 0) {
            return std::nullopt;
        }
        return domain::HashedSecret{std::move(verifier), std::move(salt)};
#endif
    }

    bool matches(std::string_view secret, std::string_view stored_hash) override {
#ifdef _WIN32
        (void)secret;
        (void)stored_hash;
        return false;
#else
        if (stored_hash.empty() || secret.find('\0') != std::string_view::npos ||
            stored_hash.find('\0') != std::string_view::npos) {
            return false;
        }
        const std::string secret_text(secret);
        const std::string hash_text(stored_hash);
        char *hashed = ::crypt(secret_text.c_str(), hash_text.c_str());
        if (hashed == nullptr) {
            return false;
        }
        return hash_text == hashed;
#endif
    }
};

// Returns the bucket directory name matching the server's account/player layout.
std::string bucket_for_name(std::string_view name) {
    const std::string normalized = domain::normalize_identity(name);
    if (normalized.empty()) {
        return "ZZZ";
    }
    const char first = normalized.front();
    if (first >= 'a' && first <= 'e') {
        return "A-E";
    }
    if (first >= 'f' && first <= 'j') {
        return "F-J";
    }
    if (first >= 'k' && first <= 'o') {
        return "K-O";
    }
    if (first >= 'p' && first <= 't') {
        return "P-T";
    }
    if (first >= 'u' && first <= 'z') {
        return "U-Z";
    }
    return "ZZZ";
}

// Capitalizes the first character of name to match the server's stored display form.
std::string capitalize_character_name(std::string_view name) {
    std::string display(name);
    if (!display.empty()) {
        display[0] = ascii::to_upper(display[0]);
    }
    return display;
}

// Returns the name boot indexes a legacy player entry under, or empty for "." and "CVS*".
std::string_view legacy_player_entry_name(std::string_view entry_name) {
    if (entry_name.empty() || entry_name.front() == '.' || entry_name.compare(0, 3, "CVS") == 0) {
        return {};
    }
    return entry_name.substr(0, entry_name.find('.'));
}

// Splits a legacy player file name into exactly LEGACY_PLAYER_FILE_FIELD_COUNT dot fields.
bool split_legacy_player_file_name(
    std::string_view file_name,
    std::array<std::string_view, LEGACY_PLAYER_FILE_FIELD_COUNT> &out_fields) {
    std::string_view remaining = file_name;
    for (std::size_t index = 0; index < LEGACY_PLAYER_FILE_FIELD_COUNT; ++index) {
        const std::size_t separator = remaining.find('.');
        const bool is_last = (index + 1 == LEGACY_PLAYER_FILE_FIELD_COUNT);
        if (is_last != (separator == std::string_view::npos)) {
            return false;
        }
        out_fields[index] = remaining.substr(0, separator);
        if (!is_last) {
            remaining.remove_prefix(separator + 1);
        }
    }
    return true;
}

// Raises out_highest_idnum to the idnum in a six-field legacy player file name.
// Overflowing positive idnums saturate to INT64_MAX so range reservation refuses them.
void raise_to_legacy_idnum(std::string_view file_name, std::int64_t &out_highest_idnum) {
    std::array<std::string_view, LEGACY_PLAYER_FILE_FIELD_COUNT> fields;
    if (!split_legacy_player_file_name(file_name, fields)) {
        return;
    }
    const std::string_view field = fields[LEGACY_PLAYER_FILE_IDNUM_FIELD];
    if (field.empty()) {
        return;
    }
    const char *const end = field.data() + field.size();
    std::int64_t idnum = 0;
    const std::from_chars_result parsed = std::from_chars(field.data(), end, idnum);
    if (parsed.ec == std::errc::result_out_of_range && field.front() != '-') {
        out_highest_idnum = std::numeric_limits<std::int64_t>::max();
        return;
    }
    if (parsed.ec == std::errc() && parsed.ptr == end) {
        out_highest_idnum = std::max(out_highest_idnum, idnum);
    }
}

// Returns true when file_name ends with ".json" and is not a temp/hidden file.
bool is_legacy_flat_account_file(std::string_view file_name) {
    if (file_name.empty() || file_name.front() == '.') {
        return false;
    }
    constexpr std::string_view suffix = ".json";
    return file_name.size() > suffix.size() &&
           file_name.compare(file_name.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// Builds a redacted FixtureFailure for an account inventory error.
FixtureFailure inventory_failure(std::string item, std::string reason) {
    return {"inventory", std::move(item), std::move(reason), {}};
}

// Reads and decodes one account record and every character file it lists.
// Always resolves characters at <accounts_dir>/<bucket(email)>/<email>/<lower_name>.character.json,
// matching the server's account_record_directory / resolved_character_path rules.
// Optionally populates out_legacy_detail for the temporary 5-arg bridge.
bool scan_one_account_record(const fs::path &record_path, const fs::path &accounts_dir,
                             const PublicationOps &ops, std::size_t account_ordinal,
                             FixtureLibInventory &in_out_inventory, FixtureFailure &out_failure,
                             std::string *out_legacy_detail) {
    std::error_code error;
    const fs::file_status record_status = ops.symlink_status(record_path, error);
    if (error || record_status.type() == fs::file_type::symlink ||
        record_status.type() != fs::file_type::regular) {
        out_failure = inventory_failure("account #" + std::to_string(account_ordinal),
                                        "An account record could not be read safely.");
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = "The account record '" + record_path.string() +
                                 "' cannot be read: not a regular file.";
        }
        return false;
    }

    std::string account_bytes;
    if (!ops.read_regular_file(record_path, account_bytes, error)) {
        out_failure = inventory_failure("account #" + std::to_string(account_ordinal),
                                        "An account record could not be read.");
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = "The account record '" + record_path.string() +
                                 "' cannot be read: " + error.message();
        }
        return false;
    }

    const auto decoded_account = codec::decode_account(account_bytes);
    if (!decoded_account) {
        out_failure = inventory_failure("account #" + std::to_string(account_ordinal),
                                        "An account record is malformed or invalid.");
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = "The account record '" + record_path.string() +
                                 "' cannot be read: invalid account record.";
        }
        return false;
    }

    const dto::AccountRecord &account = *decoded_account.value();
    in_out_inventory.account_names_lower.insert(domain::normalize_identity(account.account_name));
    const std::string email = domain::normalize_identity(account.normalized_email);
    if (email.empty() && account.characters.empty()) {
        return true;
    }
    if (email.empty() || !is_safe_single_name(email)) {
        out_failure = inventory_failure("account #" + std::to_string(account_ordinal),
                                        "An account record has an invalid email.");
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail =
                "The account record '" + record_path.string() + "' cannot be read: invalid email.";
        }
        return false;
    }
    in_out_inventory.emails_lower.insert(email);
    const fs::path resolved_account_dir = accounts_dir / bucket_for_name(email) / email;

    for (std::size_t char_index = 0; char_index < account.characters.size(); ++char_index) {
        const std::string &raw_name = account.characters[char_index];
        const std::string lower_name = domain::normalize_identity(raw_name);
        in_out_inventory.character_names_lower.insert(lower_name);

        const std::string character_file_name = lower_name + ".character.json";
        if (!is_safe_single_name(character_file_name)) {
            out_failure = inventory_failure("account #" + std::to_string(account_ordinal) +
                                                " character #" + std::to_string(char_index + 1),
                                            "A linked character path is invalid.");
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "The character " + raw_name + " of the account record '" +
                                     record_path.string() +
                                     "' cannot be read: invalid character path.";
            }
            return false;
        }

        const fs::path char_path = resolved_account_dir / character_file_name;
        std::string char_bytes;
        if (!ops.read_regular_file(char_path, char_bytes, error)) {
            out_failure = inventory_failure("account #" + std::to_string(account_ordinal) +
                                                " character #" + std::to_string(char_index + 1),
                                            "A linked character file could not be read.");
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "The character " + raw_name + " of the account record '" +
                                     record_path.string() + "' cannot be read: " + error.message();
            }
            return false;
        }

        const auto decoded_char = codec::decode_character(char_bytes);
        if (!decoded_char) {
            out_failure = inventory_failure("account #" + std::to_string(account_ordinal) +
                                                " character #" + std::to_string(char_index + 1),
                                            "A linked character file is malformed or invalid.");
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "The character " + raw_name + " of the account record '" +
                                     record_path.string() +
                                     "' cannot be read: invalid character record.";
            }
            return false;
        }

        const std::uint64_t raw_id = decoded_char.value()->persistent_id.value();
        constexpr std::uint64_t max_signed =
            static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
        const std::int64_t saturated_id = raw_id > max_signed
                                              ? std::numeric_limits<std::int64_t>::max()
                                              : static_cast<std::int64_t>(raw_id);
        in_out_inventory.highest_idnum = std::max(in_out_inventory.highest_idnum, saturated_id);
    }
    return true;
}

// Scans all account records under <root>/accounts without using legacy account globals or opendir.
bool scan_account_records(const fs::path &root, const PublicationOps &ops,
                          FixtureLibInventory &in_out_inventory, FixtureFailure &out_failure,
                          std::string *out_legacy_detail) {
    const fs::path accounts_dir = root / "accounts";
    std::error_code error;
    const fs::file_status accounts_status = ops.symlink_status(accounts_dir, error);
    if (error == std::errc::no_such_file_or_directory ||
        (!error && accounts_status.type() == fs::file_type::not_found)) {
        return true;
    }
    if (error) {
        out_failure = inventory_failure("accounts", "Could not inspect accounts directory.");
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail =
                "Could not check for '" + accounts_dir.string() + "': " + error.message();
        }
        return false;
    }
    if (accounts_status.type() == fs::file_type::symlink ||
        accounts_status.type() != fs::file_type::directory) {
        out_failure = inventory_failure("accounts", "Accounts path is not a real directory.");
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = "Could not read the lib's accounts: not a directory.";
        }
        return false;
    }

    std::vector<fs::directory_entry> bucket_entries;
    if (!ops.list_directory(accounts_dir, bucket_entries, error)) {
        out_failure = inventory_failure("accounts", "Could not list accounts directory.");
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = "Could not read the lib's accounts: " + error.message();
        }
        return false;
    }

    std::size_t account_ordinal = 0;
    for (const fs::directory_entry &bucket_entry : bucket_entries) {
        const std::string bucket_name = bucket_entry.path().filename().string();
        if (bucket_name.empty() || bucket_name.front() == '.') {
            continue;
        }
        const fs::file_status bucket_status = ops.symlink_status(bucket_entry.path(), error);
        if (error) {
            out_failure = inventory_failure("accounts", "Could not inspect an account bucket.");
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "The account record '" + bucket_entry.path().string() +
                                     "' cannot be read: " + error.message();
            }
            return false;
        }
        if (bucket_status.type() == fs::file_type::symlink) {
            out_failure =
                inventory_failure("accounts", "Symbolic link encountered in accounts directory.");
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "The account record '" + bucket_entry.path().string() +
                                     "' cannot be read: symbolic link refused.";
            }
            return false;
        }
        if (bucket_status.type() != fs::file_type::directory) {
            continue;
        }

        std::vector<fs::directory_entry> entries;
        if (!ops.list_directory(bucket_entry.path(), entries, error)) {
            out_failure = inventory_failure("accounts", "Could not list an account bucket.");
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "The account record '" + bucket_entry.path().string() +
                                     "' cannot be read: " + error.message();
            }
            return false;
        }

        for (const fs::directory_entry &entry : entries) {
            const std::string leaf = entry.path().filename().string();
            if (leaf.empty() || leaf.front() == '.') {
                continue;
            }
            const fs::file_status status = ops.symlink_status(entry.path(), error);
            if (error) {
                out_failure =
                    inventory_failure("accounts", "Could not inspect an account directory entry.");
                if (out_legacy_detail != nullptr) {
                    *out_legacy_detail = "The account record '" + entry.path().string() +
                                         "' cannot be read: " + error.message();
                }
                return false;
            }
            if (status.type() == fs::file_type::symlink) {
                out_failure =
                    inventory_failure("accounts", "Symbolic link encountered in account bucket.");
                if (out_legacy_detail != nullptr) {
                    *out_legacy_detail = "The account record '" + entry.path().string() +
                                         "' cannot be read: symbolic link refused.";
                }
                return false;
            }

            if (status.type() == fs::file_type::directory) {
                const fs::path record_path = entry.path() / "account.json";
                const fs::file_status record_status = ops.symlink_status(record_path, error);
                if (error == std::errc::no_such_file_or_directory ||
                    (!error && record_status.type() == fs::file_type::not_found)) {
                    // Match server classify_bucket_entry: skip email directories lacking
                    // account.json.
                    continue;
                }
                ++account_ordinal;
                if (error) {
                    out_failure = inventory_failure("account #" + std::to_string(account_ordinal),
                                                    "An account record could not be read safely.");
                    if (out_legacy_detail != nullptr) {
                        *out_legacy_detail = "The account record '" + record_path.string() +
                                             "' cannot be read: " + error.message();
                    }
                    return false;
                }
                if (!scan_one_account_record(record_path, accounts_dir, ops, account_ordinal,
                                             in_out_inventory, out_failure, out_legacy_detail)) {
                    return false;
                }
            } else if (status.type() == fs::file_type::regular &&
                       is_legacy_flat_account_file(leaf)) {
                ++account_ordinal;
                if (!scan_one_account_record(entry.path(), accounts_dir, ops, account_ordinal,
                                             in_out_inventory, out_failure, out_legacy_detail)) {
                    return false;
                }
            }
        }
    }
    return true;
}

// Scans legacy players/ buckets for indexed names and six-field idnums.
bool scan_legacy_players(const fs::path &root, const PublicationOps &ops,
                         FixtureLibInventory &in_out_inventory, FixtureFailure &out_failure,
                         std::string *out_legacy_detail) {
    for (const std::string_view bucket : LEGACY_PLAYER_BUCKETS) {
        const fs::path bucket_dir = root / "players" / bucket;
        std::error_code error;
        const fs::file_status bucket_status = ops.symlink_status(bucket_dir, error);
        if (error == std::errc::no_such_file_or_directory ||
            (!error && bucket_status.type() == fs::file_type::not_found)) {
            continue;
        }
        if (error) {
            out_failure = inventory_failure("players", "Could not inspect legacy player bucket.");
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail =
                    "Could not list '" + bucket_dir.string() + "': " + error.message();
            }
            return false;
        }
        if (bucket_status.type() == fs::file_type::symlink ||
            bucket_status.type() != fs::file_type::directory) {
            out_failure =
                inventory_failure("players", "Legacy player bucket is not a real directory.");
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail =
                    "Could not list '" + bucket_dir.string() + "': not a directory.";
            }
            return false;
        }

        std::vector<fs::directory_entry> entries;
        if (!ops.list_directory(bucket_dir, entries, error)) {
            out_failure = inventory_failure("players", "Could not list legacy player bucket.");
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail =
                    "Could not list '" + bucket_dir.string() + "': " + error.message();
            }
            return false;
        }
        for (const fs::directory_entry &entry : entries) {
            const std::string file_name = entry.path().filename().string();
            const std::string_view indexed_name = legacy_player_entry_name(file_name);
            if (!indexed_name.empty()) {
                in_out_inventory.character_names_lower.insert(ascii::to_lower_copy(indexed_name));
                raise_to_legacy_idnum(file_name, in_out_inventory.highest_idnum);
            }
        }
    }
    return true;
}

// Internal scan returning both redacted FixtureFailure and optional legacy message.
rots::outcome::Outcome<FixtureLibInventory, FixtureFailure>
scan_fixture_lib_internal(const fs::path &root, const PublicationOps &ops,
                          std::string *out_legacy_detail) {
    using Result = rots::outcome::Outcome<FixtureLibInventory, FixtureFailure>;
    FixtureLibInventory inventory;
    FixtureFailure failure;
    if (!scan_account_records(root, ops, inventory, failure, out_legacy_detail) ||
        !scan_legacy_players(root, ops, inventory, failure, out_legacy_detail)) {
        return Result::failure(std::move(failure));
    }
    return Result::success(std::move(inventory));
}

// Picks the first free account name candidate for normalized_email.
std::optional<std::string> allocate_account_name(std::string_view normalized_email,
                                                 const std::set<std::string> &taken_lower) {
    for (int sequence = 0; sequence < domain::ACCOUNT_NAME_CANDIDATES; ++sequence) {
        const std::string candidate = domain::account_name_candidate(normalized_email, sequence);
        if (taken_lower.count(domain::normalize_identity(candidate)) == 0) {
            return candidate;
        }
    }
    return std::nullopt;
}

// Ensures parent directory exists (creating it owner-only if missing) and registers newly created
// directories on staging so rollback cleans them up if still empty.
bool ensure_directory(const fs::path &path, const PublicationOps &ops, bool &out_created,
                      FixtureFailure &out_failure) {
    out_created = false;
    std::error_code error;
    const fs::file_status status = ops.symlink_status(path, error);
    if (error && error != std::errc::no_such_file_or_directory) {
        out_failure = {"claim", "directory", "Could not inspect parent directory.", {}};
        return false;
    }
    if (!error && status.type() != fs::file_type::not_found) {
        if (status.type() == fs::file_type::symlink || status.type() != fs::file_type::directory) {
            out_failure = {"claim", "directory", "Parent path is not a real directory.", {}};
            return false;
        }
        const fs::perms mode = status.permissions();
        if (mode == fs::perms::unknown) {
            out_failure = {
                "claim", "directory", "Parent directory permissions could not be established.", {}};
            return false;
        }
        constexpr fs::perms write_bits = fs::perms::group_write | fs::perms::others_write;
        if ((mode & write_bits) != fs::perms::none &&
            (mode & fs::perms::sticky_bit) == fs::perms::none) {
            out_failure = {"claim",
                           "directory",
                           "Parent directory is writable by group or others without sticky bit.",
                           {}};
            return false;
        }
        return true;
    }

    error.clear();
    const bool created = ops.create_directory(path, error);
    if (!created) {
        out_failure = {"claim", "directory", "Could not create parent directory.", {}};
        return false;
    }
    if (error) {
        out_failure = {"claim", "directory", "Could not create parent directory.", {}};
        return false;
    }
    ops.set_permissions(path, fs::perms::owner_all, error);
    if (error) {
        std::error_code remove_error;
        (void)ops.remove(path, remove_error);
        out_failure = {
            "claim", "directory", "Could not restrict parent directory permissions.", {}};
        return false;
    }
    out_created = true;
    return true;
}

// Encoded files prepared in memory before staging or touching the destination.
struct MaterializedCharacter {
    std::string display_name;
    std::string stem;
    std::int64_t idnum = 0;
    std::int32_t level = 0;
    std::string character_json;
    std::string objects_json;
    std::string exploits_json;
    std::vector<std::pair<int, int>> skill_knowledge;
};

struct MaterializedAccount {
    std::string account_name;
    std::string normalized_email;
    std::string bucket;
    std::string account_json;
    std::vector<MaterializedCharacter> characters;
};

// Reads a published file using the optional override hook or ops.
bool read_published_file(const fs::path &path, const PublicationOps &ops,
                         const FixtureStorageOptions &options, std::string &out_bytes,
                         std::string &out_error) {
    if (options.read_file_override) {
        return options.read_file_override(path, out_bytes, out_error);
    }
    std::error_code error;
    if (!ops.read_regular_file(path, out_bytes, error)) {
        out_error = error.message();
        return false;
    }
    return true;
}

// Removes a pre-staging directory created by this run only if it is still a real empty directory.
std::string remove_owned_empty_directory(const fs::path &path, const PublicationOps &ops) {
    std::error_code error;
    const fs::file_status status = ops.symlink_status(path, error);
    if (error == std::errc::no_such_file_or_directory ||
        (!error && status.type() == fs::file_type::not_found)) {
        return {};
    }
    if (error || status.type() == fs::file_type::symlink ||
        status.type() != fs::file_type::directory) {
        return "Created parent directory changed type and was left untouched.";
    }
    const bool empty = ops.is_empty_directory(path, error);
    if (error || !empty) {
        return "Created parent directory could not be verified empty and was left untouched.";
    }
    if (!ops.remove(path, error) || error) {
        return "Created parent directory could not be removed; inspect and remove manually.";
    }
    return {};
}

// Verifies the published account and every character's files while staging links remain alive.
bool verify_publication(const MaterializedAccount &materialized, const fs::path &account_dir,
                        const fs::path &staging_dir,
                        const std::vector<std::pair<std::string, fs::path>> &staged_links,
                        const PublicationOps &ops, const FixtureStorageOptions &options,
                        std::vector<WrittenFixtureCharacter> &out_written,
                        FixtureFailure &out_failure, std::string *out_legacy_detail) {
    const auto verify_link_identity = [&](const fs::path &final_path) -> bool {
        for (const auto &[staged_name, target_path] : staged_links) {
            if (target_path != final_path) {
                continue;
            }
            std::error_code error;
            const fs::file_status final_status = ops.symlink_status(final_path, error);
            if (error || final_status.type() == fs::file_type::symlink ||
                final_status.type() != fs::file_type::regular) {
                return false;
            }
            const bool same = ops.equivalent(final_path, staging_dir / staged_name, error);
            return !error && same;
        }
        return false;
    };

    std::string read_error;
    std::string account_bytes;
    const fs::path account_file = account_dir / "account.json";
    if (!verify_link_identity(account_file)) {
        out_failure = {
            "verify", "account", "Published account file no longer matches staging.", {}};
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = "The published account file no longer matches its staged copy.";
        }
        return false;
    }
    if (!read_published_file(account_file, ops, options, account_bytes, read_error)) {
        out_failure = {"verify", "account", "Could not read back account record.", {}};
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = "Could not read back the account: " + read_error;
        }
        return false;
    }
    if (account_bytes != materialized.account_json) {
        out_failure = {"verify", "account", "Account file bytes differed on readback.", {}};
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = "The account file read back with unexpected contents.";
        }
        return false;
    }

    const auto decoded_account = codec::decode_account(account_bytes);
    if (!decoded_account) {
        out_failure = {"verify", "account", "Account record read back invalid.", {}};
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = "Could not read back the account: invalid record.";
        }
        return false;
    }

    const dto::AccountRecord &stored_account = *decoded_account.value();
    if (!stored_account.email_verified ||
        domain::normalize_identity(stored_account.normalized_email) !=
            materialized.normalized_email ||
        domain::normalize_identity(stored_account.account_name) != materialized.account_name) {
        out_failure = {"verify", "account", "Account metadata read back mismatched.", {}};
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = "The account was read back unverified or mismatched.";
        }
        return false;
    }

    out_written.clear();
    out_written.reserve(materialized.characters.size());
    for (std::size_t index = 0; index < materialized.characters.size(); ++index) {
        const MaterializedCharacter &expected = materialized.characters[index];
        const std::string item = "character #" + std::to_string(index + 1);

        const bool linked =
            std::any_of(stored_account.characters.begin(), stored_account.characters.end(),
                        [&](const std::string &linked_name) -> bool {
                            return domain::normalize_identity(linked_name) == expected.stem;
                        });
        if (!linked) {
            out_failure = {"verify", item, "Account record does not link character.", {}};
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail =
                    "The account was read back without " + expected.display_name + ".";
            }
            return false;
        }

        const fs::path char_path = account_dir / (expected.stem + ".character.json");
        std::string char_bytes;
        if (!verify_link_identity(char_path)) {
            out_failure = {
                "verify", item, "Published character file no longer matches staging.", {}};
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "The published character file for " + expected.display_name +
                                     " no longer matches its staged copy.";
            }
            return false;
        }
        if (!read_published_file(char_path, ops, options, char_bytes, read_error)) {
            out_failure = {"verify", item, "Could not read back character file.", {}};
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "Could not read back " + expected.display_name +
                                     "'s character file: " + read_error;
            }
            return false;
        }
        if (char_bytes != expected.character_json) {
            out_failure = {"verify", item, "Character file bytes differed on readback.", {}};
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "The character file read back for " + expected.display_name +
                                     " had unexpected contents.";
            }
            return false;
        }
        const auto decoded_char = codec::decode_character(char_bytes);
        if (!decoded_char) {
            out_failure = {"verify", item, "Character file read back invalid.", {}};
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "Could not read back " + expected.display_name +
                                     "'s character file: invalid record.";
            }
            return false;
        }
        const dto::CharacterRecord &stored_char = *decoded_char.value();
        if (!ascii::equals_ignoring_case(stored_char.name, expected.display_name) ||
            stored_char.level != expected.level ||
            static_cast<std::int64_t>(stored_char.persistent_id.value()) != expected.idnum) {
            out_failure = {"verify", item, "Character file read back mismatched.", {}};
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "The character file read back for " + expected.display_name +
                                     " did not match expected identity or level.";
            }
            return false;
        }

        const fs::path objects_path = account_dir / (expected.stem + ".objects.json");
        std::string objects_bytes;
        if (!verify_link_identity(objects_path)) {
            out_failure = {"verify", item, "Published objects file no longer matches staging.", {}};
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "The published objects file for " + expected.display_name +
                                     " no longer matches its staged copy.";
            }
            return false;
        }
        if (!read_published_file(objects_path, ops, options, objects_bytes, read_error)) {
            out_failure = {"verify", item, "Could not read back objects file.", {}};
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "Could not read back " + expected.display_name +
                                     "'s objects file: " + read_error;
            }
            return false;
        }
        if (objects_bytes != expected.objects_json) {
            out_failure = {"verify", item, "Objects file bytes differed on readback.", {}};
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "The objects file read back for " + expected.display_name +
                                     " had unexpected contents.";
            }
            return false;
        }
        if (!codec::decode_inventory(objects_bytes)) {
            out_failure = {"verify", item, "Objects file read back invalid.", {}};
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "Could not read back " + expected.display_name +
                                     "'s objects file: invalid record.";
            }
            return false;
        }

        const fs::path exploits_path = account_dir / (expected.stem + ".exploits.json");
        std::string exploits_bytes;
        if (!verify_link_identity(exploits_path)) {
            out_failure = {
                "verify", item, "Published exploits file no longer matches staging.", {}};
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "The published exploits file for " + expected.display_name +
                                     " no longer matches its staged copy.";
            }
            return false;
        }
        if (!read_published_file(exploits_path, ops, options, exploits_bytes, read_error)) {
            out_failure = {"verify", item, "Could not read back exploits file.", {}};
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "Could not read back " + expected.display_name +
                                     "'s exploits file: " + read_error;
            }
            return false;
        }
        if (exploits_bytes != expected.exploits_json) {
            out_failure = {"verify", item, "Exploits file bytes differed on readback.", {}};
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "The exploits file read back for " + expected.display_name +
                                     " had unexpected contents.";
            }
            return false;
        }
        const auto decoded_exploits = codec::decode_exploits(exploits_bytes);
        if (!decoded_exploits) {
            out_failure = {"verify", item, "Exploits file read back invalid.", {}};
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "Could not read back " + expected.display_name +
                                     "'s exploits file: invalid record.";
            }
            return false;
        }
        if (!decoded_exploits.value()->entries.empty()) {
            out_failure = {"verify", item, "Exploits file was not empty on readback.", {}};
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = expected.display_name + "'s exploits file holds " +
                                     std::to_string(decoded_exploits.value()->entries.size()) +
                                     " records; it was written empty.";
            }
            return false;
        }

        WrittenFixtureCharacter row;
        row.name = expected.display_name;
        row.idnum = static_cast<long>(expected.idnum);
        row.character_file = char_path;
        row.skill_knowledge = expected.skill_knowledge;
        out_written.push_back(std::move(row));
    }
    return true;
}

// Core offline publisher shared by publish_fixture_account() and the temporary 5-arg bridge.
rots::outcome::Outcome<FixturePublication, FixtureFailure>
publish_fixture_account_internal(const FixtureAccountInput &input, const fs::path &root,
                                 std::int64_t now, const FixtureStorageOptions &options,
                                 std::string *out_legacy_detail) {
    using Result = rots::outcome::Outcome<FixturePublication, FixtureFailure>;
    const PublicationOps &ops = options.ops != nullptr ? *options.ops : PublicationOps::system();

    const auto boundary = validate_directory_boundary(root, ops, options.require_owner_only_root);
    if (!boundary) {
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = "The lib '" + root.string() + "' is not a directory.";
        }
        return Result::failure({"root", "lib", boundary.error()->reason, {}});
    }
    const fs::path resolved_root = *boundary.value();

    // Validate account email and password rules before inspecting or scanning.
    if (const auto email_error = domain::check_email(input.email)) {
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = std::string(domain::describe(*email_error));
        }
        return Result::failure({"input", "email", std::string(domain::describe(*email_error)), {}});
    }
    if (const auto password_error = domain::check_password(input.password)) {
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = std::string(domain::describe(*password_error));
        }
        return Result::failure(
            {"input", "password", std::string(domain::describe(*password_error)), {}});
    }

    const std::string normalized_email = domain::normalize_identity(input.email);
    const std::string bucket = bucket_for_name(normalized_email);
    const fs::path accounts_dir = resolved_root / "accounts";
    const fs::path bucket_dir = accounts_dir / bucket;
    const fs::path account_dir = bucket_dir / normalized_email;
    std::error_code error;
    // Refuse an existing target account directory (even if empty) before inventory scans it.
    const fs::file_status existing_dir_status = ops.symlink_status(account_dir, error);
    if (error && error != std::errc::no_such_file_or_directory) {
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = "Could not check the account directory '" + account_dir.string() +
                                 "': " + error.message();
        }
        return Result::failure(
            {"claim", "account", "Could not inspect destination account directory.", {}});
    }
    if (!error && existing_dir_status.type() != fs::file_type::not_found) {
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = "The account directory '" + account_dir.string() +
                                 "' already exists; remove it or use another email.";
        }
        return Result::failure(
            {"claim", "account", "Destination account directory already exists.", {}});
    }

    const auto inventory = scan_fixture_lib_internal(resolved_root, ops, out_legacy_detail);
    if (!inventory) {
        return Result::failure(*inventory.error());
    }
    if (inventory.value()->emails_lower.count(normalized_email) != 0) {
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = "An account already exists for that email address.";
        }
        return Result::failure({"input", "email", "Account already exists for email.", {}});
    }

    // Validate character names against the spec and existing lib inventory.
    std::set<std::string> batch_names;
    for (std::size_t index = 0; index < input.characters.size(); ++index) {
        const std::string &raw_name = input.characters[index].record.name;
        const std::string item = "character #" + std::to_string(index + 1);
        if (const auto name_error = domain::check_character_name(raw_name)) {
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "Could not write " + raw_name + "'s character file: " +
                                     std::string(domain::describe(*name_error));
            }
            return Result::failure({"input", item, std::string(domain::describe(*name_error)), {}});
        }
        const std::string lower_name = domain::normalize_identity(raw_name);
        if (!batch_names.insert(lower_name).second) {
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "Duplicate character name " + raw_name + " in spec.";
            }
            return Result::failure({"input", item, "Duplicate character name in batch.", {}});
        }
        if (inventory.value()->character_names_lower.count(lower_name) != 0) {
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "A character named " + raw_name + " is already in the lib.";
            }
            return Result::failure(
                {"inventory", item, "Character name is already in the lib.", {}});
        }
    }

    // Reserve the complete ID range safely before materializing or staging any file.
    const auto first_id =
        reserve_fixture_id_range(inventory.value()->highest_idnum, input.characters.size());
    if (!first_id) {
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = "The lib's highest idnum, " +
                                 std::to_string(inventory.value()->highest_idnum) +
                                 ", leaves no room for the spec's characters (" +
                                 std::to_string(input.characters.size()) + ") at or below " +
                                 std::to_string(LARGEST_IDNUM) + ".";
        }
        return Result::failure(*first_id.error());
    }

    const auto account_name =
        allocate_account_name(normalized_email, inventory.value()->account_names_lower);
    if (!account_name) {
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail =
                "Unable to allocate a unique account record for that email address.";
        }
        return Result::failure(
            {"input", "account", "Could not allocate a unique account name.", {}});
    }

    // Hash password independently of the command RNG stream.
    CryptPasswordHasher default_hasher;
    domain::PasswordHasher &hasher = options.hasher != nullptr ? *options.hasher : default_hasher;
    const auto hashed = hasher.hash(input.password);
    if (!hashed || hashed->hash.empty() || !hasher.matches(input.password, hashed->hash)) {
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = "Failed to generate account password verifier.";
        }
        return Result::failure({"hash", "password", "Could not hash account password.", {}});
    }

    // Validate support file templates before staging.
    if (!codec::decode_inventory(EMPTY_INVENTORY) || !codec::decode_exploits(EMPTY_HISTORY)) {
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = "Internal default support file encoding is invalid.";
        }
        return Result::failure(
            {"materialize", "support", "Default support file failed validation.", {}});
    }

    // Materialize every character and the account record completely in memory first.
    MaterializedAccount materialized;
    materialized.account_name = *account_name;
    materialized.normalized_email = normalized_email;
    materialized.bucket = bucket;
    materialized.characters.reserve(input.characters.size());

    dto::AccountRecord account_record;
    account_record.schema_version = 1;
    account_record.account_name = *account_name;
    account_record.normalized_email = normalized_email;
    account_record.password_hash = hashed->hash;
    account_record.password_salt = hashed->salt;
    account_record.email_verified = true;
    account_record.email_verified_by = EMAIL_VERIFIER;
    account_record.email_verified_at = now;
    account_record.created_at = now;
    account_record.updated_at = now;

    for (std::size_t index = 0; index < input.characters.size(); ++index) {
        const FixtureAccountCharacter &source = input.characters[index];
        const std::int64_t assigned_id = *first_id.value() + static_cast<std::int64_t>(index);
        dto::CharacterRecord record = source.record;
        record.name = capitalize_character_name(record.name);
        record.persistent_id =
            rots::domain_ids::PersistentId{static_cast<std::uint64_t>(assigned_id)};
        record.last_logon = now;

        const auto encoded_char = codec::encode_character(record);
        if (!encoded_char) {
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "Could not encode " + record.name + "'s character file.";
            }
            return Result::failure({"materialize",
                                    "character #" + std::to_string(index + 1),
                                    "Character record failed encoding validation.",
                                    {}});
        }

        const std::string stem = domain::normalize_identity(record.name);
        MaterializedCharacter entry;
        entry.display_name = record.name;
        entry.stem = stem;
        entry.idnum = assigned_id;
        entry.level = record.level;
        entry.character_json = *encoded_char.value();
        entry.objects_json.assign(EMPTY_INVENTORY);
        entry.exploits_json.assign(EMPTY_HISTORY);
        entry.skill_knowledge = source.skill_knowledge;
        materialized.characters.push_back(std::move(entry));

        account_record.characters.push_back(stem);
        dto::AccountRecord::Link link;
        link.character_name = stem;
        link.character_path = stem + ".character.json";
        link.object_path = stem + ".objects.json";
        link.exploits_path = stem + ".exploits.json";
        account_record.character_links.push_back(std::move(link));
    }

    const auto encoded_account = codec::encode_account(account_record);
    if (!encoded_account) {
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = "Could not encode the account record.";
        }
        return Result::failure(
            {"materialize", "account", "Account record failed encoding validation.", {}});
    }
    materialized.account_json = *encoded_account.value();

    // Ensure parent directories exist (tracking any we created for rollback).
    bool created_accounts_dir = false;
    bool created_bucket_dir = false;
    FixtureFailure failure;
    if (!ensure_directory(accounts_dir, ops, created_accounts_dir, failure)) {
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = failure.reason;
        }
        return Result::failure(std::move(failure));
    }
    if (!ensure_directory(bucket_dir, ops, created_bucket_dir, failure)) {
        if (created_accounts_dir) {
            failure.recovery = remove_owned_empty_directory(accounts_dir, ops);
        }
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = failure.reason;
        }
        return Result::failure(std::move(failure));
    }

    PrivateStaging staging;
    const auto staging_result = staging.reserve(bucket_dir, ops);
    if (!staging_result) {
        std::string recovery;
        if (created_bucket_dir) {
            recovery = remove_owned_empty_directory(bucket_dir, ops);
        }
        if (created_accounts_dir && recovery.empty()) {
            recovery = remove_owned_empty_directory(accounts_dir, ops);
        }
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = staging_result.error()->reason;
        }
        return Result::failure(
            {"stage", "staging", staging_result.error()->reason, std::move(recovery)});
    }
    if (created_accounts_dir) {
        staging.adopt_created_directory(accounts_dir);
    }
    if (created_bucket_dir) {
        staging.adopt_created_directory(bucket_dir);
    }

    // Stage all files using neutral opaque names so staging locators carry no account identifiers.
    struct PendingLink {
        std::string staged_name;
        fs::path final_path;
        std::string item;
    };
    std::vector<PendingLink> pending_links;
    std::size_t staged_index = 0;
    const auto stage_entry = [&](std::string_view bytes, fs::path final_path,
                                 std::string item) -> bool {
        ++staged_index;
        const std::string staged_name = "entry-" + std::to_string(staged_index);
        const auto staged = staging.stage_file(staged_name, bytes);
        if (!staged) {
            const CleanupReport rolled_back = staging.rollback();
            failure = {"stage", std::move(item), staged.error()->reason,
                       format_recovery_advice(rolled_back)};
            return false;
        }
        pending_links.push_back({staged_name, std::move(final_path), std::move(item)});
        return true;
    };

    for (std::size_t index = 0; index < materialized.characters.size(); ++index) {
        const MaterializedCharacter &character = materialized.characters[index];
        const std::string label = "character #" + std::to_string(index + 1);
        if (!stage_entry(character.character_json,
                         account_dir / (character.stem + ".character.json"), label) ||
            !stage_entry(character.objects_json, account_dir / (character.stem + ".objects.json"),
                         label) ||
            !stage_entry(character.exploits_json, account_dir / (character.stem + ".exploits.json"),
                         label)) {
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = failure.reason;
            }
            return Result::failure(std::move(failure));
        }
    }
    // Publish account metadata last.
    if (!stage_entry(materialized.account_json, account_dir / "account.json", "account")) {
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = failure.reason;
        }
        return Result::failure(std::move(failure));
    }

    // Confirm every target belongs strictly under account_dir before claiming it.
    for (const PendingLink &pending : pending_links) {
        if (pending.final_path.parent_path() != account_dir ||
            !is_safe_single_name(pending.final_path.filename().string())) {
            const CleanupReport rolled_back = staging.rollback();
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = "Refusing to publish outside the claimed account directory.";
            }
            return Result::failure({"publish", pending.item,
                                    "Target path escapes claimed account directory.",
                                    format_recovery_advice(rolled_back)});
        }
    }

    const auto claimed = staging.claim_directory(account_dir);
    if (!claimed) {
        const CleanupReport rolled_back = staging.rollback();
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = claimed.error()->code == std::errc::file_exists
                                     ? "The account directory '" + account_dir.string() +
                                           "' already exists; remove it or use another email."
                                     : claimed.error()->reason;
        }
        return Result::failure(
            {"claim", "account", claimed.error()->reason, format_recovery_advice(rolled_back)});
    }

    for (const PendingLink &pending : pending_links) {
        const auto linked = staging.publish_file(pending.staged_name, pending.final_path);
        if (!linked) {
            const CleanupReport rolled_back = staging.rollback();
            if (out_legacy_detail != nullptr) {
                *out_legacy_detail = linked.error()->reason;
            }
            return Result::failure({"publish", pending.item, linked.error()->reason,
                                    format_recovery_advice(rolled_back)});
        }
    }

    std::vector<std::pair<std::string, fs::path>> staged_links;
    staged_links.reserve(pending_links.size());
    for (const PendingLink &pending : pending_links) {
        staged_links.emplace_back(pending.staged_name, pending.final_path);
    }

    std::vector<WrittenFixtureCharacter> written;
    if (!verify_publication(materialized, account_dir, staging.directory(), staged_links, ops,
                            options, written, failure, out_legacy_detail)) {
        const CleanupReport rolled_back = staging.rollback();
        failure.recovery = format_recovery_advice(rolled_back);
        return Result::failure(std::move(failure));
    }

    const CleanupReport cleaned = staging.cleanup_staging();
    FixturePublication publication;
    publication.characters = std::move(written);
    if (!cleaned.clean) {
        publication.cleanup_warning = format_cleanup_warning(WARNING_PREFIX, cleaned);
    }
    return Result::success(std::move(publication));
}

} // namespace

rots::outcome::Outcome<FixtureLibInventory, FixtureFailure>
scan_fixture_lib(const fs::path &root, const PublicationOps &ops) {
    return scan_fixture_lib_internal(root, ops, nullptr);
}

rots::outcome::Outcome<std::int64_t, FixtureFailure>
reserve_fixture_id_range(std::int64_t highest_idnum, std::size_t count) {
    using Result = rots::outcome::Outcome<std::int64_t, FixtureFailure>;
    if (count == 0) {
        return Result::failure({"id", "characters", "At least one character is required.", {}});
    }
    const std::int64_t clamped_highest = std::max<std::int64_t>(0, highest_idnum);
    if (clamped_highest >= LARGEST_IDNUM) {
        return Result::failure({"id", "characters", "Lib ID range is exhausted at INT32_MAX.", {}});
    }
    const std::int64_t first_idnum =
        std::max(clamped_highest + 1, static_cast<std::int64_t>(FIRST_FIXTURE_IDNUM));
    const std::uint64_t ids_left = static_cast<std::uint64_t>(LARGEST_IDNUM - first_idnum) + 1;
    if (count > ids_left) {
        return Result::failure(
            {"id", "characters", "Requested character count exceeds INT32_MAX.", {}});
    }
    return Result::success(first_idnum);
}

rots::outcome::Outcome<FixturePublication, FixtureFailure>
publish_fixture_account(const FixtureAccountInput &input, const fs::path &root, std::int64_t now,
                        const FixtureStorageOptions &options) {
    return publish_fixture_account_internal(input, root, now, options, nullptr);
}

namespace {

rots::outcome::Outcome<FixturePublication, FixtureFailure>
write_fixtures_to_lib_internal(const FixtureSpec &spec, const fs::path &lib_directory,
                               std::int64_t now, rots::dice::RandomSource &random,
                               std::string *out_legacy_detail) {
    using Result = rots::outcome::Outcome<FixturePublication, FixtureFailure>;
    const auto fail = [&](FixtureFailure failure, std::string legacy_detail) -> Result {
        if (out_legacy_detail != nullptr) {
            *out_legacy_detail = std::move(legacy_detail);
        }
        return Result::failure(std::move(failure));
    };

    const PublicationOps &ops = PublicationOps::system();
    const auto boundary = validate_directory_boundary(lib_directory, ops, false);
    if (!boundary) {
        return fail({"root", "lib", boundary.error()->reason, {}},
                    "The lib '" + lib_directory.string() + "' is not a directory.");
    }
    const fs::path resolved_lib = *boundary.value();

    // Check email/password and target account directory before scanning existing records.
    if (const auto email_error = domain::check_email(spec.email)) {
        const std::string detail(domain::describe(*email_error));
        return fail({"account", "email", detail, {}}, detail);
    }
    if (const auto password_error = domain::check_password(spec.password)) {
        const std::string detail(domain::describe(*password_error));
        return fail({"account", "password", detail, {}}, detail);
    }
    const std::string normalized_email = domain::normalize_identity(spec.email);
    const std::string bucket = bucket_for_name(normalized_email);
    const fs::path account_dir = resolved_lib / "accounts" / bucket / normalized_email;
    std::error_code error;
    const fs::file_status dir_status = ops.symlink_status(account_dir, error);
    if (!error && dir_status.type() != fs::file_type::not_found) {
        return fail({"claim", "account", "Account directory already exists.", {}},
                    "The account directory '" + account_dir.string() + "' for " + spec.email +
                        " already exists; remove it or use another email.");
    }

    // Preflight inventory and ID reservation through the offline implementation.
    const auto inventory = scan_fixture_lib_internal(resolved_lib, ops, out_legacy_detail);
    if (!inventory) {
        return Result::failure(*inventory.error());
    }
    if (inventory.value()->emails_lower.count(normalized_email) != 0) {
        return fail({"account", "email", "An account already exists for that email address.", {}},
                    "An account already exists for that email address.");
    }
    for (std::size_t index = 0; index < spec.characters.size(); ++index) {
        const FixtureSpec::Character &character = spec.characters[index];
        if (inventory.value()->character_names_lower.count(ascii::to_lower_copy(character.name)) !=
            0) {
            return fail({"inventory",
                         "character #" + std::to_string(index + 1),
                         "Character name already exists in the lib.",
                         {}},
                        "A character named " + character.name + " is already in the lib.");
        }
    }

    const auto first_id =
        reserve_fixture_id_range(inventory.value()->highest_idnum, spec.characters.size());
    if (!first_id) {
        const std::string detail = "The lib's highest idnum, " +
                                   std::to_string(inventory.value()->highest_idnum) +
                                   ", leaves no room for the spec's characters (" +
                                   std::to_string(spec.characters.size()) + ") at or below " +
                                   std::to_string(LARGEST_IDNUM) + ".";
        return fail(*first_id.error(), detail);
    }

    const auto account_name =
        allocate_account_name(normalized_email, inventory.value()->account_names_lower);
    if (!account_name) {
        return fail({"account",
                     "account",
                     "Unable to allocate a unique account record for that email address.",
                     {}},
                    "Unable to allocate a unique account record for that email address.");
    }

    // Build all characters purely in memory using F7's CharacterInitializer + progression helpers.
    FixtureAccountInput input;
    input.email = spec.email;
    input.password = spec.password;
    input.characters.reserve(spec.characters.size());

    for (std::size_t index = 0; index < spec.characters.size(); ++index) {
        const FixtureSpec::Character &character = spec.characters[index];
        const std::int64_t assigned_id = *first_id.value() + static_cast<std::int64_t>(index);
        if (const auto name_error = domain::check_character_name(character.name)) {
            const std::string detail(domain::describe(*name_error));
            return fail({"draft", "character #" + std::to_string(index + 1), detail, {}},
                        "Could not write " + character.name + "'s character file: " + detail);
        }
        const FixtureResult made = make_fixture_character(
            character, rots::domain_ids::PersistentId{static_cast<std::uint64_t>(assigned_id)}, now,
            "", random);
        if (!made) {
            return fail(*made.error(), "Could not make the character " + character.name + ": " +
                                           made.error()->reason);
        }
        const auto &fixture = *made.value();
        if (fixture.knowledge.size() != character.skill_practices.size()) {
            const std::string detail =
                "The maker reported knowledge for " + std::to_string(fixture.knowledge.size()) +
                " of " + character.name + "'s " + std::to_string(character.skill_practices.size()) +
                " skills.";
            return fail({"progress", "character #" + std::to_string(index + 1), detail, {}},
                        detail);
        }

        FixtureAccountCharacter entry;
        entry.record = fixture.record;
        entry.skill_knowledge.reserve(fixture.knowledge.size());
        for (std::size_t skill = 0; skill < fixture.knowledge.size(); ++skill) {
            entry.skill_knowledge.emplace_back(character.skill_practices[skill].first,
                                               fixture.knowledge[skill]);
        }
        input.characters.push_back(std::move(entry));
    }

    FixtureStorageOptions storage_options;
#ifdef ROTS_READBACK_PROBE
    // Test-only hook for rotstool_readback_probe (-DROTS_READBACK_PROBE
    // -Dread_account_object_file=read_fixture_objects). Never compiled into rotstool itself.
    storage_options.read_file_override = [&](const fs::path &path, std::string &out_bytes,
                                             std::string &out_error) -> bool {
        std::error_code read_error;
        if (!ops.read_regular_file(path, out_bytes, read_error)) {
            out_error = read_error.message();
            return false;
        }
        const std::string file_name = path.filename().string();
        constexpr std::string_view objects_suffix = ".objects.json";
        if (file_name.size() > objects_suffix.size() &&
            file_name.compare(file_name.size() - objects_suffix.size(), objects_suffix.size(),
                              objects_suffix) == 0) {
            const std::string stem = file_name.substr(0, file_name.size() - objects_suffix.size());
            const std::string display = capitalize_character_name(stem);
            std::string probe_bytes;
            int probe_version = 0;
            if (!account::read_account_object_file(resolved_lib.string(), *account_name, display,
                                                   &probe_bytes, &out_error, &probe_version)) {
                return false;
            }
        }
        return true;
    };
#endif

    return publish_fixture_account_internal(input, resolved_lib, now, storage_options,
                                            out_legacy_detail);
}

} // namespace

rots::outcome::Outcome<FixturePublication, FixtureFailure>
write_fixtures_to_lib(const FixtureSpec &spec, const fs::path &root, std::int64_t now,
                      rots::dice::RandomSource &random) {
    return write_fixtures_to_lib_internal(spec, root, now, random, nullptr);
}

bool write_fixtures_to_lib(const FixtureSpec &spec, const fs::path &lib_directory, long now,
                           std::vector<WrittenFixtureCharacter> &out_written,
                           std::string &out_error_message) {
    out_written.clear();
    out_error_message.clear();
    rots::dice::StdlibRandomSource random;
    const auto published = write_fixtures_to_lib_internal(
        spec, lib_directory, static_cast<std::int64_t>(now), random, &out_error_message);
    if (!published) {
        if (out_error_message.empty()) {
            out_error_message = published.error()->reason;
        }
        return false;
    }
    out_written = published.value()->characters;
    return true;
}
