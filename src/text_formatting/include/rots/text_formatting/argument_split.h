#ifndef ROTS_TEXT_FORMATTING_ARGUMENT_SPLIT_H
#define ROTS_TEXT_FORMATTING_ARGUMENT_SPLIT_H

#include <string>
#include <string_view>

// Results of classifying the all prefix.
inline constexpr int FIND_INDIV = 0; // One named target.
inline constexpr int FIND_ALL = 1; // All targets.
inline constexpr int FIND_ALLDOT = 2; // Every target matching a keyword.

// Removes the ordinal and dot of an "N.keyword" argument in place and returns N. Returns 1 when
// there is no dot, 0 when the text before the first dot is empty or not a number, and the
// largest int when the number is too large.
int get_number(char** in_out_name);
// Strip a lowercase "all." prefix in place and return the matching FIND_* value.
int find_all_dots(char* in_out_argument);
// Whether word is an ignored preposition or article, ignoring letter case.
bool is_fill_word(std::string_view word);
// Lowercase a writable word and return nonzero for an ignored preposition or article.
int fill_word(char* in_out_word);
// Removes the next word that is not a fill word from the front of in_out_text and returns it in
// lower case, by the rules of one_argument() below. What is left starts at the word's delimiter.
// Returns an empty word at the end of the text, for a word that opens with ', where only that quote
// is removed, and at a control character that is not whitespace, which stays. So stop at an empty
// word, not at the end of the text.
std::string take_next_word(std::string_view& in_out_text);

// Every output buffer below must hold the whole input and its terminator.

// Copies the next word that is not a fill_word() into out_word in lower case and returns the text
// after it, starting at its delimiter. A word that opens with ' gives an empty out_word and
// returns the text after that quote.
char* one_argument(char* argument, char* out_word);
// Copy two lowercase words including fill words, skipping spaces only.
void argument_split_2(const char* argument, char* out_first, char* out_second);
// Copy two lowercase non-fill words, skipping spaces only.
void argument_interpreter(const char* argument, char* out_first, char* out_second);
// Copies the first word, or the text of a single-quoted phrase, into out_first with its case kept,
// and the rest, without leading space, into out_rest. An unterminated quote runs to the end.
// out_rest may overlap text.
void half_chop(const char* text, char* out_first, char* out_rest);

#endif
