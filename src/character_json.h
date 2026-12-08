#ifndef CHARACTER_JSON_H
#define CHARACTER_JSON_H

#include "color.h"
#include "json_utils.h"
#include "structs.h"

#include <array>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace character_json {

// Current schema version written and accepted by character JSON serialization.
static constexpr int CHARACTER_JSON_SCHEMA_VERSION = 1;

// Persisted progression state for one profession (mirrors char_prof_data slots).
struct ProfessionData {
    int level = 0; // profession level (prof_level, int in store)
    int points = 0; // legacy alias of coeff (prof_coof); must match coeff if both non-zero
    int coeff = 0; // profession coefficient (prof_coof)
    long experience = 0; // accumulated profession experience (prof_exp)
};

// Core character attributes and resource pools (mirrors char_ability_data).
struct AbilityData {
    int str = 0; // strength (signed char range in store)
    int lea = 0; // learning (signed char range in store)
    int intel = 0; // intelligence (signed char range in store)
    int wil = 0; // willpower (signed char range in store)
    int dex = 0; // dexterity (signed char range in store)
    int con = 0; // constitution (signed char range in store)
    int hit = 0; // hit points (int in store)
    int mana = 0; // mana points (sh_int range in store)
    int move = 0; // movement points (sh_int range in store)
};

// Combat bonuses, currencies, and regeneration stats (mirrors char_point_data).
struct PointData {
    std::vector<int> bodypart_hit; // per-bodypart hit values (MAX_BODYPARTS ubyte entries)
    int gold = 0; // carried gold
    int experience = 0; // total experience (points.exp)
    int spirit = 0; // spirit resource pool (points.spirit, int in store)
    int mana_regen = 0; // mana regeneration rate (points.mana_regen, int in store)
    int health_regen = 0; // health regeneration rate (points.health_regen, int in store)
    int move_regen = 0; // movement regeneration rate (points.move_regen, int in store)
    int ob = 0; // offensive bonus (points.OB, sh_int range)
    int damage = 0; // damage bonus (sh_int range)
    int energy_regen = 0; // energy regeneration (points.ENE_regen, sh_int range)
    int parry = 0; // parry bonus (sh_int range)
    int dodge = 0; // dodge bonus (sh_int range)
    int encumbrance = 0; // carry encumbrance (points.encumb, sh_int range)
    int willpower = 0; // willpower bonus (sh_int range)
    int spell_pen = 0; // spell penetration bonus (sh_int range)
    int spell_power = 0; // spell power bonus (sh_int range)
};

// Character hunger, thirst, and intoxication values (specials2.conditions[0..2]).
struct ConditionData {
    int drunk = 0; // intoxication level (conditions[0])
    int full = 0; // fullness level (conditions[1])
    int thirst = 0; // thirst level (conditions[2])
};

// Persisted character timestamps and cumulative play time.
struct TimerData {
    long birth = 0; // character creation Unix timestamp
    long last_logon = 0; // last logon Unix timestamp
    int played_seconds = 0; // cumulative played duration in seconds
    int retired_on = 0; // retirement timestamp/marker (specials2.retiredon)
};

// One foreground or background color specification (mirrors color_value_data).
struct ColorValueData {
    int mode = COLOR_VALUE_DEFAULT; // COLOR_VALUE_DEFAULT, _ANSI16, or _TRUECOLOR
    int value = CNRM; // ANSI-16 color index (CNRM..CBWHT); fallback for truecolor
    int red = 0; // 8-bit red channel (truecolor only)
    int green = 0; // 8-bit green channel (truecolor only)
    int blue = 0; // 8-bit blue channel (truecolor only)
};

// Foreground and background color pair for a single color slot.
struct ColorSettingData {
    ColorValueData foreground; // text foreground specification for this slot
    ColorValueData background; // text background specification for this slot
};

// One active character affect entry (mirrors affected_type).
struct AffectData {
    int type = 0; // skill/spell ID (0..MAX_SKILLS-1 when valid; sh_int range)
    int duration = 0; // remaining duration ticks
    int time_phase = 0; // sub-tick timing phase (byte range)
    int modifier = 0; // signed attribute modifier (sh_int range)
    int location = 0; // APPLY_* target attribute (sh_int range)
    long bitvector = 0; // raw AFF_* bitmask (read from store; JSON uses flags)
    int counter = 0; // affect counter (sh_int range)
    int effect_modifier = 0; // secondary effect modifier
    std::vector<std::string> flags; // JSON flag names corresponding to bitvector
};

