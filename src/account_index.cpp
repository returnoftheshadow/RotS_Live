#include "account_index.h"

#include "account_management_identity.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace account_index {

namespace {

    // Normalized email (or path key for legacy quarantines) -> indexed entry.
    std::unordered_map<std::string, Entry> g_entries;
    // Uncontested normalized account name -> owning email.
    std::unordered_map<std::string, std::string> g_account_names;
    // Uncontested normalized character name -> owning email.
    std::unordered_map<std::string, std::string> g_characters;
    // Owning email -> character keys it currently claims (for withdrawal on upsert/quarantine).
    std::unordered_map<std::string, std::vector<std::string>> g_owned_characters;

    // A key lives in either its uncontested map above or its contested map below, never both.
    using ClaimantSet = std::set<std::string>;

    // Account names claimed by multiple emails; lookups refuse so write_account_file() cannot
    // delete another record's file.
    std::unordered_map<std::string, ClaimantSet> g_contested_account_names;
    // Character names claimed by multiple emails; lookups refuse so save_char() cannot write into
    // a non-owning account's directory.
    std::unordered_map<std::string, ClaimantSet> g_contested_characters;
    // Normalized email -> (record_path -> declared account name) when paths disagree on the name.
    std::unordered_map<std::string, std::map<std::string, std::string>> g_contested_emails;

    bool g_enabled = false;
    // Storage root that all indexed record_path values were composed against.
    std::string g_root_directory = ".";

    // Writes `text` into `*error_message` when non-null.
    void set_error(std::string* error_message, const std::string& text)
    {
        if (error_message != nullptr)
            *error_message = text;
    }

    // Records `owner` as a claimant of `key`, promoting from `owners` to `contested` on a second
    // distinct owner.
    void claim_key(std::unordered_map<std::string, std::string>& owners,
        std::unordered_map<std::string, ClaimantSet>& contested, const std::string& key,
        const std::string& owner)
    {
        const auto claims = contested.find(key);
        if (claims != contested.end()) {
            claims->second.insert(owner);
            return;
        }

        const auto existing = owners.find(key);
        if (existing == owners.end()) {
            owners[key] = owner;
            return;
        }
        // Re-claiming an already owned key on rewrite is a no-op.
        if (existing->second == owner)
            return;

        ClaimantSet claimants;
        claimants.insert(existing->second);
        claimants.insert(owner);
        owners.erase(existing);
        contested.emplace(key, std::move(claimants));
    }

    // Removes `owner`'s claim on `key`, demoting back to `owners` when one claimant remains.
    void withdraw_key_claim(std::unordered_map<std::string, std::string>& owners,
        std::unordered_map<std::string, ClaimantSet>& contested, const std::string& key,
        const std::string& owner)
    {
        const auto claims = contested.find(key);
        if (claims != contested.end()) {
            claims->second.erase(owner);
            if (claims->second.size() == 1)
                owners[key] = *claims->second.begin();
            if (claims->second.size() <= 1)
                contested.erase(claims);
            return;
        }

        const auto existing = owners.find(key);
        // Check ownership so we never erase another record's claim.
        if (existing != owners.end() && existing->second == owner)
            owners.erase(existing);
    }

    // Drops `email` from g_contested_emails once all remaining paths agree on the account name.
    void settle_email_claims(const std::string& email)
    {
        const auto claims = g_contested_emails.find(email);
        if (claims == g_contested_emails.end())
            return;

        bool names_disagree = false;
        for (const auto& claim : claims->second) {
            if (claim.second != claims->second.begin()->second) {
                names_disagree = true;
                break;
            }
        }

        if (!names_disagree || claims->second.size() <= 1)
            g_contested_emails.erase(claims);
    }

    // Owning email -> account names it currently claims (may hold multiple on a disputed email).
    std::map<std::string, std::vector<std::string>> g_owned_account_names;

    // Withdraws all account-name and character claims owned by `email` without removing its entry.
    void erase_owned_keys(const std::string& email)
    {
        const auto owned_names = g_owned_account_names.find(email);
        if (owned_names != g_owned_account_names.end()) {
            for (const std::string& account_name_key : owned_names->second)
                withdraw_key_claim(g_account_names, g_contested_account_names, account_name_key, email);
            g_owned_account_names.erase(owned_names);
        }

        const auto owned = g_owned_characters.find(email);
        if (owned != g_owned_characters.end()) {
            for (const std::string& character_key : owned->second)
                withdraw_key_claim(g_characters, g_contested_characters, character_key, email);
            g_owned_characters.erase(owned);
        }
    }

} // namespace

