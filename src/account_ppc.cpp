#include "account_ppc.h"

#include "account_management.h"
#include "color.h"
#include "structs.h"
#include "utils.h"

#include <cstring>

extern struct descriptor_data* descriptor_list;

namespace {

// Safe name lookup for log lines on half-initialized characters during login.
const char* ppc_log_name(const struct char_data* ch)
{
    if (ch == nullptr || IS_NPC(ch) || ch->player.name == nullptr || *ch->player.name == '\0')
        return "an unnamed character";
    return ch->player.name;
}

// Returns the normalized account name on `ch`'s descriptor, or empty for NPCs or unattached
// characters. Blocking NPCs prevents switched immortals from touching shared mob_proto profs.
std::string playing_account_name(const struct char_data* ch)
{
    if (ch == nullptr || IS_NPC(ch) || ch->desc == nullptr || *ch->desc->account_name == '\0')
        return std::string();
    return account::normalize_account_name(ch->desc->account_name);
}

// Returns the non-NPC sibling character attached to `descriptor` for `account_name`, or nullptr.
// Callers check `descriptor->connected` because propagation and login sibling-lookup filter
// different connection states.
struct char_data* account_sibling_on_descriptor(const struct descriptor_data* descriptor,
    const std::string& account_name, const struct char_data* ch)
{
    if (descriptor == nullptr || ch == nullptr || descriptor == ch->desc)
        return nullptr;

    char_data* other = descriptor->character;
    if (other == nullptr || other == ch || IS_NPC(other) || other->desc != descriptor)
        return nullptr;
    if (account::normalize_account_name(descriptor->account_name) != account_name)
        return nullptr;
    return other;
}

} // namespace

account::AccountPreferences ppc_read_from_character(const struct char_data* ch)
{
    account::AccountPreferences preferences;
    if (ch == nullptr || ch->profs == nullptr)
        return preferences;

    preferences.present = true;
    preferences.preference_flags = PRF_FLAGS(ch) & PPC_PRF_MASK;
    std::memcpy(preferences.colors, ch->profs->colors, sizeof(preferences.colors));
    std::memcpy(preferences.color_settings, ch->profs->color_settings, sizeof(preferences.color_settings));
    return preferences;
}

void ppc_write_to_character(const account::AccountPreferences& preferences, struct char_data* ch)
{
    if (!preferences.present || ch == nullptr || ch->profs == nullptr)
        return;

    PRF_FLAGS(ch) = (PRF_FLAGS(ch) & ~PPC_PRF_MASK) | (preferences.preference_flags & PPC_PRF_MASK);
    std::memcpy(ch->profs->colors, preferences.colors, sizeof(preferences.colors));
    std::memcpy(ch->profs->color_settings, preferences.color_settings, sizeof(preferences.color_settings));
}

bool ppc_equal(const account::AccountPreferences& left, const account::AccountPreferences& right)
{
    if ((left.preference_flags & PPC_PRF_MASK) != (right.preference_flags & PPC_PRF_MASK))
        return false;
    if (std::memcmp(left.colors, right.colors, sizeof(left.colors)) != 0)
        return false;
    return std::memcmp(left.color_settings, right.color_settings, sizeof(left.color_settings)) == 0;
}

namespace {

// Applies or seeds stored PPC from disk and sets `ch->ppc_account_loaded` only when reconciled.
void apply_account_file_to_character(const std::string& root_directory,
    const char* account_name, struct char_data* ch)
{
    account::AccountData account;
    std::string error_message;
    if (!account::read_account_file(root_directory, account_name, &account, &error_message)) {
        vmudlog(NRM, "ppc: could not read account %s to apply preferences: %s",
            account_name, error_message.c_str());
        return;
    }

    if (account.preferences.present) {
        ppc_write_to_character(account.preferences, ch);
        ch->ppc_account_loaded = true;
        return;
    }

    // Do not seed an established account from a fresh level-0 alt's untouched defaults; a new
    // account's first character (size <= 1) is allowed to seed.
    if (GET_LEVEL(ch) == 0 && account.characters.size() > 1)
        return;

    account.preferences = ppc_read_from_character(ch);
    if (!account.preferences.present)
        return;
    if (!account::write_account_file(root_directory, account, &error_message)) {
        vmudlog(NRM, "ppc: could not seed preferences for account %s: %s",
            account_name, error_message.c_str());
        return;
    }

    // Log the one-time seed so colour inheritance changes remain traceable.
    vmudlog(NRM, "ppc: seeded account %s preferences from %s", account_name, ppc_log_name(ch));

    // Reconciled; failed reads/writes and refused level-0 seeds above leave the flag false.
    ch->ppc_account_loaded = true;
}

} // namespace

