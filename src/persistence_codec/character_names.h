#ifndef ROTS_PERSISTENCE_CODEC_CHARACTER_NAMES_H
#define ROTS_PERSISTENCE_CODEC_CHARACTER_NAMES_H
#include "document.h"
#include "rots/persistence_codec/identity.h"
#include "rots/persistence_dto/character_record.h"
#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace rots::persistence_codec::detail {
// The saved name of one bit in a flag field.
struct Flag {
    std::string_view name; // Serialized name.
    std::uint32_t mask; // Legacy file bit.
};

// Bits of CharacterRecord::player_flags.
inline constexpr Flag PLAYER_FLAGS[] = {
    { "is_nchanged", (1u << 1) },
    { "frozen", (1u << 2) },
    { "dontset", (1u << 3) },
    { "writing", (1u << 4) },
    { "mailing", (1u << 5) },
    { "crash", (1u << 6) },
    { "siteok", (1u << 7) },
    { "noshout", (1u << 8) },
    { "notitle", (1u << 9) },
    { "deleted", (1u << 10) },
    { "loadroom", (1u << 11) },
    { "nowizlist", (1u << 12) },
    { "nodelete", (1u << 13) },
    { "invstart", (1u << 14) },
    { "retired", (1u << 15) },
    { "shaping", (1u << 16) },
    { "wr_finish", (1u << 17) },
    { "isshadow", (1u << 18) },
    { "isafk", (1u << 19) },
    { "incognito", (1u << 20) },
    { "was_kitted", (1u << 21) },
};

// Bits of the character and account preference_flags.
inline constexpr Flag PREFERENCE_FLAGS[] = {
    { "brief", (1u << 0) },
    { "compact", (1u << 1) },
    { "narrate", (1u << 2) },
    { "notell", (1u << 3) },
    { "mental", (1u << 4) },
    { "swim", (1u << 5) },
    { "prompt", (1u << 7) },
    { "disptext", (1u << 8) },
    { "nohassle", (1u << 9) },
    { "summonable", (1u << 11) },
    { "echo", (1u << 12) },
    { "holylight", (1u << 13) },
    { "color", (1u << 14) },
    { "sing", (1u << 15) },
    { "wiz", (1u << 16) },
    { "log1", (1u << 17) },
    { "log2", (1u << 18) },
    { "log3", (1u << 19) },
    { "chat", (1u << 20) },
    { "roomflags", (1u << 22) },
    { "spam", (1u << 23) },
    { "msdp", (1u << 24) },
    { "msdp_standard", (1u << 10) },
    { "legacy_exits", (1u << 21) },
    { "wrap", (1u << 25) },
    { "latin1", (1u << 26) },
    { "spinner", (1u << 27) },
    { "inv_sort1", (1u << 28) },
    { "inv_sort2", (1u << 29) },
    { "advanced_view", (1u << 30) },
    { "advanced_prompt", (1u << 31) },
};

// Bits of CharacterRecord::affected_flags and of each affect.
inline constexpr Flag AFFECTED_FLAGS[] = {
    { "detect_hidden", (1u << 0) },
    { "infrared", (1u << 1) },
    { "sneak", (1u << 2) },
    { "hide", (1u << 3) },
    { "detect_magic", (1u << 4) },
    { "charm", (1u << 5) },
    { "curse", (1u << 6) },
    { "sanctuary", (1u << 7) },
    { "twohanded", (1u << 8) },
    { "invisible", (1u << 9) },
    { "moonvision", (1u << 10) },
    { "poison", (1u << 11) },
    { "shield", (1u << 12) },
    { "breathe", (1u << 13) },
    { "confuse", (1u << 15) },
    { "sleep", (1u << 16) },
    { "bash", (1u << 17) },
    { "flying", (1u << 18) },
    { "detect_invisible", (1u << 19) },
    { "fear", (1u << 20) },
    { "blind", (1u << 21) },
    { "follow", (1u << 22) },
    { "swim", (1u << 23) },
    { "hunt", (1u << 24) },
    { "evasion", (1u << 25) },
    { "waiting", (1u << 26) },
    { "waitwheel", (1u << 27) },
    { "concentration", (1u << 29) },
    { "haze", (1u << 30) },
    { "hallucinate", (1u << 31) },
};

// Bits of CharacterRecord::hide_flags.
inline constexpr Flag HIDE_FLAGS[] = {
    { "hiding_well", 0x01 },
    { "snuck_in", 0x04 },
};