void upsert(const account::AccountData& account, const std::string& record_path,
    bool legacy_flat_layout)
{
    const std::string email = account::normalize_email(account.normalized_email);
    if (email.empty())
        return;

    const std::string normalized_account_name = account::normalize_account_name(account.account_name);

    const auto existing = g_entries.find(email);
    // Update or open email contention before the layout-precedence early return below.
    const auto email_claims = g_contested_emails.find(email);
    if (email_claims != g_contested_emails.end()) {
        // Restate this path's declared account name and clear contention if all paths now agree.
        email_claims->second[record_path] = normalized_account_name;
        settle_email_claims(email);
    } else if (existing != g_entries.end() && !existing->second.quarantined
        && existing->second.record_path != record_path
        && existing->second.normalized_account_name != normalized_account_name) {
        // Distinct path + differing account name against a healthy incumbent marks the email
        // contested (same-name flat/directory pairs are deduplicated below; quarantined incumbents
        // keep their unreadable status).
        std::map<std::string, std::string> claims;
        claims[existing->second.record_path] = existing->second.normalized_account_name;
        claims[record_path] = normalized_account_name;
        g_contested_emails.emplace(email, std::move(claims));
    }

    // Directory layout takes precedence over legacy flat layout (including quarantined directory
    // records, which default legacy_flat_layout to false).
    // Bug: if a legacy flat upsert resolved a g_contested_emails dispute above via
    // settle_email_claims(), this early return exits before erase_owned_keys(), leaving the flat
    // record's prior account name claimed in g_account_names and g_owned_account_names.
    if (legacy_flat_layout && existing != g_entries.end() && !existing->second.legacy_flat_layout)
        return;

    // Keep both disputing records' character/name claims so the first record's saves are not lost.
    const bool address_is_disputed = g_contested_emails.count(email) != 0;
    if (!address_is_disputed)
        erase_owned_keys(email);

    Entry entry;
    entry.normalized_email = email;
    entry.record_path = record_path;
    entry.normalized_account_name = normalized_account_name;
    entry.legacy_flat_layout = legacy_flat_layout;
    g_entries[email] = entry;

    // Claim current keys; any key still held belongs to another email and becomes contested.
    if (!entry.normalized_account_name.empty()) {
        std::vector<std::string>& owned_names = g_owned_account_names[email];
        if (std::find(owned_names.begin(), owned_names.end(), entry.normalized_account_name) == owned_names.end()) {
            claim_key(g_account_names, g_contested_account_names, entry.normalized_account_name, email);
            owned_names.push_back(entry.normalized_account_name);
        }
    }

    std::vector<std::string> owned;
    if (address_is_disputed) {
        // Preserve incumbent character claims so a later erase_owned_keys() withdraws all of them.
        const auto previously_owned = g_owned_characters.find(email);
        if (previously_owned != g_owned_characters.end())
            owned = previously_owned->second;
    }
    owned.reserve(owned.size() + account.characters.size());
    for (const std::string& character_name : account.characters) {
        const std::string character_key = account::normalize_account_name(character_name);
        if (character_key.empty())
            continue;
        if (std::find(owned.begin(), owned.end(), character_key) != owned.end())
            continue;
        claim_key(g_characters, g_contested_characters, character_key, email);
        owned.push_back(character_key);
    }
    g_owned_characters[email] = std::move(owned);
}

void quarantine(const std::string& normalized_email, const std::string& record_path,
    const std::string& reason)
{
    // Key is used verbatim; path-shaped quarantine keys are case-sensitive filesystem paths.
    if (normalized_email.empty())
        return;

    // Preserve a healthy incumbent at a different path; file the misfiled record under its own
    // path instead (recurses at most once because healthy records are never keyed by path).
    const auto incumbent = g_entries.find(normalized_email);
    if (incumbent != g_entries.end() && !incumbent->second.quarantined
        && incumbent->second.record_path != record_path) {
        if (record_path != normalized_email && !record_path.empty())
            quarantine(record_path, record_path, reason);
        return;
    }

    // Withdraw claims so surviving claimants of any contested key can resolve again.
    erase_owned_keys(normalized_email);
    // Quarantined records declare no usable name and report unreadable rather than duplicate.
    g_contested_emails.erase(normalized_email);

    Entry entry;
    entry.normalized_email = normalized_email;
    entry.record_path = record_path;
    entry.quarantined = true;
    entry.quarantine_reason = reason;
    g_entries[normalized_email] = entry;
}

