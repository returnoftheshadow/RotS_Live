/* ************************************************************************
*   File: config.c                                      Part of CircleMUD *

*  Usage: Configuration of various aspects of CircleMUD operation         *

*                                                                         *

*  All rights reserved.  See license.doc for complete information.        *

*                                                                         *

*  Copyright (C) 1993 by the Trustees of the Johns Hopkins University     *

*  CircleMUD is based on DikuMUD, Copyright (C) 1990, 1991.               *

************************************************************************ */

#include <stdio.h>

#include "platdef.h"
#include "structs.h"

#define TRUE 1
#define YES 1
#define FALSE 0
#define NO 0

/* GAME PLAY OPTIONS */
/* number of tics (usually 75 seconds) before PC/NPC corpses decompose */
int max_npc_corpse_time = 10;
int max_pc_corpse_time = 45;
int LOOT_DECAY_TIME = 5;
int average_mob_life = 40;

sh_int screen_width = 79; /* for line wrapping, if turned on */

/* RENT/CRASHSAVE OPTIONS */
// Interval in seconds between crash-saves of connected players.
// Passed through autosave_interval_pulses() with a 15-second floor.
int autosave_time = 30;

/* ROOM NUMBERS */

/* virtual number of room that retired players should enter at */
int retirement_home_room = 1151;

/* virtual number of room that immorts should enter at by default */
int immort_start_room = 1101;

/* virtual number of room that frozen players should enter at */
int frozen_start_room = 1110;

const char* NOEFFECT = "Nothing seems to happen.\r\n";

/* GAME OPERATION OPTIONS */

/* default directory to use as data directory */
char* DFLT_DIR = "lib";

// When YES, skip reverse-DNS lookups (rots_net::resolve_host_name) on login
// and use numeric IPs instead. Toggleable in-game via the SLOWNS command.
// History: history/config.md#nameserver-is-slow-rationale
int nameserver_is_slow = YES;

char* MENU = "\n\r"
             "Welcome to Arda!\n\r"
             "0) Exit from the MUD.\n\r"
             "1) Enter the game.\n\r"
             "3) Read the background story.\n\r"
             "4) Change password.\n\r"
             "5) Delete this character.\n\r"
             "6) View class powers.\n\r"
             "\n\r"
             "   Make your choice: ";

char* GREETINGS = "\n\r"
                  "\n\r"
                  "                               Welcome to\n\r"
                  "                          RETURN OF THE SHADOW\n\r"
                  "                        or  ARDA: The Fourth Age\n\r"
                  "\n\r"
                  "                         Based on CircleMud \n\r"
                  "                       Original concept and code by:\n\r"
                  "                  Hans Henrik Staerfeldt, Katja Nyboe,\n\r"
                  "           Tom Madsen, Michael Seifert, and Sebastian Hammer\n\r"
                  "       Currently maintained by Maga, Lowtheim, Drelidan, and others\n\r\n\r"
                  "                       Webpage: http://www.rotsmud.org\n\r"
                  "          Log in with your account email address at the prompt.\n\r"
                  "\n\r";

char* WELC_MESSG = "\n\r"
                   "Here we go..."
                   "\n\r";

char* START_MESSG = "Welcome.  This is your new MUD character.\n\r"
                    "Don't forget to role play!\n\r";

/* AUTOWIZ OPTIONS */

// Lowest immortal level shown on the wizlist; lower immortals appear on the immlist.
int min_wizlist_lev = LEVEL_GOD;

int mobile_master_idnum = 51566; // Raziel
int object_master_idnum = 1293; // Erika
int object_master2_idnum = 35795; // Incanus
