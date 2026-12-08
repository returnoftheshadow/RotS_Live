#include "account_errors.h"

#include "utils.h"

#include <deque>

namespace account_errors {

namespace {

    // Oldest entry at front, newest at back.
    std::deque<Entry> g_entries;

    // Truncates `value` to MAX_RECORDED_FIELD_LENGTH bytes.
    std::string bounded(const std::string& value)
    {
        if (value.size() <= MAX_RECORDED_FIELD_LENGTH)
            return value;
        return value.substr(0, MAX_RECORDED_FIELD_LENGTH);
    }

    // Returns "?" for empty strings so log fields keep a fixed "acct=<x> char=<y>" layout.
    const char* displayable(const std::string& value)
    {
        return value.empty() ? "?" : value.c_str();
    }

} // namespace

const char* source_name(Source source)
{
    switch (source) {
    case Source::Boot:
        return "boot";
    case Source::Migration:
        return "migration";
    case Source::Save:
        return "save";
    }
    return "unknown";
}

void record(Source source, const std::string& account, const std::string& character,
    const std::string& reason, const std::string& actor)
{
    Entry entry;
    entry.when = std::time(nullptr);
    entry.source = source;
    entry.account = bounded(account);
    entry.character = bounded(character);
    entry.actor = bounded(actor);
    entry.reason = bounded(reason);

    // Deduplicate across the full ring so recurring save refusals (retried every autosave) cannot
    // evict boot and migration history, even when multiple characters fail interleaved.
    // Bug: comparison omits `actor`, so a repeat with a different actor overwrites the stored
    // actor and returns early without calling vmudlog().
    for (auto existing = g_entries.begin(); existing != g_entries.end(); ++existing) {
        if (existing->source != entry.source || existing->account != entry.account
            || existing->character != entry.character || existing->reason != entry.reason)
            continue;

        entry.occurrences = existing->occurrences + 1;
        g_entries.erase(existing);
        // Re-append at the back so recent() surfaces still-recurring failures first.
        g_entries.push_back(entry);
        return;
    }

    g_entries.push_back(entry);
    while (g_entries.size() > MAX_RECORDED_ERRORS)
        g_entries.pop_front();

    // Emit the log line on first insertion; deduplicated repeats returned early above.
    const std::string by = entry.actor.empty() ? std::string() : " by=" + entry.actor;
    vmudlog(BRF, "ACCTERR %s acct=%s char=%s%s: %s", source_name(source),
        displayable(entry.account), displayable(entry.character), by.c_str(),
        displayable(entry.reason));
}

std::vector<Entry> recent(std::size_t limit)
{
    std::vector<Entry> entries;
    if (limit == 0)
        return entries;

    entries.reserve(limit < g_entries.size() ? limit : g_entries.size());
    for (auto entry = g_entries.rbegin(); entry != g_entries.rend() && entries.size() < limit; ++entry)
        entries.push_back(*entry);
    return entries;
}

std::size_t size()
{
    return g_entries.size();
}

void clear()
{
    g_entries.clear();
}

} // namespace account_errors
