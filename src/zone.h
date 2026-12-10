/* zone.h */

#ifndef ZONE_H
#define ZONE_H

#include <stdio.h>

struct owner_list {
    int owner; /* one of the owners of zone/object */
    struct owner_list* next; /* next owner */
};

/* zone definition structure. for the 'zone-table'   */
struct zone_data {
    char* name; // Name of this zone.
    char* description; // Zone description text loaded from the .zon file.
    char* map; // Zone map text loaded from the .zon file.
    int lifespan; // Minutes between resets.
    int age; // Minutes elapsed since last reset.
    int top; // Highest room vnum belonging to this zone.
    int x, y; // Map coordinates for this zone.
    char symbol; // Map symbol for this zone.
    int level; // Suggested zone level loaded from the .zon file.
    int cmds_disabled; /* commands turned off by renum_zone_one due to bad vnums */
    int white_power, dark_power, magi_power; /* power of races present */
    struct extra_descr_data* zone_short_description; /* summary of a zone */
    struct extra_descr_data* zone_description; /* zone description */
    struct extra_descr_data* zone_map; /* for zone map   */

    int min_level_look; // Minimum level required to inspect zone map/details.
    struct owner_list* owners; // Linked list of builder player IDs (0-terminated).

    int reset_mode; /* conditions for reset (see below)   */
    int number; /* virtual number of this zone	  */
    int cmdno; /* Number of zone commands */
    struct reset_com* cmd; /* command table for reset	          */
    /*
     *  Reset mode:
     *  0: Don't reset, and don't update age
     *  1: Reset if no PC's are located in zone
     *  2: Just reset
     */
};

// Updates zone ages and resets zones that are due.
void zone_update(void);

// Loads the next zone definition and its reset commands from an open zone file into zone_table.
void load_zones(FILE*);

// Converts virtual numbers in all loaded zones to real table indices.
void renum_zone_table(void);

// Converts virtual numbers in one zone's reset commands to real table indices, reporting
// unresolved references to the log and to `to` if non-null.
void renum_zone_one(int, const struct char_data* to = 0);

// Runs one zone's reset commands and resets its age to 0.
void reset_zone(int);

// Reports a failure caused by the zone command reset_zone() is running, naming the zone and
// command number. Returns false when no zone command is running so callers reached from
// elsewhere can fall back to their own message.
bool report_zone_cmd_failure(const char* what);

// Reports a negative room index lookup during the active zone command, or returns false if
// no zone command is running.
bool report_zone_negative_room(void);

// Global array of loaded zones (indices 0..top_of_zone_table).
extern struct zone_data* zone_table;
// Highest valid index in zone_table.
extern int top_of_zone_table;

#endif /* ZONE_H */
