#include "roster_cache.h"

#include "account_management.h"
#include "rots/class_catalog/profession_coefficient.h"

#include <algorithm>
#include <string>
#include <unordered_map>

namespace roster_cache {

namespace {

    std::unordered_map<std::string, RosterSummary> g_summaries;

    // ASCII unit separator prevents collisions between root_directory and character_name.
    const char kKeySeparator = '\x1f';

    // Builds the cache key from `root_directory` and the normalized `character_name`.
    // Bug: omits `account_name`, so a non-owning lookup in get() caches readable == false under
    // this key and returns that failure for subsequent calls with the real owning account.
    std::string compose_key(const std::string& root_directory, const std::string& character_name)
    {
        std::string key;
        key.reserve(root_directory.size() + 1 + character_name.size());
        key.append(root_directory);
        key.push_back(kKeySeparator);
        key.append(account::normalize_account_name(character_name));
        return key;
    }

    bool g_enabled = false;

    // Default backing reader forwarding to account::read_account_character_file().
    bool default_reader(const std::string& root_directory, const std::string& account_name,
        const std::string& character_name, char_file_u* stored_character, std::string* error_message)
    {
        return account::read_account_character_file(
            root_directory, account_name, character_name, stored_character, error_message);
    }

    ReaderFn g_reader = &default_reader;

    // Clamps profession points to the range class_catalog has coefficients for.
    short clamp_coefficient(int value)
    {
        const int clamped = std::clamp(value, 0, rots::class_catalog::MAX_COEFFICIENT_POINTS);
        return static_cast<short>(clamped);
    }

    // Extracts the roster-relevant fields from a loaded character record and marks it readable.
    RosterSummary summarize(const char_file_u& stored_character)
    {
        RosterSummary summary;
        summary.readable = true;
        summary.level = static_cast<unsigned char>(stored_character.level);
        summary.race = static_cast<unsigned char>(stored_character.race);
        for (int profession = 0; profession <= MAX_PROFS; ++profession)
            summary.prof_coof[profession] = clamp_coefficient(stored_character.profs.prof_coof[profession]);
        return summary;
    }

} // namespace

bool get(const std::string& root_directory, const std::string& account_name,
    const std::string& character_name, RosterSummary* summary)
{
    if (summary == nullptr)
        return false;

    const std::string key = compose_key(root_directory, character_name);
    if (g_enabled) {
        const auto cached_entry = g_summaries.find(key);
        if (cached_entry != g_summaries.end()) {
            *summary = cached_entry->second;
            return true;
        }
    }

    char_file_u stored_character {};
    std::string read_error;
    RosterSummary loaded;
    if (g_reader(root_directory, account_name, character_name, &stored_character, &read_error))
        loaded = summarize(stored_character);
    // On read failure, `loaded` stays default-constructed with readable == false.

    if (g_enabled)
        g_summaries[key] = loaded;

    *summary = loaded;
    return true;
}

void invalidate_character(const std::string& root_directory, const std::string& character_name)
{
    g_summaries.erase(compose_key(root_directory, character_name));
}

void clear()
{
    g_summaries.clear();
}

void set_enabled(bool enabled)
{
    g_enabled = enabled;
}

void set_backing_reader_for_testing(ReaderFn reader)
{
    g_reader = (reader == nullptr) ? &default_reader : reader;
}

} // namespace roster_cache
