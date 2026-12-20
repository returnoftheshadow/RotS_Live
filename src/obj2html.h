#ifndef OBJ2HTML_H
#define OBJ2HTML_H

struct char_data;
struct obj_data;
struct waiting_type;

// In-game immortal command (LEVEL_GRGOD) writing the HTML object catalog to ../www/objects.html.
void do_obj2html(struct char_data* ch, char* argument, struct waiting_type* waitl, int cmd,
    int subcmd);

#endif
