#ifndef CHARACTER_JSON_H
#define CHARACTER_JSON_H

#include "color.h"
#include "rots/json/json_utils.h"
#include "structs.h"

#include <array>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace character_json {

// Current schema version written and accepted by character JSON serialization.
static constexpr int CHARACTER_JSON_SCHEMA_VERSION = 1;

// Persisted progression state for one profession.
struct ProfessionData {
    int level = 0;
    int points = 0; // legacy alias of coeff; must match coeff if both are non-zero
    int coeff = 0;
    long experience = 0;
};

// Core character attributes and resource pools.
struct AbilityData {
    int str = 0;
    int lea = 0;
    int intel = 0;
    int wil = 0;
    int dex = 0;
    int con = 0;
    int hit = 0;
    int mana = 0;
    int move = 0;
};

// Combat bonuses, currencies, and regeneration stats.
struct PointData {
    std::vector<int> bodypart_hit;
    int gold = 0;
    int experience = 0;
    int spirit = 0;
    int mana_regen = 0;
    int health_regen = 0;
    int move_regen = 0;
    int ob = 0;
    int damage = 0;
    int energy_regen = 0;
    int parry = 0;
    int dodge = 0;
    int encumbrance = 0;
    int willpower = 0;
    int spell_pen = 0;
    int spell_power = 0;
};

// Character hunger, thirst, and intoxication values.
struct ConditionData {
    int drunk = 0;
    int full = 0;
    int thirst = 0;
};

// Persisted character timestamps and cumulative play time.
struct TimerData {
    long birth = 0;
    long last_logon = 0;
    int played_seconds = 0;
    int retired_on = 0;
};

// One foreground or background color specification.
struct ColorValueData {
    int mode = COLOR_VALUE_DEFAULT; // COLOR_VALUE_DEFAULT, _ANSI16, or _TRUECOLOR
    int value = CNRM; // ANSI-16 color index (CNRM..CBWHT); fallback for truecolor
    int red = 0;
    int green = 0;
    int blue = 0;
};

// Foreground and background color pair for a single color slot.
struct ColorSettingData {
    ColorValueData foreground;
    ColorValueData background;
};

// One active character affect entry.
struct AffectData {
    int type = 0;
    int duration = 0;
    int time_phase = 0;
    int modifier = 0;
    int location = 0;
    long bitvector = 0; // raw AFF_* bitmask
    int counter = 0;
    int effect_modifier = 0;
    std::vector<std::string> flags; // JSON flag names corresponding to bitvector
};

// JSON-serializable representation of a char_file_u character record.
struct CharacterData {
    int schema_version = CHARACTER_JSON_SCHEMA_VERSION;
    std::string character_name;
    std::string title;
    std::string description;

    long idnum = 0;
    int race = 0;
    int sex = 0;
    int bodytype = 0;
    int language = 0;
    int hometown = 0;
    int weight = 0;
    int height = 0;
    int level = 0;
    int alignment = 0;
    int load_room = 0;
    int spells_to_learn = 0;
    int wimp_level = 0;
    int freeze_level = 0;
    int raw_perception = 0;
    int perception = 0;
    int mini_level = 0;
    int max_mini_level = 0;
    int morale = 0;
    int owner = 0;
    int rerolls = 0;
    int leg_encumbrance = 0;
    int rp_flag = 0;
    long will_teach = 0;
    int tactics = 3;
    int shooting = 2;
    int casting = 2;
    bool two_handed = false;
    int specialization = PLRSPEC_NONE;

    ProfessionData mage;
    ProfessionData mystic;
    ProfessionData ranger;
    ProfessionData warrior;

    AbilityData temporary_abilities;
    AbilityData rolled_abilities;
    PointData points;
    ConditionData conditions;
    TimerData timers;
    long color_mask = 0;
    std::vector<int> colors;
    std::vector<ColorSettingData> color_settings;
    std::vector<int> talks;
    std::vector<int> skills;

    std::vector<std::string> player_flags;
    std::vector<std::string> preference_flags;
    std::vector<std::string> affected_flags;
    std::vector<std::string> hide_flags;
    std::vector<AffectData> affects;
};

// Converts a binary char_file_u record into CharacterData.
CharacterData character_data_from_store(const char_file_u& stored_character);

// Validates json_character and writes it into *stored_character.
// Returns false and sets error_message (when non-null) on failure; clears *error_message on
// success.
bool apply_character_data_to_store(const CharacterData& json_character, char_file_u* stored_character, std::string* error_message = nullptr);

