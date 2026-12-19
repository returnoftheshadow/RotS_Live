#include "rots/class_catalog/skill_catalog.h"

#include "rots/class_catalog/profession_points.h"
#include "rots/text_formatting/ascii.h"

#include <array>
#include <string>

namespace rots::class_catalog {
namespace {

constexpr std::array<SkillEntry, 167> DEFINED_SKILLS = {{
    {"barehanded", "barehanded", PROFESSION_WARRIOR, 0, 25},                   // 0
    {"slashing", "slashing", PROFESSION_WARRIOR, 0, 30},                       // 1
    {"concussion", "concussion", PROFESSION_WARRIOR, 0, 15},                   // 2
    {"whips/flails", "whips_flails", PROFESSION_WARRIOR, 0, 30},               // 3
    {"piercing", "piercing", PROFESSION_WARRIOR, 0, 30},                       // 4
    {"spears", "spears", PROFESSION_WARRIOR, 0, 30},                           // 5
    {"axes", "axes", PROFESSION_WARRIOR, 0, 30},                               // 6
    {"natural attacks", "natural_attacks", PROFESSION_WARRIOR, 1, 30},         // 7
    {"swimming", "swimming", PROFESSION_RANGER, 2, 25},                        // 8
    {"two-handed", "two_handed", PROFESSION_WARRIOR, 1, 40},                   // 9
    {"weapon mastery", "weapon_mastery", PROFESSION_WARRIOR, 1, 80},           // 10
    {"parry", "parry", PROFESSION_WARRIOR, 0, 30},                             // 11
    {"kick", "kick", PROFESSION_WARRIOR, 2, 30},                               // 12
    {"bash", "bash", PROFESSION_WARRIOR, 5, 30},                               // 13
    {"rescue", "rescue", PROFESSION_WARRIOR, 3, 10},                           // 14
    {"berserk", "berserk", PROFESSION_WARRIOR, 7, 30},                         // 15
    {"find weakness", "find_weakness", PROFESSION_WARRIOR, 20, 40},            // 16
    {"block exit", "block_exit", PROFESSION_WARRIOR, 10, 30},                  // 17
    {"wild swing", "wild_swing", PROFESSION_WARRIOR, 0, 30},                   // 18
    {"leadership", "leadership", PROFESSION_WARRIOR, 0, 30},                   // 19
    {"riposte", "riposte", PROFESSION_RANGER, 20, 30},                         // 20
    {"dodge", "dodge", PROFESSION_RANGER, 1, 24},                              // 21
    {"fast attack", "fast_attack", PROFESSION_RANGER, 3, 30},                  // 22
    {"sneak", "sneak", PROFESSION_RANGER, 5, 24},                              // 23
    {"hide", "hide", PROFESSION_RANGER, 2, 20},                                // 24
    {"ambush", "ambush", PROFESSION_RANGER, 6, 24},                            // 25
    {"track", "track", PROFESSION_RANGER, 0, 24},                              // 26
    {"pick lock", "pick_lock", PROFESSION_RANGER, 1, 24},                      // 27
    {"search", "search", PROFESSION_RANGER, 0, 20},                            // 28
    {"animals", "animals", PROFESSION_RANGER, 10, 30},                         // 29
    {"gather herbs", "gather_herbs", PROFESSION_RANGER, 5, 24},                // 30
    {"stealth", "stealth", PROFESSION_RANGER, 2, 30},                          // 31
    {"awareness", "awareness", PROFESSION_RANGER, 1, 20},                      // 32
    {"ride", "ride", PROFESSION_RANGER, 0, 20},                                // 33
    {"accuracy", "accuracy", PROFESSION_RANGER, 11, 20},                       // 34
    {"tame", "tame", PROFESSION_RANGER, 2, 30},                                // 35
    {"calm", "calm", PROFESSION_RANGER, 1, 16},                                // 36
    {"whistle", "whistle", PROFESSION_RANGER, 1, 30},                          // 37
    {"stalking", "stalking", PROFESSION_RANGER, 1, 30},                        // 38
    {"travelling", "travelling", PROFESSION_RANGER, 6, 30},                    // 39
    {"recruit", "recruit", PROFESSION_GENERAL, 1, 30},                         // 40
    {"detect hidden", "detect_hidden", PROFESSION_MYSTIC, 1, 10},              // 41
    {"evasion", "evasion", PROFESSION_MYSTIC, 2, 10},                          // 42
    {"poison", "poison", PROFESSION_MYSTIC, 14, 10},                           // 43
    {"resist poison", "resist_poison", PROFESSION_MYSTIC, 3, 10},              // 44
    {"curing saturation", "curing_saturation", PROFESSION_MYSTIC, 4, 10},      // 45
    {"restlessness", "restlessness", PROFESSION_MYSTIC, 6, 10},                // 46
    {"resist magic", "resist_magic", PROFESSION_MYSTIC, 8, 10},                // 47
    {"slow digestion", "slow_digestion", PROFESSION_MYSTIC, 11, 10},           // 48
    {"dispel regeneration", "dispel_regeneration", PROFESSION_MYSTIC, 13, 10}, // 49
    {"insight", "insight", PROFESSION_MYSTIC, 6, 10},                          // 50
    {"pragmatism", "pragmatism", PROFESSION_MYSTIC, 6, 10},                    // 51
    {"haze", "haze", PROFESSION_MYSTIC, 5, 10},                                // 52
    {"fear", "fear", PROFESSION_MYSTIC, 12, 10},                               // 53
    {"divination", "divination", PROFESSION_MYSTIC, 13, 10},                   // 54
    {"rend", "rend", PROFESSION_WARRIOR, 21, 30},                              // 55
    {"sanctuary", "sanctuary", PROFESSION_MYSTIC, 16, 10},                     // 56
    {"vitality", "vitality", PROFESSION_MYSTIC, 11, 10},                       // 57
    {"terror", "terror", PROFESSION_MYSTIC, 18, 10},                           // 58
    {"refresh all", "refresh_all", PROFESSION_MYSTIC, 19, 10},                 // 59
    {"enchant weapon", "enchant_weapon", PROFESSION_MYSTIC, 20, 10},           // 60
    {"archery", "archery", PROFESSION_RANGER, 1, 24},                          // 61
    {"summon", "summon", PROFESSION_MAGE, 17, 10},                             // 62
    {"hallucinate", "hallucinate", PROFESSION_MYSTIC, 3, 10},                  // 63
    {"regeneration", "regeneration", PROFESSION_MYSTIC, 15, 10},               // 64
    {"guardian", "guardian", PROFESSION_MYSTIC, 10, 10},                       // 65
    {"infravision", "infravision", PROFESSION_MYSTIC, 17, 10},                 // 66
    {"curse", "curse", PROFESSION_MYSTIC, 1, 10},                              // 67
    {"revive", "revive", PROFESSION_MYSTIC, 1, 10},                            // 68
    {"detect magic", "detect_magic", PROFESSION_MYSTIC, 1, 10},                // 69
    {"shift", "shift", PROFESSION_MYSTIC, 30, 10},                             // 70
    {"magic missile", "magic_missile", PROFESSION_MAGE, 0, 10},                // 71
    {"reveal life", "reveal_life", PROFESSION_MAGE, 5, 10},                    // 72
    {"locate living", "locate_living", PROFESSION_MAGE, 2, 10},                // 73
    {"cure self", "cure_self", PROFESSION_MAGE, 3, 10},                        // 74
    {"chill ray", "chill_ray", PROFESSION_MAGE, 4, 10},                        // 75
    {"blink", "blink", PROFESSION_MAGE, 5, 10},                                // 76
    {"freeze", "freeze", PROFESSION_MAGE, 18, 10},                             // 77
    {"lightning bolt", "lightning_bolt", PROFESSION_MAGE, 7, 10},              // 78
    {"vitalize self", "vitalize_self", PROFESSION_MAGE, 9, 10},                // 79
    {"flash", "flash", PROFESSION_MAGE, 6, 10},                                // 80
    {"earthquake", "earthquake", PROFESSION_MAGE, 20, 10},                     // 81
    {"create light", "create_light", PROFESSION_MAGE, 1, 10},                  // 82
    {"death ward", "death_ward", PROFESSION_MYSTIC, 20, 1},                    // 83
    {"dark bolt", "dark_bolt", PROFESSION_MAGE, 9, 10},                        // 84
    {"mist of baazunga", "mist_of_baazunga", PROFESSION_MAGE, 27, 1},          // 85
    {"mind block", "mind_block", PROFESSION_MYSTIC, 3, 10},                    // 86
    {"remove poison", "remove_poison", PROFESSION_MYSTIC, 8, 10},              // 87
    {"beacon", "beacon", PROFESSION_MAGE, 1, 1},                               // 88
    {"protection", "protection", PROFESSION_MYSTIC, 0, 1},                     // 89
    {"blaze", "blaze", PROFESSION_MAGE, 18, 1},                                // 90
    {"firebolt", "firebolt", PROFESSION_MAGE, 11, 10},                         // 91
    {"relocate", "relocate", PROFESSION_MAGE, 24, 10},                         // 92
    {"cone of cold", "cone_of_cold", PROFESSION_MAGE, 14, 10},                 // 93
    {"identify", "identify", PROFESSION_MAGE, 18, 10},                         // 94
    {"bend time", "bend_time", PROFESSION_RANGER, 30, 10},                     // 95
    {"fireball", "fireball", PROFESSION_MAGE, 21, 10},                         // 96
    {"locate life", "locate_life", PROFESSION_MAGE, 20, 10},                   // 97
    {"searing darkness", "searing_darkness", PROFESSION_MAGE, 21, 10},         // 98
    {"lightning strike", "lightning_strike", PROFESSION_MAGE, 19, 10},         // 99
    {"word of pain", "word_of_pain", PROFESSION_MAGE, 0, 10},                  // 100
    {"word of sight", "word_of_sight", PROFESSION_MAGE, 5, 10},                // 101
    {"word of agony", "word_of_agony", PROFESSION_MAGE, 14, 10},               // 102
    {"shout of pain", "shout_of_pain", PROFESSION_MAGE, 20, 10},               // 103
    {"word of shock", "word_of_shock", PROFESSION_MAGE, 6, 10},                // 104
    {"spear of darkness", "spear_of_darkness", PROFESSION_MAGE, 21, 10},       // 105
    {"leach", "leach", PROFESSION_MAGE, 4, 10},                                // 106
    {"black arrow", "black_arrow", PROFESSION_MAGE, 11, 10},                   // 107
    {"shield", "shield", PROFESSION_MAGE, 2, 10},                              // 108
    {"detect evil", "detect_evil", PROFESSION_MAGE, 3, 5},                     // 109
    {"blind", "blind", PROFESSION_RANGER, 27, 24},                             // 110
    {"confuse", "confuse", PROFESSION_MYSTIC, 1, 10},                          // 111
    {"expose elements", "expose_elements", PROFESSION_MAGE, 1, 1},             // 112
    {"bite", "bite", PROFESSION_WARRIOR, 9, 30},                               // 113
    {"swipe", "swipe", PROFESSION_WARRIOR, 1, 1},                              // 114
    {"maul", "maul", PROFESSION_WARRIOR, 12, 30},                              // 115
    {"asphyxiation", "asphyxiation", PROFESSION_GENERAL, 1, 1},                // 116
    {"Power of Arda", "power_of_arda", PROFESSION_GENERAL, 1, 1},              // 117
    {"activity", "activity", PROFESSION_GENERAL, 1, 1},                        // 118
    {"rage", "rage", PROFESSION_GENERAL, 1, 1},                                // 119
    {"anger", "anger", PROFESSION_GENERAL, 1, 1},                              // 120
    {"animal language", "animal_language", PROFESSION_GENERAL, 1, 5},          // 121
    {"human language", "human_language", PROFESSION_GENERAL, 1, 5},            // 122
    {"orcish language", "orcish_language", PROFESSION_GENERAL, 1, 5},          // 123
    {"mark", "mark", PROFESSION_RANGER, 15, 24},                               // 124
    {"trash", "trash", PROFESSION_MAGE, 1, 1},                                 // 125
    {"trash", "trash", PROFESSION_MAGE, 1, 1},                                 // 126
    {"nothing", "nothing", PROFESSION_GENERAL, 0, 1},                          // 127
    {"wind blast", "wind_blast", PROFESSION_RANGER, 24, 24},                   // 128
    {"Fame War", "fame_war", PROFESSION_GENERAL, 1, 1},                        // 129
    {"", "", PROFESSION_GENERAL, 0, 5},                                        // 130
    {"defend", "defend", PROFESSION_WARRIOR, 0, 10},                           // 131
    {"", "", PROFESSION_GENERAL, 0, 5},                                        // 132
    {"", "", PROFESSION_GENERAL, 0, 5},                                        // 133
    {"", "", PROFESSION_GENERAL, 0, 5},                                        // 134
    {"", "", PROFESSION_GENERAL, 0, 5},                                        // 135
    {"", "", PROFESSION_GENERAL, 0, 5},                                        // 136
    {"", "", PROFESSION_GENERAL, 0, 5},                                        // 137
    {"", "", PROFESSION_GENERAL, 0, 5},                                        // 138
    {"", "", PROFESSION_GENERAL, 0, 5},                                        // 139
    {"", "", PROFESSION_GENERAL, 0, 5},                                        // 140
    {"", "", PROFESSION_GENERAL, 0, 5},                                        // 141
    {"", "", PROFESSION_GENERAL, 0, 5},                                        // 142
    {"", "", PROFESSION_GENERAL, 0, 5},                                        // 143
    {"", "", PROFESSION_GENERAL, 0, 5},                                        // 144
    {"", "", PROFESSION_GENERAL, 0, 5},                                        // 145
    {"", "", PROFESSION_GENERAL, 0, 5},                                        // 146
    {"", "", PROFESSION_GENERAL, 0, 5},                                        // 147
    {"", "", PROFESSION_GENERAL, 0, 5},                                        // 148
    {"", "", PROFESSION_GENERAL, 0, 5},                                        // 149
    {"", "", PROFESSION_GENERAL, 0, 5},                                        // 150
    {"", "", PROFESSION_GENERAL, 0, 5},                                        // 151
    {"smash", "smash", PROFESSION_WARRIOR, 20, 30},                            // 152
    {"frenzy", "frenzy", PROFESSION_WARRIOR, 30, 10},                          // 153
    {"stomp", "stomp", PROFESSION_GENERAL, 27, 30},                            // 154
    {"", "", PROFESSION_GENERAL, 0, 5},                                        // 155
    {"cleave", "cleave", PROFESSION_WARRIOR, 25, 30},                          // 156
    {"overrun", "overrun", PROFESSION_WARRIOR, 15, 10},                        // 157
    {"mass regeneration", "mass_regeneration", PROFESSION_MYSTIC, 15, 10},     // 158
    {"mass vitality", "mass_vitality", PROFESSION_MYSTIC, 11, 10},             // 159
    {"mass insight", "mass_insight", PROFESSION_MYSTIC, 6, 10},                // 160
    {"resist fire", "resist_fire", PROFESSION_MYSTIC, 0, 10},                  // 161
    {"resist cold", "resist_cold", PROFESSION_MYSTIC, 0, 10},                  // 162
    {"resist lightning", "resist_lightning", PROFESSION_MYSTIC, 0, 10},        // 163
    {"resist illusion", "resist_illusion", PROFESSION_MYSTIC, 0, 10},          // 164
    {"resist physical", "resist_physical", PROFESSION_MYSTIC, 0, 10},          // 165
    {"resist dark", "resist_dark", PROFESSION_MYSTIC, 0, 10},                  // 166
}};

constexpr SkillEntry UNUSED_SKILL{"", "", PROFESSION_GENERAL, 0, 10};

constexpr std::array<std::string_view, SPECIALIZATION_COUNT> SPECIALIZATION_NAMES = {
    "nothing",   "fire",     "cold",           "regeneration",   "protection",
    "animals",   "stealth",  "wild fighting",  "teleportation",  "illusion",
    "lightning", "guardian", "heavy fighting", "light fighting", "defending",
    "archery",   "darkness", "arcane",         "weapon mastery", "battle magic"};

} // namespace

const SkillEntry *skill_at(int index) {
    if (index < 0 || static_cast<std::size_t>(index) >= MAX_SKILLS) {
        return nullptr;
    }
    if (static_cast<std::size_t>(index) < DEFINED_SKILLS.size()) {
        return &DEFINED_SKILLS[static_cast<std::size_t>(index)];
    }
    return &UNUSED_SKILL;
}

std::string_view skill_name(int index) {
    const SkillEntry *entry = skill_at(index);
    return entry != nullptr ? entry->name : std::string_view{};
}

int find_skill_index_for_file_key(std::string_view key) {
    if (key.empty()) {
        return -1;
    }
    for (std::size_t index = 0; index < DEFINED_SKILLS.size(); ++index) {
        if (!DEFINED_SKILLS[index].name.empty() && DEFINED_SKILLS[index].file_key == key) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

std::string_view specialization_name(int specialization) {
    if (specialization < 0 || specialization >= SPECIALIZATION_COUNT) {
        return {};
    }
    return SPECIALIZATION_NAMES[static_cast<std::size_t>(specialization)];
}

std::optional<int> find_specialization_named(std::string_view name) {
    const std::string wanted = ascii::to_lower_copy(name);
    for (int index = 0; index < SPECIALIZATION_COUNT; ++index) {
        if (wanted == SPECIALIZATION_NAMES[static_cast<std::size_t>(index)]) {
            return index;
        }
    }
    return std::nullopt;
}

} // namespace rots::class_catalog
