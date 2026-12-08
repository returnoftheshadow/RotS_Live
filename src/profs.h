/* profs.h */

#ifndef PROFS_H
#define PROFS_H

// Increments ch's profession level i, grants mage max mana, and rescales guardian followers.
void advance_level_prof(int i, struct char_data* ch);
// Rolls base ability scores summing in [min, max] ordered by profession priority, recalculates
// derived abilities, and resets tmpabilities to abilities.
void roll_abilities(struct char_data* ch, int min, int max);
// Applies level-up side effects (messages, immortal setup, exploits, level-6 rerolls, stat
// increase check, milestone prompts, practice update, and character save).
void advance_level(struct char_data* ch);
// Appends length '*' characters to buf (caller must ensure length <= 80 and buf has room).
void draw_line(char* buf, int length);
// Formats ch's four profession coefficient percentages as an ASCII bar chart into buf.
// Bug: formats each row into char buf2[80] with no length clamp on GET_PROF_COOF / 20.
void draw_coofs(char* buf, const struct char_data* ch);

#endif /* PROFS_H */
