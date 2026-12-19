#ifndef ROTS_PERSISTENCE_CODEC_CHARACTER_NAMES_H
#define ROTS_PERSISTENCE_CODEC_CHARACTER_NAMES_H
#include <cstddef>
#include <cstdint>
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
} // namespace rots::persistence_codec::detail

#endif