// Saved color slot names, indexed by the legacy color slot number.
inline constexpr std::string_view COLOR_KEYS[] = {
    "narrate",
    "chat",
    "yell",
    "tell",
    "say",
    "roomname",
    "hit",
    "damage",
    "character",
    "object",
    "enemy",
    "description",
    "group",
    "magic",
    "weather",
    "mob",
};

// Saved skill names, indexed by skill number.
inline constexpr std::string_view SKILLS[] = {
    // Slots 0-5
    "barehanded",
    "slashing",
    "concussion",
    "whips_flails",
    "piercing",
    "spears",
    // Slots 6-11
    "axes",
    "natural_attacks",
    "swimming",
    "two_handed",
    "weapon_mastery",
    "parry",
    // Slots 12-17
    "kick",
    "bash",
    "rescue",
    "berserk",
    "find_weakness",
    "block_exit",
    // Slots 18-23
    "wild_swing",
    "leadership",
    "riposte",
    "dodge",
    "fast_attack",
    "sneak",
    // Slots 24-29
    "hide",
    "ambush",
    "track",
    "pick_lock",
    "search",
    "animals",
    // Slots 30-35
    "gather_herbs",
    "stealth",
    "awareness",
    "ride",
    "accuracy",
    "tame",
    // Slots 36-41
    "calm",
    "whistle",
    "stalking",
    "travelling",
    "recruit",
    "detect_hidden",
    // Slots 42-47
    "evasion",
    "poison",
    "resist_poison",
    "curing_saturation",
    "restlessness",
    "resist_magic",
    // Slots 48-53
    "slow_digestion",
    "dispel_regeneration",
    "insight",
    "pragmatism",
    "haze",
    "fear",
    // Slots 54-59
    "divination",
    "rend",
    "sanctuary",
    "vitality",
    "terror",
    "refresh_all",
    // Slots 60-65
    "enchant_weapon",
    "archery",
    "summon",
    "hallucinate",
    "regeneration",
    "guardian",
    // Slots 66-71
    "infravision",
    "curse",
    "revive",
    "detect_magic",
    "shift",
    "magic_missile",
    // Slots 72-77
    "reveal_life",
    "locate_living",
    "cure_self",
    "chill_ray",
    "blink",
    "freeze",
    // Slots 78-83
    "lightning_bolt",
    "vitalize_self",
    "flash",
    "earthquake",
    "create_light",
    "death_ward",
    // Slots 84-89
    "dark_bolt",
    "mist_of_baazunga",
    "mind_block",
    "remove_poison",
    "beacon",
    "protection",
    // Slots 90-95
    "blaze",
    "firebolt",
    "relocate",
    "cone_of_cold",
    "identify",
    "bend_time",
    // Slots 96-101
    "fireball",
    "locate_life",
    "searing_darkness",
    "lightning_strike",
    "word_of_pain",
    "word_of_sight",
    // Slots 102-107
    "word_of_agony",
    "shout_of_pain",
    "word_of_shock",
    "spear_of_darkness",
    "leach",
    "black_arrow",
    // Slots 108-113
    "shield",
    "detect_evil",
    "blind",
    "confuse",
    "expose_elements",
    "bite",
    // Slots 114-119
    "swipe",
    "maul",
    "asphyxiation",
    "power_of_arda",
    "activity",
    "rage",
    // Slots 120-125
    "anger",
    "animal_language",
    "human_language",
    "orcish_language",
    "mark",
    "trash",
    // Slots 126-131
    "trash",
    "nothing",
    "wind_blast",
    "fame_war",
    "skill_130",
    "defend",
    // Slots 132-137
    "skill_132",
    "skill_133",
    "skill_134",
    "skill_135",
    "skill_136",
    "skill_137",
    // Slots 138-143
    "skill_138",
    "skill_139",
    "skill_140",
    "skill_141",
    "skill_142",
    "skill_143",
    // Slots 144-149
    "skill_144",
    "skill_145",
    "skill_146",
    "skill_147",
    "skill_148",
    "skill_149",
    // Slots 150-155
    "skill_150",
    "skill_151",
    "smash",
    "frenzy",
    "stomp",
    "skill_155",
    // Slots 156-161
    "cleave",
    "overrun",
    "mass_regeneration",
    "mass_vitality",
    "mass_insight",
    "resist_fire",
    // Slots 162-166
    "resist_cold",
    "resist_lightning",
    "resist_illusion",
    "resist_physical",
    "resist_dark",
};

// The second "trash" slot: its name is taken by slot 125, so it can only be zero.
inline constexpr std::size_t UNNAMED_SKILL_SLOT = 126;