// Full JSON-serializable representation of a char_file_u character record.
struct CharacterData {
    int schema_version = CHARACTER_JSON_SCHEMA_VERSION; // must equal CHARACTER_JSON_SCHEMA_VERSION
    std::string character_name; // character name (max MAX_NAME_LENGTH, no NUL)
    std::string title; // display title (fits char_file_u::title, no NUL)
    std::string description; // long description (fits char_file_u::description, no NUL)

    long idnum = 0; // unique character ID (specials2.idnum)
    int race = 0; // race code (byte range)
    int sex = 0; // sex code (byte range)
    int bodytype = 0; // body type code (byte range)
    int language = 0; // active spoken language index (byte range)
    int hometown = 0; // hometown ID (sh_int range)
    int weight = 0; // body weight in 1/100 lb (int in store)
    int height = 0; // body height in cm (int in store)
    int level = 0; // overall character level (byte range in store)
    int alignment = 0; // moral alignment (-1000..1000, int in store)
    int load_room = 0; // saved load room vnum
    int spells_to_learn = 0; // remaining practice/spell slots
    int wimp_level = 0; // auto-flee HP threshold
    int freeze_level = 0; // immortal freeze level (byte range)
    int raw_perception = 0; // base perception value
    int perception = 0; // current perception value
    int mini_level = 0; // current mini-level counter
    int max_mini_level = 0; // highest mini-level reached
    int morale = 0; // combat morale rating (specials2.morale, int in store)
    int owner = 0; // owning player/account ID field (specials2.owner)
    int rerolls = 0; // stat rerolls used so far (ubyte; 41 is the cap)
    int leg_encumbrance = 0; // leg encumbrance value (specials2.leg_encumb)
    int rp_flag = 0; // roleplay flag value (specials2.rp_flag)
    long will_teach = 0; // teaching permission bitmask/value
    int tactics = 3; // combat tactics stance (TACTICS_DEFENSIVE..TACTICS_BERSERK)
    int shooting = 2; // archery speed stance (SHOOTING_SLOW..SHOOTING_FAST)
    int casting = 2; // spellcasting speed stance (CASTING_SLOW..CASTING_FAST)
    bool two_handed = false; // true when wielding weapons two-handed (specials2.two_handed)
    int specialization = PLRSPEC_NONE; // player specialization (PLRSPEC_NONE..PS_Count-1)

    ProfessionData mage; // mage profession state (PROF_MAGE)
    ProfessionData mystic; // mystic profession state (PROF_CLERIC)
    ProfessionData ranger; // ranger profession state (PROF_RANGER)
    ProfessionData warrior; // warrior profession state (PROF_WARRIOR)

    AbilityData temporary_abilities; // current/temporary abilities (tmpabilities)
    AbilityData rolled_abilities; // base rolled abilities (constabilities)
    PointData points; // combat stats, gold, experience, and regen
    ConditionData conditions; // drunk, full, and thirst counters
    TimerData timers; // birth, last logon, played time, retirement
    long color_mask = 0; // legacy color enable bitmask (profs.color_mask)
    std::vector<int> colors; // legacy ANSI-16 color array (MAX_COLOR_FIELDS)
    std::vector<ColorSettingData> color_settings; // per-slot fg/bg settings (MAX_COLOR_FIELDS)
    std::vector<int> talks; // language proficiency array (MAX_TOUNGE byte entries)
    std::vector<int> skills; // skill proficiency array (MAX_SKILLS ubyte entries)

    std::vector<std::string> player_flags; // encoded specials2.act flag names
    std::vector<std::string> preference_flags; // encoded specials2.pref flag names
    std::vector<std::string> affected_flags; // union of active affect flag names
    std::vector<std::string> hide_flags; // encoded specials2.hide_flags names
    std::vector<AffectData> affects; // active character affects (up to MAX_AFFECT)
};

// Converts a binary char_file_u record into CharacterData.
// Normalizes tactics/shooting/casting stances and computes affected_flags from active affects.
CharacterData character_data_from_store(const char_file_u& stored_character);

// Validates json_character and writes it into a zero-initialized *stored_character.
// - Masks off transient PLR_CRASH on load.
// - Returns false and sets error_message (if non-null) on null output, invalid flags, out-of-range
//   values, or affected_flags mismatch; clears *error_message on success.
// - Skips and logs affects with type outside 0..MAX_SKILLS-1 while still counting their flags.
bool apply_character_data_to_store(const CharacterData& json_character, char_file_u* stored_character, std::string* error_message = nullptr);

// Formats character as pretty-printed JSON (sparse for non-default colors and non-zero
// talks/skills).
std::string serialize_character_to_json(const CharacterData& character);

