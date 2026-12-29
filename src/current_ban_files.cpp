#include "current_ban_files.h"

#include "db.h"
#include "utils.h"

#include <stdio.h>
#include <string.h>

extern char* ban_types[];

// Loads banned sites from BAN_FILE into out_bans, overwriting the pointer without
// freeing any existing entries.
// Bug: site names are stored with their original casing from BAN_FILE, while isbanned
// lowercases hostnames and uses case-sensitive strstr, so uppercase entries never match.
void CurrentBanFiles::load(ban_list_element*& out_bans)
{
    FILE* fl;
    int i, date;
    char site_name[BANNED_SITE_LENGTH + 1], ban_type[100];
    char name[MAX_NAME_LENGTH + 1];
    struct ban_list_element* next_node;

    out_bans = 0;

    if (!(fl = fopen(BAN_FILE, "r"))) {
        perror("Unable to open banfile");
        return;
    }

    while (fscanf(fl, " %s %s %d %s ", ban_type, site_name, &date, name) == 4) {
        CREATE(next_node, struct ban_list_element, 1);
        strncpy(next_node->site, site_name, BANNED_SITE_LENGTH);
        next_node->site[BANNED_SITE_LENGTH] = '\0';
        strncpy(next_node->name, name, MAX_NAME_LENGTH);
        next_node->name[MAX_NAME_LENGTH] = '\0';
        next_node->date = date;

        for (i = BAN_NOT; i <= BAN_ALL; i++)
            if (!strcmp(ban_type, ban_types[i]))
                next_node->type = i;

        next_node->next = out_bans;
        out_bans = next_node;
    }

    fclose(fl);
}

// Recursively writes ban list nodes from tail to head so load() (which prepends)
// preserves list order across reloads.
void _write_one_node(FILE* fp, const struct ban_list_element* node)
{
    if (node) {
        _write_one_node(fp, node->next);
        fprintf(fp, "%s %s %ld %s\n", ban_types[node->type],
            node->site, node->date, node->name);
    }
}

// Persists bans to BAN_FILE.
void CurrentBanFiles::save(const ban_list_element* bans)
{
    FILE* fl;

    if (!(fl = fopen(BAN_FILE, "w"))) {
        perror("write_ban_list");
        return;
    }

    _write_one_node(fl, bans);
    fclose(fl);
    return;
}