bool find_path_by_email(const std::string& email, std::string* record_path,
    std::string* error_message)
{
    const std::string normalized_email = account::normalize_email(email);
    if (g_contested_emails.count(normalized_email) != 0) {
        // Matches find_account_by_email_internal()'s duplicate error text.
        set_error(error_message, "Multiple account records exist for that email address.");
        return false;
    }

    const auto entry = g_entries.find(normalized_email);
    if (entry == g_entries.end()) {
        set_error(error_message, "No account exists for that email address.");
        return false;
    }
    if (entry->second.quarantined) {
        set_error(error_message, "That account record could not be read.");
        return false;
    }
    if (record_path != nullptr)
        *record_path = entry->second.record_path;
    set_error(error_message, "");
    return true;
}

bool find_path_by_account_name(const std::string& account_name, std::string* record_path,
    std::string* error_message)
{
    const std::string normalized_account_name = account::normalize_account_name(account_name);
    if (g_contested_account_names.count(normalized_account_name) != 0) {
        // Matches find_account_file_path_by_account_name()'s duplicate error text.
        set_error(error_message, "Multiple account records exist for account '" + normalized_account_name + "'.");
        return false;
    }

    const auto name_entry = g_account_names.find(normalized_account_name);
    if (name_entry == g_account_names.end()) {
        // Matches find_account_file_path_by_account_name()'s missing-file error text.
        set_error(error_message, "Failed to open account file for account '" + normalized_account_name + "': " + std::strerror(ENOENT));
        return false;
    }
    // Inherits find_path_by_email()'s refusal if the resolved email is contested, because g_entries
    // holds only one of the two disputing paths.
    return find_path_by_email(name_entry->second, record_path, error_message);
}

bool find_owner_email_by_character(const std::string& character_name, std::string* owner_email,
    std::string* error_message, std::string* owner_account_name)
{
    const std::string character_key = account::normalize_account_name(character_name);
    if (g_contested_characters.count(character_key) != 0) {
        // Matches find_character_owner_account()'s duplicate text; a non-empty error prevents the
        // owner resolver from treating the character as unlinked.
        set_error(error_message, "Multiple account records claim that linked character.");
        return false;
    }

    const auto character_entry = g_characters.find(character_key);
    if (character_entry == g_characters.end()) {
        set_error(error_message, "");
        return false;
    }

    const auto entry = g_entries.find(character_entry->second);
    if (entry == g_entries.end() || entry->second.quarantined) {
        set_error(error_message, "That account record could not be read.");
        return false;
    }

    if (owner_email != nullptr)
        *owner_email = character_entry->second;
    // Account name is normalized identically to deserialize_account_from_json().
    // Bug: when the email is in g_contested_emails, entry->second.normalized_account_name holds
    // only the last upserted record's name, which may belong to the other disputing record.
    if (owner_account_name != nullptr)
        *owner_account_name = entry->second.normalized_account_name;
    set_error(error_message, "");
    return true;
}

bool find_email_by_account_name(const std::string& account_name, std::string* email,
    std::string* error_message)
{
    const std::string normalized_account_name = account::normalize_account_name(account_name);
    if (g_contested_account_names.count(normalized_account_name) != 0) {
        set_error(error_message, "Multiple account records exist for account '" + normalized_account_name + "'.");
        return false;
    }

    const auto name_entry = g_account_names.find(normalized_account_name);
    if (name_entry == g_account_names.end()) {
        // Callers check the boolean return; this message is not shown to players.
        set_error(error_message, "No account exists with that name.");
        return false;
    }

    const auto entry = g_entries.find(name_entry->second);
    if (entry == g_entries.end() || entry->second.quarantined) {
        set_error(error_message, "That account record could not be read.");
        return false;
    }

    if (email != nullptr)
        *email = name_entry->second;
    set_error(error_message, "");
    return true;
}

bool is_contested_email(const std::string& email)
{
    return g_contested_emails.count(account::normalize_email(email)) != 0;
}

bool is_quarantined(const std::string& email)
{
    return is_quarantined_record_key(account::normalize_email(email));
}

