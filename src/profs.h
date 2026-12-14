/* profs.h */

#ifndef PROFS_H
#define PROFS_H

// Advances ch by one level in profession i and applies any profession-specific level gains.
void advance_level_prof(int i, struct char_data* ch);
// Rolls and assigns ch's six base abilities with a raw sum in [min, max], then recalculates
// derived abilities.
void roll_abilities(struct char_data* ch, int min, int max);
// Applies all level-up updates and side effects for ch at their current level.
void advance_level(struct char_data* ch);
// Appends length '*' characters to buf (caller must ensure length <= 80 and buf has room).
void draw_line(char* buf, int length);
// Formats ch's four profession coefficient percentages as an ASCII bar chart into buf.
void draw_coofs(char* buf, const struct char_data* ch);

#endif /* PROFS_H */
