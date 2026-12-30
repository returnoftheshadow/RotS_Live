#ifndef OBJ2HTML_H
#define OBJ2HTML_H

struct obj_data;

// Describes one HTML output table (or parent category with subtypes) in obj2html.
struct obj2html_type {
    char* title; // HTML heading displayed above the table.
    char** keywords; // Null-terminated command keywords selecting this type.
    unsigned long typemask; // Bitmask matched against get_typemask(obj) for membership.
    unsigned long (*get_typemask)(struct obj_data*); // Extracts the comparable bitmask from obj.
    struct obj2html_type* subtypes; // Optional null-terminated child table array, or nullptr.
    struct obj_data** to_output; // Runtime array of matched objects to emit (owned, freed).
    int num_to_output; // Runtime count of entries in to_output.
    unsigned long valid_types; // Runtime bitmask set by check_keywords() when selected.
};

/* The top-level types; [ITEM_x - 1] is type ITEM_x. */
extern struct obj2html_type obj2html_types[];

/* Clears the run-time selection and output lists. */
void obj2html_clear(struct obj2html_type* list);

/* Marks every type or subtype with keyword arg; returns how many matched. */
int check_keywords(struct obj2html_type* list, const char* arg);

/* Whether list[i] is taken by the keywords given (see obj2html.cpp). */
int obj2html_taken(const struct obj2html_type* list, int i);

#endif