// Skill number of the first entry in CharacterRecord::talks.
inline constexpr std::size_t FIRST_LANGUAGE_SLOT = 121;

// Exact number of skill entries stored in CharacterRecord::skills.
inline constexpr std::size_t SKILL_SLOT_COUNT = 256;

// Exact number of language entries stored in CharacterRecord::talks.
inline constexpr std::size_t LANGUAGE_SLOT_COUNT = 3;

// Maximum character affect entries allowed on one character record.
inline constexpr std::size_t MAX_CHARACTER_AFFECTS = 32;

// Exact number of bodypart hit entries stored in CharacterRecord::Points::bodypart_hit.
inline constexpr std::size_t BODYPART_HIT_COUNT = 11;

// Exact number of profession entries stored in CharacterRecord::professions.
inline constexpr std::size_t PROFESSION_COUNT = 4;

// True when number fits an unsigned 8-bit integer.
[[nodiscard]] inline bool byte_range(std::int32_t number) noexcept
{
    return number >= 0 && number <= 255;
}

// True when number fits a signed 8-bit integer.
[[nodiscard]] inline bool signed_byte(std::int32_t number) noexcept
{
    return number >= -128 && number <= 127;
}

// Shared CharacterRecord schema limits.
inline constexpr std::size_t MAX_CHARACTER_NAME_LENGTH = 12;
inline constexpr std::size_t TITLE_LIMIT = 80;
inline constexpr std::size_t DESCRIPTION_LIMIT = 512;
inline constexpr std::int32_t MIN_TACTICS = 1;
inline constexpr std::int32_t MAX_TACTICS = 5;
inline constexpr std::int32_t MIN_SHOOTING = 1;
inline constexpr std::int32_t MAX_SHOOTING = 3;
inline constexpr std::int32_t MIN_CASTING = 1;
inline constexpr std::int32_t MAX_CASTING = 3;
inline constexpr std::int32_t SPECIALIZATION_LIMIT = 20;
inline constexpr std::int32_t MAX_ANSI16_COLOR_VALUE = 14;
inline constexpr std::string_view HIGH_SKILL_PREFIX = "skill_";

// True when number fits a signed 16-bit integer.
[[nodiscard]] inline bool short_range(std::int32_t number) noexcept
{
    return fits_short(number);
}

// Returns the names of the bits set in bits, in table order. Bits missing from table are dropped.
template <std::size_t Count>
[[nodiscard]] std::vector<std::string> names(std::uint32_t bits, const Flag (&table)[Count])
{
    std::vector<std::string> result;
    for (const auto& entry : table) {
        if (bits & entry.mask) {
            result.emplace_back(entry.name);
        }
    }

    return result;
}

// Looks up name in table and writes its bitmask to out_mask. Returns false if unknown.
template <std::size_t Count>
[[nodiscard]] inline bool find_flag_mask(
    std::string_view name, const Flag (&table)[Count], std::uint32_t& out_mask) noexcept
{
    for (const auto& entry : table) {
        if (entry.name == name) {
            out_mask = entry.mask;
            return true;
        }
    }

    return false;
}

// Validates that every name exists in table and stores the bitwise OR in out_mask.
template <std::size_t Count>
[[nodiscard]] inline bool valid_flags(
    const std::vector<std::string>& flag_names, const Flag (&table)[Count], std::uint32_t& out_mask)
{
    std::uint32_t combined = 0;
    for (const auto& name : flag_names) {
        std::uint32_t bit = 0;
        if (!find_flag_mask(name, table, bit)) {
            return false;
        }

        combined |= bit;
    }

    out_mask = combined;
    return true;
}

// Returns the bitwise OR of recognized affect flag names. Unknown names are skipped because
// callers validate names against AFFECTED_FLAGS via flags() before calling this helper.
[[nodiscard]] inline std::uint32_t affect_flag_mask(const std::vector<std::string>& flag_names)
{
    static_assert(std::size(AFFECTED_FLAGS) <= 32,
        "affect_flag_mask packs distinct AFFECTED_FLAGS entries into a uint32_t bitmask");
    std::uint32_t combined = 0;
    for (const auto& name : flag_names) {
        std::uint32_t bit = 0;
        if (find_flag_mask(name, AFFECTED_FLAGS, bit)) {
            combined |= bit;
        }
    }

    return combined;
}

// True when key matches one of the character color slot names in COLOR_KEYS.
[[nodiscard]] inline bool known_color_key(std::string_view key) noexcept
{
    for (const std::string_view entry : COLOR_KEYS) {
        if (entry == key) {
            return true;
        }
    }

    return false;
}

