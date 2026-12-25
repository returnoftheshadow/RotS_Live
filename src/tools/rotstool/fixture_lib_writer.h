#ifndef FIXTURE_LIB_WRITER_H
#define FIXTURE_LIB_WRITER_H

#include "fixture_failure.h"
#include "fixture_spec.h"
#include "private_publication.h"
#include "rots/account_domain/password_hasher.h"
#include "rots/dice/random_source.h"
#include "rots/outcome/outcome.h"
#include "rots/persistence_dto/character_record.h"
#include "written_fixture_character.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

// Idnum of the first fixture character in a lib that has none above it.
constexpr long FIRST_FIXTURE_IDNUM = 9000001;

// A verified publication remains successful if removing a staging link fails.
struct FixturePublication {
    std::vector<WrittenFixtureCharacter> characters; // Verified rows in input order.
    std::optional<std::string> cleanup_warning; // Safe residue locator and manual cleanup advice.
    // Oddities found in the lib that did not stop the publication. They name no account.
    std::vector<std::string> warnings;
};

// One character record ready for offline storage, paired with its ordered skill results.
struct FixtureAccountCharacter {
    rots::persistence_dto::CharacterRecord record;    // Final values for persistence_codec.
    std::vector<std::pair<int, int>> skill_knowledge; // (skill index, knowledge %) in spec order.
};

// Complete account payload for one explicit-root offline fixture publication.
struct FixtureAccountInput {
    std::string email;    // Normalized or raw account login email.
    std::string password; // Plaintext password validated and hashed before staging.
    std::vector<FixtureAccountCharacter> characters; // Characters in spec order.
};

// Optional seams for fault injection, deterministic password hashing, and stricter root privacy.
struct FixtureStorageOptions {
    const rotstool::publication::PublicationOps *ops = nullptr; // Borrowed; defaults to system().
    rots::account_domain::PasswordHasher *hasher =
        nullptr; // Borrowed; defaults to portable SHA-512-crypt ($6$).
    // Optional hook whose result replaces the bytes read back during verification.
    // Receives the published file path; returns false with a sanitized reason on failure.
    std::function<bool(const std::filesystem::path &, std::string &, std::string &)>
        read_file_override;
    // When true, rejects root directories that grant any permission to group or others.
    bool require_owner_only_root = false;
};

// Offline inventory of character names, account names/emails, and highest persistent ID under a
// lib.
struct FixtureLibInventory {
    // Lower-cased names from accounts/, players/ and unclaimed/.
    std::set<std::string> character_names_lower;
    std::set<std::string> account_names_lower;   // Lower-cased account names from accounts/.
    std::set<std::string> emails_lower;          // Normalized emails from accounts/.
    std::int64_t highest_idnum = 0;              // Highest observed ID, or 0 when none exist.
    std::vector<std::string> warnings; // As in FixturePublication.
};

// Finds the names and IDs in use under an explicit root without changing the process working
// directory. Refuses anything that may hide one, such as a damaged player file or a symbolic link.
// Failure fields are redacted of account identifiers and secrets.
[[nodiscard]] rots::outcome::Outcome<FixtureLibInventory, FixtureFailure>
scan_fixture_lib(const std::filesystem::path& root);

// Reserves count contiguous IDs starting at max(highest_idnum + 1, FIRST_FIXTURE_IDNUM),
// ensuring the final assigned ID does not exceed INT32_MAX without overflowing 32-bit long.
[[nodiscard]] rots::outcome::Outcome<std::int64_t, FixtureFailure>
reserve_fixture_id_range(std::int64_t highest_idnum, std::size_t count);

// Stages, claims, hard-link publishes, and verifies one complete fixture account under an explicit
// offline root without changing the process working directory or calling legacy account globals.
// After verified readback, staging cleanup failures are returned as cleanup_warning on success.
[[nodiscard]] rots::outcome::Outcome<FixturePublication, FixtureFailure>
publish_fixture_account(const FixtureAccountInput &input, const std::filesystem::path &root,
                        std::int64_t now, const FixtureStorageOptions &options = {});

// Builds, stages, claims, hard-link publishes, and verifies one complete fixture account under an
// explicit offline root without changing the process working directory.
// After verified readback, staging cleanup failures are returned as cleanup_warning on success.
[[nodiscard]] rots::outcome::Outcome<FixturePublication, FixtureFailure>
write_fixtures_to_lib(const FixtureSpec &spec, const std::filesystem::path &root, std::int64_t now,
                      rots::dice::RandomSource &random);

// Compatibility overload for existing callers/tests using the process std::rand stream.
[[nodiscard]] bool write_fixtures_to_lib(const FixtureSpec &spec,
                                         const std::filesystem::path &lib_directory, long now,
                                         std::vector<WrittenFixtureCharacter> &out_written,
                                         std::string &out_error_message);

#endif /* FIXTURE_LIB_WRITER_H */
