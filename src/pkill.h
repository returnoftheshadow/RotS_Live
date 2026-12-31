#ifndef __PKILL_H__
#define __PKILL_H__

// Single player-kill record. Read and written raw as the PKILL_FILE record; changing a field's
// type or order changes the binary file format. On disk, killer and victim store player idnums;
// in memory they are mapped to player_table indices (or negative unindexed/cleared sentinels).
// History: history/pkill.md#pkill-struct-binary-layout
typedef struct {
    // Unix timestamp of the kill (stored as 32-bit int in the binary pkill file).
    int kill_time;
    // Killer's player_table index in memory (negative if unindexed/cleared); idnum on disk.
    int killer;
    // Victim's player_table index in memory (negative if unindexed/cleared); idnum on disk.
    int victim;
    // Killer's effective level at the time of the kill.
    unsigned char killer_level;
    // Victim's effective level at the time of the kill.
    unsigned char victim_level;
    // Warpoints awarded to the killer.
    int killer_points;
    // Warpoints deducted from the victim (stored as a negative value).
    int victim_points;
} PKILL;

// Every recorded kill in memory, oldest first, and their number. For the code that stores kills;
// other callers use pkill_get_all().
extern PKILL* pkill_tab;
extern int pkill_tab_len;

// Makes room for n more records at the end of pkill_tab, and raises pkill_tab_len by n.
void __pkill_extend_tab(int n);

// Copies every field of src into dest.
void pkill_copy(PKILL* dest, const PKILL* src);

// Returns 1 if the kill is too old to count, 0 otherwise. Logs the check.
int pkill_expired(const PKILL* p);

// Returns the idnum to store for a record's killer or victim, or -1 if the reference names nobody.
long pkill_reference_idnum(int reference);

// Loads the recorded kills, rebuilds player warpoints and rankings, and prunes expired records.
void boot_pkills();
// Records a player kill, updates rankings, and persists it for a mortal PC death.
void pkill_create(const struct char_data*);

// Clears in-memory pkill references to player_table index idx and removes it from rankings.
void pkill_unref_character_by_index(int idx);

// Returns the number of pkill records currently loaded in memory.
int pkill_get_total();

// Viewpoint flag for pkill_get_string(): formats as "<killer> killed <victim>".
inline constexpr int PKILL_STRING_KILLED = 0;
// Viewpoint flag for pkill_get_string(): formats as "<victim> was slain by <killer>".
inline constexpr int PKILL_STRING_SLAIN = 1;
// Formats a pkill record into a newly allocated string (caller must free()).
char* pkill_get_string(const PKILL*, int);

// Returns a borrowed pointer to pkill records from the last 24 hours and writes the count
// to *n (returns NULL and sets *n = 0 if none).
PKILL* pkill_get_new_kills(int*);

// Returns a borrowed pointer to all in-memory pkill records and writes the count to *n.
PKILL* pkill_get_all(int*);

// Returns total good-side fame.
int pkill_get_good_fame();
// Returns total evil-side fame.
int pkill_get_evil_fame();

// Snapshot of a ranked fame leader returned by pkill_get_leader_by_rank().
typedef struct {
    // Newly allocated capitalized player name (freed by pkill_free_leader()).
    char* name;
    // Index into player_table, or -1 for a dummy entry.
    int player_idx;
    // Zero-based rank within the side's ranking table, or PKILL_UNRANKED.
    int rank;
    // Displayed fame score.
    int fame;
    // Player race ID.
    int race;
    // Side code: 1 for good, 0 for evil.
    int side;
    // Non-zero (-1) when no leader exists at the requested rank (dummy entry).
    int invalid;
} LEADER;

// Sentinel rank value for characters not present in a ranking table.
inline constexpr int PKILL_UNRANKED = -1;
// Allocates a LEADER for zero-based rank on the side of race (always non-null; returns a
// dummy entry with invalid == -1 if none). Caller must free with pkill_free_leader().
LEADER* pkill_get_leader_by_rank(int, int);
// Frees a LEADER allocated by pkill_get_leader_by_rank().
void pkill_free_leader(LEADER*);

// Returns c's zero-based side rank (totalRank == false) or overall rank (totalRank == true),
// or PKILL_UNRANKED if out of range or unranked.
int pkill_get_rank_by_character(const struct char_data* c, bool totalRank);
// Returns player_table[idx]'s side or overall rank (see pkill_get_rank_by_character()).
int pkill_get_totalrank_by_character_id(int idx, bool totalRank);

#endif /* __PKILL_H__ */