void ppc_apply_account_to_character_in(const std::string& root_directory,
    const char* account_name, struct char_data* ch)
{
    if (account_name == nullptr || *account_name == '\0' || ch == nullptr || ch->profs == nullptr)
        return;

    apply_account_file_to_character(root_directory, account_name, ch);

    // If reconciled, prefer a playing sibling's in-memory PPC because the account file may lag
    // by up to one autosave. Skipped when unreconciled so unreadable accounts keep local settings.
    if (ch->ppc_account_loaded)
        ppc_prefer_playing_sibling(ch);
}

void ppc_apply_account_to_character(const char* account_name, struct char_data* ch)
{
    ppc_apply_account_to_character_in(".", account_name, ch);
}

bool ppc_store_character_to_account_in(const std::string& root_directory,
    const std::string& account_name, const struct char_data* ch)
{
    if (account_name.empty() || ch == nullptr || ch->profs == nullptr)
        return false;

    // Enforce the reconciliation invariant here so every save_char() caller is protected.
    if (!ch->ppc_account_loaded)
        return false;

    const account::AccountPreferences current = ppc_read_from_character(ch);
    if (!current.present)
        return false;

    account::AccountData account;
    std::string error_message;
    if (!account::read_account_file(root_directory, account_name, &account, &error_message)) {
        vmudlog(NRM, "ppc: could not read account %s to store preferences: %s",
            account_name.c_str(), error_message.c_str());
        return false;
    }

    if (account.preferences.present) {
        if (ppc_equal(account.preferences, current))
            return false;
    } else {
        // Mirror the login-time level-0 guard so autosave cannot seed from a fresh alt.
        if (GET_LEVEL(ch) == 0 && account.characters.size() > 1)
            return false;
    }

    account.preferences = current;
    if (!account::write_account_file(root_directory, account, &error_message)) {
        vmudlog(NRM, "ppc: could not store preferences for account %s: %s",
            account_name.c_str(), error_message.c_str());
        return false;
    }
    return true;
}

void ppc_store_character_to_account(const std::string& account_name, const struct char_data* ch)
{
    ppc_store_character_to_account_in(".", account_name, ch);
}

void ppc_copy_between_characters(const struct char_data* source, struct char_data* destination)
{
    if (source == nullptr || destination == nullptr || source == destination)
        return;

    // Prevent an unreconciled source from laundering its PPC into a reconciled sibling.
    if (!source->ppc_account_loaded)
        return;

    ppc_write_to_character(ppc_read_from_character(source), destination);
}

void ppc_propagate_from(const struct char_data* ch)
{
    const std::string account_name = playing_account_name(ch);
    if (account_name.empty())
        return;

    // Skip the descriptor walk when `ch` cannot be a copy source.
    if (!ch->ppc_account_loaded)
        return;

    for (descriptor_data* descriptor = descriptor_list; descriptor; descriptor = descriptor->next) {
        // Include CON_LINKLS because shutdown saves linkless characters with attached descriptors;
        // updating them prevents a stale linkless copy from overwriting recent changes on reboot.
        if (descriptor->connected != CON_PLYNG && descriptor->connected != CON_LINKLS)
            continue;
        char_data* other = account_sibling_on_descriptor(descriptor, account_name, ch);
        if (other == nullptr)
            continue;

        ppc_copy_between_characters(ch, other);
    }
}

struct char_data* ppc_find_playing_sibling(const struct char_data* ch)
{
    const std::string account_name = playing_account_name(ch);
    if (account_name.empty())
        return nullptr;

    for (descriptor_data* descriptor = descriptor_list; descriptor; descriptor = descriptor->next) {
        // CON_PLYNG only: linkless bodies flushed on disconnect and can lag the account file,
        // whereas a playing sibling holds live updates in memory.
        if (descriptor->connected != CON_PLYNG)
            continue;
        char_data* other = account_sibling_on_descriptor(descriptor, account_name, ch);
        if (other == nullptr)
            continue;

        // Only a reconciled sibling holds authoritative account PPC.
        if (!other->ppc_account_loaded)
            continue;
        return other;
    }
    return nullptr;
}

void ppc_prefer_playing_sibling(struct char_data* ch)
{
    // Leave ch->ppc_account_loaded unchanged; reconciliation is governed by the account file.
    char_data* sibling = ppc_find_playing_sibling(ch);
    if (sibling == nullptr)
        return;

    ppc_copy_between_characters(sibling, ch);

    // Log sibling adoption so session-start overrides of disk PPC remain visible.
    vmudlog(NRM, "ppc: %s adopted the preferences of its playing sibling %s",
        ppc_log_name(ch), ppc_log_name(sibling));
}

bool ppc_account_has_preferences_in(const std::string& root_directory, const char* account_name)
{
    if (account_name == nullptr || *account_name == '\0')
        return false;

    account::AccountData account;
    if (!account::read_account_file(root_directory, account_name, &account, nullptr))
        return false;
    return account.preferences.present;
}

bool ppc_account_has_preferences(const char* account_name)
{
    return ppc_account_has_preferences_in(".", account_name);
}
