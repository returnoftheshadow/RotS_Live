#ifndef ACCOUNT_PPC_H
#define ACCOUNT_PPC_H

#include "account_management_types.h"

#include <string>

struct char_data;

// Player Preferred Config (PPC): account-owned display and audio settings mirrored onto each
// character at runtime. Every flag operation is masked with PPC_PRF_MASK.
//
// Reconciliation invariant: a character cannot write its PPC to the account or copy its PPC to
// another character until ppc_apply_account_to_character_in() has set
// char_data::ppc_account_loaded.

// Snapshots `ch`'s masked PPC flags and color tables.
// Returns `present = false` when `ch` or `ch->profs` is null.
account::AccountPreferences ppc_read_from_character(const struct char_data* ch);

// Writes `preferences` onto `ch`, leaving non-PPC preference bits untouched.
// No-op when `preferences.present` is false or `ch` / `ch->profs` is null.
void ppc_write_to_character(const account::AccountPreferences& preferences, struct char_data* ch);

// Returns true when masked PPC flags and both color arrays match (ignores `present`).
bool ppc_equal(const account::AccountPreferences& left, const account::AccountPreferences& right);

// Applies the account's stored PPC to `ch` at login under storage root ".".
// - If the account has no stored PPC yet, seeds it from `ch` (unless `ch` is level 0 on an
//   account that already has other linked characters).
// - Sets `ch->ppc_account_loaded` on success and then adopts any playing sibling's live PPC via
//   ppc_prefer_playing_sibling().
// - Never blocks login: null/empty arguments (or null `ch->profs`) are no-ops; read and write
//   failures are logged and ignored.
void ppc_apply_account_to_character(const char* account_name, struct char_data* ch);

// Same as ppc_apply_account_to_character(), reading and writing under `root_directory`.
void ppc_apply_account_to_character_in(const std::string& root_directory,
    const char* account_name, struct char_data* ch);

// Writes `ch`'s PPC to the account under `root_directory` if it differs from the stored copy.
// The compare matters: every account write flushes the entire account_cache, and this runs on
// every save.
// - Requires `ch->ppc_account_loaded`, non-empty `account_name`, and non-null `ch` / `ch->profs`.
// - Refuses to seed an empty account from a level-0 character when other characters are linked.
// - Returns true only when the account file was actually written.
bool ppc_store_character_to_account_in(const std::string& root_directory,
    const std::string& account_name, const struct char_data* ch);

// Same as ppc_store_character_to_account_in(), using storage root ".".
void ppc_store_character_to_account(const std::string& account_name, const struct char_data* ch);

// Copies masked PPC from `source` to `destination`.
// No-op when either pointer is null, `source == destination`, or `!source->ppc_account_loaded`.
void ppc_copy_between_characters(const struct char_data* source, struct char_data* destination);

// Pushes `ch`'s PPC to every other playing or linkless (`CON_PLYNG` / `CON_LINKLS`) character on
// the same account. No-op for NPCs, characters without an account descriptor, or unreconciled
// characters (`!ch->ppc_account_loaded`). Must be called after any command that changes a PPC
// value; otherwise another online character's next save writes its stale copy back to the
// account.
void ppc_propagate_from(const struct char_data* ch);

// Returns another `CON_PLYNG` non-NPC character on `ch`'s account with `ppc_account_loaded` set,
// or nullptr if none is online.
struct char_data* ppc_find_playing_sibling(const struct char_data* ch);

// Adopts an online playing sibling's in-memory PPC into `ch` when ppc_find_playing_sibling()
// finds one, without modifying `ch->ppc_account_loaded`.
void ppc_prefer_playing_sibling(struct char_data* ch);

// Returns true when `account_name` under storage root "." already has stored PPC.
// Returns false for null/empty names or unknown/unreadable accounts.
bool ppc_account_has_preferences(const char* account_name);

// Same as ppc_account_has_preferences(), reading under `root_directory`.
bool ppc_account_has_preferences_in(const std::string& root_directory, const char* account_name);

#endif // ACCOUNT_PPC_H