bool is_quarantined_record_key(const std::string& record_key)
{
    const auto entry = g_entries.find(record_key);
    return entry != g_entries.end() && entry->second.quarantined;
}

std::vector<Entry> quarantined_entries()
{
    std::vector<Entry> quarantined;
    for (const auto& entry : g_entries) {
        if (entry.second.quarantined)
            quarantined.push_back(entry.second);
    }
    return quarantined;
}

std::size_t quarantined_count()
{
    std::size_t count = 0;
    for (const auto& entry : g_entries) {
        if (entry.second.quarantined)
            ++count;
    }
    return count;
}

bool note_unreadable_at_runtime(const std::string& record_key, const std::string& reason)
{
    // Exact key lookup, matching quarantine().
    const auto entry = g_entries.find(record_key);
    if (entry == g_entries.end())
        return false;

    // Quarantined records are already reported separately.
    if (entry->second.quarantined)
        return false;

    // Idempotent: return false once marked so callers log only on the first failure.
    if (entry->second.unreadable_at_runtime)
        return false;

    entry->second.unreadable_at_runtime = true;
    entry->second.unreadable_at_runtime_reason = reason;
    return true;
}

bool clear_unreadable_at_runtime(const std::string& record_key)
{
    // Exact key lookup, matching note_unreadable_at_runtime().
    const auto entry = g_entries.find(record_key);
    if (entry == g_entries.end() || !entry->second.unreadable_at_runtime)
        return false;

    entry->second.unreadable_at_runtime = false;
    entry->second.unreadable_at_runtime_reason.clear();
    return true;
}

std::vector<Entry> unreadable_at_runtime_entries()
{
    std::vector<Entry> unreadable;
    for (const auto& entry : g_entries) {
        if (entry.second.unreadable_at_runtime && !entry.second.quarantined)
            unreadable.push_back(entry.second);
    }
    return unreadable;
}

std::size_t unreadable_at_runtime_count()
{
    std::size_t count = 0;
    for (const auto& entry : g_entries) {
        if (entry.second.unreadable_at_runtime && !entry.second.quarantined)
            ++count;
    }
    return count;
}

std::size_t size()
{
    return g_entries.size();
}

bool is_account_name_ambiguous(const std::string& account_name)
{
    return g_contested_account_names.count(account::normalize_account_name(account_name)) != 0;
}

bool is_character_ambiguous(const std::string& character_name)
{
    return g_contested_characters.count(account::normalize_account_name(character_name)) != 0;
}

bool is_email_ambiguous(const std::string& email)
{
    return g_contested_emails.count(account::normalize_email(email)) != 0;
}

std::vector<ContestedKey> contested_keys()
{
    std::vector<ContestedKey> contested;

    for (const auto& claims : g_contested_characters) {
        ContestedKey key;
        key.kind = "character";
        key.key = claims.first;
        key.claimants.assign(claims.second.begin(), claims.second.end());
        contested.push_back(std::move(key));
    }

    for (const auto& claims : g_contested_account_names) {
        ContestedKey key;
        key.kind = "account name";
        key.key = claims.first;
        key.claimants.assign(claims.second.begin(), claims.second.end());
        contested.push_back(std::move(key));
    }

    for (const auto& claims : g_contested_emails) {
        ContestedKey key;
        key.kind = "email";
        key.key = claims.first;
        for (const auto& claim : claims.second)
            key.claimants.push_back(claim.first);
        contested.push_back(std::move(key));
    }

    // Sort for deterministic wizard output across unordered maps.
    std::sort(contested.begin(), contested.end(), [](const ContestedKey& left, const ContestedKey& right) {
        if (left.kind != right.kind)
            return left.kind < right.kind;
        return left.key < right.key;
    });
    return contested;
}

void clear()
{
    g_owned_account_names.clear();
    g_entries.clear();
    g_account_names.clear();
    g_characters.clear();
    g_owned_characters.clear();
    g_contested_account_names.clear();
    g_contested_characters.clear();
    g_contested_emails.clear();
    g_root_directory = ".";
}

void set_root_directory(const std::string& root_directory)
{
    g_root_directory = root_directory;
}

const std::string& root_directory()
{
    return g_root_directory;
}

bool matches_root(const std::string& root_directory)
{
    return root_directory == g_root_directory;
}

void set_enabled(bool enabled)
{
    g_enabled = enabled;
}

bool is_enabled()
{
    return g_enabled;
}

namespace {

} // namespace

} // namespace account_index