// True when record satisfies the shared scalar and string-length limits for CharacterRecord.
[[nodiscard]] inline bool validate_character_scalars(
    const persistence_dto::CharacterRecord& record) noexcept
{
    return valid_character_name(record.name) && record.name.size() <= MAX_CHARACTER_NAME_LENGTH
        && record.title.size() < TITLE_LIMIT && record.description.size() < DESCRIPTION_LIMIT
        && byte_range(record.race) && byte_range(record.sex) && byte_range(record.bodytype)
        && byte_range(record.language) && byte_range(record.level) && byte_range(record.rerolls)
        && byte_range(record.freeze_level) && fits_short(record.hometown)
        && record.affects.size() <= MAX_CHARACTER_AFFECTS && record.tactics >= MIN_TACTICS
        && record.tactics <= MAX_TACTICS && record.shooting >= MIN_SHOOTING
        && record.shooting <= MAX_SHOOTING && record.casting >= MIN_CASTING
        && record.casting <= MAX_CASTING && record.specialization >= 0
        && record.specialization < SPECIALIZATION_LIMIT;
}

// True when color holds a normalized ColorValue accepted by the character format.
[[nodiscard]] inline bool validate_character_color_value(
    const persistence_dto::ColorValue& color) noexcept
{
    if (color.mode == "default") {
        return color.value == 0;
    }

    if (color.mode == "ansi16") {
        return color.value >= 0 && color.value <= MAX_ANSI16_COLOR_VALUE;
    }

    if (color.mode == "truecolor") {
        return byte_range(color.red) && byte_range(color.green) && byte_range(color.blue)
            && color.value >= 0 && color.value <= MAX_ANSI16_COLOR_VALUE;
    }

    return false;
}

// True when abilities satisfies the CharacterRecord signed-byte and short limits.
[[nodiscard]] inline bool validate_character_abilities(
    const persistence_dto::CharacterRecord::Abilities& abilities) noexcept
{
    return signed_byte(abilities.strength) && signed_byte(abilities.learning)
        && signed_byte(abilities.intelligence) && signed_byte(abilities.will)
        && signed_byte(abilities.dexterity) && signed_byte(abilities.constitution)
        && fits_short(abilities.mana) && fits_short(abilities.move);
}

// True when record satisfies every value invariant representable in the saved character format.
// Shared single source of truth for schema(), direct_encode(), and try_direct_decode().
[[nodiscard]] inline bool validate_character(const persistence_dto::CharacterRecord& record)
{
    if (record.schema_version != 1 || !validate_character_scalars(record)
        || !has_no_null_byte(record.name) || !has_no_null_byte(record.title)
        || !has_no_null_byte(record.description)) {
        return false;
    }

    if (!fits_int32(record.birth) || !fits_int32(record.last_logon)
        || !fits_int32(record.will_teach) || !fits_int32(record.color_mask)) {
        return false;
    }

    if (const auto* historical = std::get_if<std::int64_t>(&record.owner)) {
        if (*historical >= 0 || !fits_int32(*historical)) {
            return false;
        }
    }

    if (!validate_character_abilities(record.temporary_abilities)
        || !validate_character_abilities(record.rolled_abilities)) {
        return false;
    }

    if (record.points.bodypart_hit.size() != BODYPART_HIT_COUNT
        || record.professions.size() != PROFESSION_COUNT
        || record.talks.size() != LANGUAGE_SLOT_COUNT
        || record.skills.size() != SKILL_SLOT_COUNT || record.skills[UNNAMED_SKILL_SLOT] != 0) {
        return false;
    }

    for (std::int32_t hit_value : record.points.bodypart_hit) {
        if (!byte_range(hit_value)) {
            return false;
        }
    }

    const auto& points = record.points;
    if (!fits_short(points.offense) || !fits_short(points.damage)
        || !fits_short(points.energy_regen) || !fits_short(points.parry)
        || !fits_short(points.dodge) || !fits_short(points.encumbrance)
        || !fits_short(points.willpower) || !fits_short(points.spell_pen)
        || !fits_short(points.spell_power)) {
        return false;
    }

    for (const auto& profession : record.professions) {
        if (!fits_int32(profession.experience)
            || (profession.points != 0 && profession.coeff != 0
                && profession.points != profession.coeff)) {
            return false;
        }
    }

    std::uint32_t ignored_mask = 0;
    std::uint32_t saved_affected_mask = 0;
    if (!valid_flags(record.player_flags, PLAYER_FLAGS, ignored_mask)
        || !valid_flags(record.preference_flags, PREFERENCE_FLAGS, ignored_mask)
        || !valid_flags(record.affected_flags, AFFECTED_FLAGS, saved_affected_mask)
        || !valid_flags(record.hide_flags, HIDE_FLAGS, ignored_mask)) {
        return false;
    }

    std::uint32_t combined_affected_mask = 0;
    for (const auto& affect : record.affects) {
        std::uint32_t affect_mask = 0;
        if (!byte_range(affect.time_phase) || !byte_range(affect.type)
            || !fits_short(affect.modifier) || !fits_short(affect.location)
            || !fits_short(affect.counter)
            || !valid_flags(affect.flags, AFFECTED_FLAGS, affect_mask)) {
            return false;
        }

        combined_affected_mask |= affect_mask;
    }

    if (combined_affected_mask != saved_affected_mask) {
        return false;
    }

    for (const auto& color_entry : record.colors) {
        if (!known_color_key(color_entry.first)
            || !validate_character_color_value(color_entry.second.foreground)
            || !validate_character_color_value(color_entry.second.background)) {
            return false;
        }
    }

    for (std::int32_t language_value : record.talks) {
        if (!byte_range(language_value)) {
            return false;
        }
    }

    for (std::size_t slot = 0; slot < SKILL_SLOT_COUNT; ++slot) {
        if (!byte_range(record.skills[slot])) {
            return false;
        }
    }

    return true;
}