// Serializes character to JSON.
std::string serialize_character_to_json(const CharacterData& character);

// Parses and validates character JSON into *character.
// Returns false and sets error_message (when non-null) on failure; clears *error_message on
// success.
bool deserialize_character_from_json(const std::string& json, CharacterData* character, std::string* error_message = nullptr);

// Benchmark variants of serialize_character_to_json / deserialize_character_from_json with
// identical JSON output and validation semantics.
std::string serialize_character_to_json_v2a(const CharacterData& character);
std::string serialize_character_to_json_v2b(const CharacterData& character);
bool deserialize_character_from_json_v2a(const std::string& json, CharacterData* character, std::string* error_message = nullptr);
bool deserialize_character_from_json_v2b(const std::string& json, CharacterData* character, std::string* error_message = nullptr);

// Two or more entries in a name-keyed table that map to the same JSON key.
// Used at boot and before saves to report or refuse duplicate JSON keys.
struct NamedKeyCollision {
    std::string table; // "skill", "talk" or "color"
    std::string key; // the JSON key the entries share
    std::vector<int> indices; // the slots sharing it, ascending
    // True when duplicate keys cause the reader to reject the file; false when they overwrite.
    bool duplicate_refuses_the_file = true;
};

// Scans slot_count entries via key_for_index and returns every key shared by two or more indices.
std::vector<NamedKeyCollision> find_key_collisions(const char* table_name, int slot_count,
    const std::function<std::string(int)>& key_for_index);

// Computed once from the static tables. Empty on a healthy build; boot reports whatever is here.
const std::vector<NamedKeyCollision>& named_key_collisions();

// Empty when this character can be written and read back. Otherwise a sentence naming the clash,
// for the refusal message.
std::string first_unwritable_named_value(const CharacterData& character);

// Encodes known PLR_* bits from flags into JSON flag names; unknown bits are omitted.
std::vector<std::string> encode_player_flags(long flags);
// Encodes known PRF_* bits from flags into JSON flag names; unknown bits are omitted.
std::vector<std::string> encode_preference_flags(long flags);
// Every act/pref bit character JSON has a name for. A bit outside the mask cannot be written and
// is silently dropped by encode_player_flags/encode_preference_flags.
long serializable_player_flag_mask();
long serializable_preference_flag_mask();
// Encodes known AFF_* bits from flags into JSON flag names; unknown bits are omitted.
std::vector<std::string> encode_affected_flags(long flags);
// Encodes known HIDING_* bits from flags into JSON flag names; unknown bits are omitted.
std::vector<std::string> encode_hide_flags(long flags);

// Decodes JSON player flag names into *flags; fails on null flags or any unknown name.
bool decode_player_flags(const std::vector<std::string>& names, long* flags, std::string* error_message = nullptr);
// Decodes preference flag names into *flags; skips unknown names if skip_unknown_names is true.
bool decode_preference_flags(const std::vector<std::string>& names, long* flags, std::string* error_message = nullptr, bool skip_unknown_names = false);
// Decodes JSON affect flag names into *flags; fails on null flags or any unknown name.
bool decode_affected_flags(const std::vector<std::string>& names, long* flags, std::string* error_message = nullptr);
// Decodes JSON hide flag names into *flags; fails on null flags or any unknown name.
bool decode_hide_flags(const std::vector<std::string>& names, long* flags, std::string* error_message = nullptr);

// Colour-slot JSON, shared with the account-level PPC store so the codebase has one
// colour format. encode returns the object BODY (no surrounding braces), sparse: only
// slots that differ from the default appear. parse resets both arrays to defaults and
// then fills them from one JSON object; both arrays must hold MAX_COLOR_FIELDS entries.
// skip_unknown_keys makes the parse forward-compatible for the account store, whose parse
// failures are fatal at boot: both an unrecognised slot name and an unrecognised colour mode
// are skipped (the affected colour value falls back to the default) instead of failing.
std::string encode_color_slots_object(const char* colors, const color_slot_data* color_settings);
bool parse_color_slots_object(rots::json::JsonReader* reader, char* colors,
    color_slot_data* color_settings, std::string* error_message = nullptr, bool skip_unknown_keys = false);

// Returns the index of the skill whose key in a character file's "skills" object is key, or -1
// when no skill has that key. When two skills share a key, the lower index.
int skill_index_for_file_key(std::string_view key);

} // namespace character_json

#endif
