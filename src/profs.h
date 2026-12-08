/* profs.h */

#ifndef PROFS_H
#define PROFS_H

// Increments ch's profession level i, grants mage max mana, and rescales guardian followers.
void advance_level_prof(int i, struct char_data* ch);
// Rolls six stats whose raw sum is in [min, max], stores each as roll + 1 + race modifier
// (min 1) in profession-priority order, recalculates derived abilities, and resets tmpabilities.
void roll_abilities(struct char_data* ch, int min, int max);
// Applies level-up side effects (messages, immortal setup, exploits, level-6 rerolls, stat
// increase check, milestone prompts, practice update, and character save).
void advance_level(struct char_data* ch);
// Appends length '*' characters to buf (caller must ensure length <= 80 and buf has room).
void draw_line(char* buf, int length);
// Formats ch's four profession coefficient percentages as an ASCII bar chart into buf.
// No length clamp on GET_PROF_COOF / 20: fits buf2[80] only while prof_coof stays in 0..170.
void draw_coofs(char* buf, const struct char_data* ch);

#endif /* PROFS_H */
