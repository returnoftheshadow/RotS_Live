// color.h

#ifndef COLOR_H
#define COLOR_H

// Number of configurable color slots (COLOR_NARR through COLOR_MOB).
inline constexpr int MAX_COLOR_FIELDS = 16;

// Color slot indices into a character's colors[] and color_settings[] (0..MAX_COLOR_FIELDS - 1).
// Order matches the configurable entries at the front of color_fields[].
inline constexpr int COLOR_NARR = 0;
inline constexpr int COLOR_CHAT = 1;
inline constexpr int COLOR_YELL = 2;
inline constexpr int COLOR_TELL = 3;
inline constexpr int COLOR_SAY = 4;
inline constexpr int COLOR_ROOM = 5;
inline constexpr int COLOR_HIT = 6;
inline constexpr int COLOR_DAMG = 7;
inline constexpr int COLOR_CHAR = 8;
#define COLOR_OBJ 9
#define COLOR_ENMY 10
#define COLOR_DESC 11
#define COLOR_GTELL 12
#define COLOR_MAGIC 13
#define COLOR_WEATHER 14
#define COLOR_MOB 15

// ANSI-16 color indices into color_color[] and color_sequence[].
// CNRM (0) is terminal default/reset; 1..7 are standard colors; 8..14 are bold/bright variants.
inline constexpr int CNRM = 0;
inline constexpr int CRED = 1;
inline constexpr int CGRN = 2;
inline constexpr int CYEL = 3;
inline constexpr int CBLU = 4;
inline constexpr int CMAG = 5;
inline constexpr int CCYN = 6;
inline constexpr int CWHT = 7;
inline constexpr int CBRED = 8;
inline constexpr int CBGRN = 9;
inline constexpr int CBYEL = 10;
inline constexpr int CBBLU = 11;
#define CBMAG 12
#define CBCYN 13
#define CBWHT 14

// How a foreground or background color value is stored and rendered.
enum color_value_mode {
    // Inherit terminal default (or legacy colors[] entry for foreground).
    COLOR_VALUE_DEFAULT = 0,
    // Render using the 16-color palette index stored in color_value_data::ansi.
    COLOR_VALUE_ANSI16 = 1,
    // Render using the 24-bit RGB triplet stored in color_value_data::red/green/blue.
    COLOR_VALUE_TRUECOLOR = 2,
};

// One foreground or background color value for a color slot.
struct color_value_data {
    // Active representation; holds a color_value_mode enumerator.
    unsigned char mode = COLOR_VALUE_DEFAULT;
    // ANSI-16 index (CNRM..CBWHT); also stores the nearest ANSI-16 fallback in truecolor mode.
    unsigned char ansi = CNRM;
    // 8-bit red channel (0..255), used when mode is COLOR_VALUE_TRUECOLOR.
    unsigned char red = 0;
    // 8-bit green channel (0..255), used when mode is COLOR_VALUE_TRUECOLOR.
    unsigned char green = 0;
    // 8-bit blue channel (0..255), used when mode is COLOR_VALUE_TRUECOLOR.
    unsigned char blue = 0;
};

// Foreground and background color settings for one configurable color slot.
struct color_slot_data {
    // Foreground color applied to text rendered in this slot.
    color_value_data foreground;
    // Background color applied to text rendered in this slot.
    color_value_data background;
};

// Evaluates to 1 if `ch` has PRF_COLOR enabled, or 0 otherwise.
#define clr(ch) (PRF_FLAGGED((ch), PRF_COLOR) ? 1 : 0)

// Returns the rendered escape sequence for slot `col` on `ch`, or "" if color is off.
#define CC_USE(ch, col) \
    (clr(ch) ? get_color_sequence((ch), (col)) : "")
// Returns the ANSI reset sequence (`color_sequence[0]`) if `ch` has color on, or "".
#define CC_NORM(ch) \
    (clr((ch)) ? color_sequence[0] : "")
// Returns the fixed ANSI-16 escape sequence `color_sequence[col]` if `ch` has color on, or "".
#define CC_FIX(ch, col) \
    (clr((ch)) ? color_sequence[col] : "")

// ANSI-16 color names indexed by CNRM..CBWHT, terminated by "\n".
extern const char* color_color[];
// Configurable slot names (0..MAX_COLOR_FIELDS - 1) plus "off", "on", "default", ending in "\n".
extern const char* color_fields[];
// Foreground ANSI SGR escape sequences indexed by CNRM..CBWHT, terminated by "".
extern char* color_sequence[];

// Renders the combined foreground/background ANSI or truecolor escape sequence for slot `col`.
// Returns "" if `ch` or `ch->profs` is null, `col` is out of range, or the slot is default.
// Lifetime: points into an internal 8-slot static ring buffer (96 bytes each); valid until
// overwritten by 8 subsequent non-empty calls.
const char* get_color_sequence(const struct char_data*, int);
// Sets slot `col`'s foreground to 24-bit RGB and updates its ANSI fallback and legacy colors[col].
// No-op if `ch` or `ch->profs` is null or `col` is outside [0, MAX_COLOR_FIELDS).
void set_truecolor_foreground(const struct char_data*, int, int, int, int);
// Sets slot `col`'s background to 24-bit RGB and updates its nearest ANSI-16 fallback.
// No-op if `ch` or `ch->profs` is null or `col` is outside [0, MAX_COLOR_FIELDS).
void set_truecolor_background(const struct char_data*, int, int, int, int);
// Sets slot `col`'s background to ANSI-16 index `value` and zeroes its RGB fields.
// No-op if `ch` or `ch->profs` is null or `col` is outside [0, MAX_COLOR_FIELDS).
// Bug: casts `value` to unsigned char without validating that it is in [CNRM, CBWHT].
void set_ansi_background(const struct char_data*, int, int);
// Resets slot `col`'s background to COLOR_VALUE_DEFAULT.
// No-op if `ch` or `ch->profs` is null or `col` is outside [0, MAX_COLOR_FIELDS).
void clear_color_background(const struct char_data*, int);
// Resets slot `col`'s foreground to COLOR_VALUE_DEFAULT and clears legacy colors[col] to CNRM.
// No-op if `ch` or `ch->profs` is null or `col` is outside [0, MAX_COLOR_FIELDS).
void clear_color_foreground(const struct char_data*, int);
// Returns the ANSI-16 index (CNRM..CBWHT) nearest to (red, green, blue) in RGB Euclidean space.
int nearest_ansi_color(int red, int green, int blue);
// Enables PRF_COLOR on `ch` and resets all 16 foreground slots to RotS default ANSI-16 colors.
void set_colors_default(struct char_data*);
// Returns COLOR_MOB for NPCs and COLOR_CHAR for player characters (requires non-null target).
int char_color_slot(const struct char_data*);

#endif // COLOR_H