// Parses character JSON into *character and validates required sections, schema version, scalar
// ranges, collection sizes, and flag names; clears *error_message on success.
bool deserialize_character_from_json(const std::string& json, CharacterData* character, std::string* error_message = nullptr);

// Benchmark variants of serialize_character_to_json / deserialize_character_from_json with
// identical JSON output and validation semantics (see character_json.cpp for implementation).
std::string serialize_character_to_json_v2a(const CharacterData& character);
std::string serialize_character_to_json_v2b(const CharacterData& character);
bool deserialize_character_from_json_v2a(const std::string& json, CharacterData* character, std::string* error_message = nullptr);
bool deserialize_character_from_json_v2b(const std::string& json, CharacterData* character, std::string* error_message = nullptr);

// Two or more entries in a name-keyed table (skill, talk, or color) that map to the same JSON key.
// Used at boot and before saves to catch collisions that would emit duplicate JSON keys.
struct NamedKeyCollision {
    std::string table; // "skill", "talk" or "color"
    std::string key; // the JSON key the entries share
    std::vector<int> indices; // the slots sharing it, ascending
    // True when duplicate keys reject the file on load (skills/talks); false when duplicates
    // silently overwrite on load and are reported at boot only (colors).
    bool duplicate_refuses_the_file = true;
};

// Scans slot_count entries via key_for_index and returns every key shared by two or more indices.
std::vector<NamedKeyCollision> find_key_collisions(const char* table_name, int slot_count,
    const std::function<std::string(int)>& key_for_index);

// Returns the cached collision scan over the static skill, talk, and color tables.
const std::vector<NamedKeyCollision>& named_key_collisions();

// Returns an empty string when the character can be written and read back; otherwise names the
// first skill/talk key collision where the character holds values in multiple clashing slots
// (color collisions are tolerated by the reader and ignored).
std::string first_unwritable_named_value(const CharacterData& character);

// Encodes known PLR_* bits from flags into JSON flag names; unknown bits are omitted.
std::vector<std::string> encode_player_flags(long flags);
// Encodes known PRF_* bits from flags into JSON flag names; unknown bits are omitted.
std::vector<std::string> encode_preference_flags(long flags);
// Returns the bitmask of all PLR_* bits recognized by encode_player_flags/decode_player_flags.
long serializable_player_flag_mask();
// Returns the bitmask of all PRF_* bits recognized by encode/decode_preference_flags.
long serializable_preference_flag_mask();
// Encodes known AFF_* bits from flags into JSON flag names; unknown bits are omitted.
std::vector<std::string> encode_affected_flags(long flags);
// Encodes known HIDING_* bits from flags into JSON flag names; unknown bits are omitted.
std::vector<std::string> encode_hide_flags(long flags);

// Decodes JSON player flag names into *flags; fails on null flags or any unknown name.
bool decode_player_flags(const std::vector<std::string>& names, long* flags, std::string* error_message = nullptr);
// Decodes preference flag names into *flags; ignores unknown names when skip_unknown_names is true.
bool decode_preference_flags(const std::vector<std::string>& names, long* flags, std::string* error_message = nullptr, bool skip_unknown_names = false);
// Decodes JSON affect flag names into *flags; fails on null flags or any unknown name.
bool decode_affected_flags(const std::vector<std::string>& names, long* flags, std::string* error_message = nullptr);
// Decodes JSON hide flag names into *flags; fails on null flags or any unknown name.
bool decode_hide_flags(const std::vector<std::string>& names, long* flags, std::string* error_message = nullptr);

// Shared color-slot JSON codec used by both character files and the account PPC store:
// - Both arrays must have MAX_COLOR_FIELDS entries (encode returns "" if either pointer is null).
// - encode_color_slots_object returns the sparse object body without surrounding braces.
// - parse_color_slots_object resets both arrays to defaults and fills them from one JSON object;
//   when skip_unknown_keys is true, unknown slot names/modes and out-of-range ANSI-16 values fall
//   back to defaults instead of failing (for boot-fatal account loads).
std::string encode_color_slots_object(const char* colors, const color_slot_data* color_settings);
bool parse_color_slots_object(json_utils::JsonReader* reader, char* colors,
    color_slot_data* color_settings, std::string* error_message = nullptr, bool skip_unknown_keys = false);

// Returns the index of the skill whose key in a character file's "skills" object is key, or -1
// when no skill has that key. When two skills share a key, the lower index.
int skill_index_for_file_key(std::string_view key);

} // namespace character_json

#endif