// Returns the serialized name for skill slot in [0, SKILL_SLOT_COUNT), using buffer when
// formatting unnamed high slots ("skill_N").
template <std::size_t BufferSize>
[[nodiscard]] inline std::string_view format_skill_name(
    std::size_t slot, char (&buffer)[BufferSize]) noexcept
{
    static_assert(BufferSize >= 10 && SKILL_SLOT_COUNT <= 999,
        "format_skill_name buffer must hold \"skill_\" plus up to 3 digits");
    if (slot < std::size(SKILLS)) {
        return SKILLS[slot];
    }

    std::copy(HIGH_SKILL_PREFIX.begin(), HIGH_SKILL_PREFIX.end(), buffer);
    const auto converted
        = std::to_chars(buffer + HIGH_SKILL_PREFIX.size(), buffer + BufferSize, slot);
    return std::string_view(buffer, static_cast<std::size_t>(converted.ptr - buffer));
}

// Skill slot indices sorted lexicographically by SKILLS[slot], excluding UNNAMED_SKILL_SLOT.
[[nodiscard]] inline const std::vector<std::size_t>& sorted_skill_slots()
{
    static const std::vector<std::size_t> slots = []() -> std::vector<std::size_t> {
        std::vector<std::size_t> list;
        list.reserve(std::size(SKILLS));
        for (std::size_t slot = 0; slot < std::size(SKILLS); ++slot) {
            if (slot != UNNAMED_SKILL_SLOT) {
                list.push_back(slot);
            }
        }

        std::sort(list.begin(), list.end(),
            [](std::size_t left, std::size_t right) -> bool {
                return SKILLS[left] < SKILLS[right];
            });
        return list;
    }();
    return slots;
}

// Maps a canonical skill name (or exact "skill_N" with no leading zero for slots in
// [std::size(SKILLS), SKILL_SLOT_COUNT)) to its slot index. Returns false for any other name.
[[nodiscard]] inline bool lookup_skill_slot(std::string_view name, std::size_t& out_slot) noexcept
{
    const auto& slots = sorted_skill_slots();
    const auto match = std::lower_bound(slots.begin(), slots.end(), name,
        [](std::size_t slot, std::string_view target) -> bool { return SKILLS[slot] < target; });
    if (match != slots.end() && SKILLS[*match] == name) {
        out_slot = *match;
        return true;
    }

    if (name.size() > HIGH_SKILL_PREFIX.size()
        && name.substr(0, HIGH_SKILL_PREFIX.size()) == HIGH_SKILL_PREFIX) {
        const auto tail = name.substr(HIGH_SKILL_PREFIX.size());
        if (tail.empty() || tail[0] == '0') {
            return false;
        }

        std::size_t parsed = 0;
        const auto converted = std::from_chars(tail.data(), tail.data() + tail.size(), parsed);
        if (converted.ec == std::errc() && converted.ptr == tail.data() + tail.size()
            && parsed >= std::size(SKILLS) && parsed < SKILL_SLOT_COUNT) {
            out_slot = parsed;
            return true;
        }
    }

    return false;
}
} // namespace rots::persistence_codec::detail

#endif
