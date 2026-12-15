#pragma once

// Results of classifying the all prefix.
inline constexpr int FIND_INDIV = 0; // One named target.
inline constexpr int FIND_ALL = 1; // All targets.
inline constexpr int FIND_ALLDOT = 2; // Every target matching a keyword.

// Strip the first ordinal prefix in place. Return one if absent, zero if invalid.
int get_number(char** name);
// Strip a lowercase "all." prefix in place and return the matching FIND_* value.
int find_all_dots(char* argument);
// Lowercase a writable word and return nonzero for an ignored preposition or article.
int fill_word(char* argument);
// Copy the next non-fill word in lowercase, returning the original delimiter.
// Output buffers for splitting must hold the input including its terminator.
char* one_argument(char* argument, char* out_word);
// Copy two lowercase words including fill words, skipping spaces only.
void argument_split_2(const char* argument, char* out_first, char* out_second);
// Copy two lowercase non-fill words, skipping spaces only.
void argument_interpreter(const char* argument, char* out_first, char* out_second);
// Split off a case-preserving word or single-quoted phrase and skip leading space on the remainder.
void half_chop(const char* text, char* out_first, char* out_rest);
