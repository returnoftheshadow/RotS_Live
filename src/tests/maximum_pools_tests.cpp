// Pins the maximum hit points, mana and movement recalc_abilities gives a player, and the practice
// sessions a level allows.

#include "owned_character.h"
#include "rots/class_catalog/profession_points.h"
#include "server_new_character.h"
#include "spells.h"
#include "structs.h"
#include "utils.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <ostream>

namespace {

using new_character_tests::make_split;
using rots::class_catalog::ProfessionPoints;

// Everything about a player that decides the three maximums.
struct PoolCase {
    int race = RACE_HUMAN; // RACE_ number.
    int level = 1; // Whole level.
    int mini_level = 100; // Hundredths of a level.
    int constitution = 14; // Current constitution.
    int intelligence = 12; // Current intelligence.
    int will = 9; // Current will.
    int base_hit = 10; // Hit points before everything else.
    int base_mana = 40; // Mana before everything else.
    int base_move = 80; // Movement before everything else.
    int mage_level = 0; // Mage level.
    int ranger_level = 0; // Ranger level.
    int stealth = 0; // Knowledge of stealth.
    int travelling = 0; // Knowledge of travelling.
    int body_type = 1; // Body number; 2 hides skills.
    bool is_defender = false; // Specialized in defending.
    ProfessionPoints::Split points { }; // Points per profession.
};

std::ostream& operator<<(std::ostream& out, const PoolCase& player)
{
    return out << "race " << player.race << " level " << player.level << " mini-level " << player.mini_level
               << " constitution " << player.constitution << " base hit " << player.base_hit << " stealth "
               << player.stealth << " travelling " << player.travelling << " body " << player.body_type
               << " defender " << player.is_defender << " points " << player.points[1] << "/" << player.points[2]
               << "/" << player.points[3] << "/" << player.points[4];
}

// The three maximums.
struct Pools {
    int hit = 0; // Maximum hit points.
    int mana = 0; // Maximum mana.
    int move = 0; // Maximum movement.

    bool operator==(const Pools& other) const
    {
        return hit == other.hit && mana == other.mana && move == other.move;
    }
};

std::ostream& operator<<(std::ostream& out, const Pools& pools)
{
    return out << pools.hit << " " << pools.mana << " " << pools.move;
}

// Gives character everything in player.
void apply_case(const PoolCase& player, char_data* character)
{
    GET_RACE(character) = player.race;
    GET_LEVEL(character) = player.level;
    GET_MINI_LEVEL(character) = player.mini_level;
    GET_BODYTYPE(character) = player.body_type;
    character->tmpabilities.con = static_cast<signed char>(player.constitution);
    character->tmpabilities.intel = static_cast<signed char>(player.intelligence);
    character->tmpabilities.wil = static_cast<signed char>(player.will);
    character->constabilities.hit = player.base_hit;
    character->constabilities.mana = static_cast<sh_int>(player.base_mana);
    character->constabilities.move = static_cast<sh_int>(player.base_move);
    SET_PROF_LEVEL(PROF_MAGE, character, player.mage_level);
    SET_PROF_LEVEL(PROF_RANGER, character, player.ranger_level);
    for (int profession = PROF_MAGE; profession <= PROF_WARRIOR; ++profession) {
        GET_PROF_POINTS(profession, character) = player.points[profession];
    }
    character->knowledge[SKILL_STEALTH] = static_cast<byte>(player.stealth);
    character->knowledge[SKILL_TRAVELLING] = static_cast<byte>(player.travelling);
    utils::set_specialization(*character, player.is_defender ? game_types::PS_Defender : game_types::PS_None);
}

Pools pools_on_server(char_data* character)
{
    recalc_abilities(character);
    return { character->abilities.hit, character->abilities.mana, character->abilities.move };
}

Pools pools_on_server(const PoolCase& player)
{
    const owned_character character;
    apply_case(player, character);
    return pools_on_server(character.get());
}

// The rule written out a second time. Keep it independent of the component the server calls.
Pools expected_pools(const PoolCase& player)
{
    double weighted_points = 3.0 * player.points[4] + 2.0 * player.points[3] + player.points[2];
    if (player.race == RACE_ORC) {
        weighted_points = weighted_points * 4.0 / 7.0;
    }

    const int profession_strength = static_cast<int>(std::sqrt(weighted_points) * 200.0);
    const int capped_level = std::min(30, player.level);
    int hit = 10 + capped_level + player.base_hit * player.constitution / 20
        + (profession_strength * (player.constitution + 20) / 14) * std::min(3000, player.mini_level) / 100000;
    if (player.is_defender) {
        hit += hit / 10;
    }

    const int stealth = player.body_type == 2 ? 0 : player.stealth;
    hit = std::max(hit - (stealth * capped_level + stealth * 3) / 33, 10);

    int move = player.base_move + player.constitution + 20 + player.ranger_level + player.travelling / 4;
    if (player.race == RACE_WOOD || player.race == RACE_HIGH) {
        move += 15;
    }

    if (player.race == RACE_BEORNING) {
        move += 50;
    }
    return { hit, player.base_mana + player.intelligence + player.will / 2 + player.mage_level * 2, move };
}

} // namespace

TEST(MaximumPoolsOnTheServer, FollowTheRuleAcrossRacesLevelsAndSkills)
{
    constexpr std::array<int, 9> LEVELS = { 0, 1, 6, 29, 30, 31, 60, 91, 100 };
    constexpr std::array<int, 6> CONSTITUTIONS = { -3, 0, 1, 14, 25, 40 };
    constexpr std::array<int, 6> STEALTHS = { 0, 1, 50, 100, 251, 255 };
    const std::array<ProfessionPoints::Split, 5> splits = { make_split(0, 0, 0, 0), make_split(150, 0, 0, 0),
        make_split(37, 37, 37, 37), make_split(5, 0, 1, 74), make_split(170, 170, 170, 170) };

    const owned_character character;
    PoolCase player;
    for (player.race = 0; player.race <= 21; ++player.race) {
        for (const int level : LEVELS) {
            player.level = level;
            // One short of the level, exactly on it, and past the cap.
            for (const int mini_level : { std::max(0, level * 100 - 1), level * 100, 12345 }) {
                player.mini_level = mini_level;
                for (const int constitution : CONSTITUTIONS) {
                    player.constitution = constitution;
                    for (const int stealth : STEALTHS) {
                        player.stealth = stealth;
                        for (const ProfessionPoints::Split& split : splits) {
                            player.points = split;
                            // Vary what only adds to one pool along with the rest.
                            player.is_defender = (constitution + stealth) % 2 == 0;
                            player.body_type = stealth == 50 ? 2 : 1;
                            player.travelling = 255 - stealth;
                            player.mage_level = level % 31;
                            player.ranger_level = 30 - level % 31;
                            player.intelligence = constitution / 2;
                            player.will = 25 - constitution;
                            player.base_hit = stealth % 60;
                            apply_case(player, character);
                            ASSERT_EQ(pools_on_server(character.get()), expected_pools(player)) << player;
                        }
                    }
                }
            }
        }
    }
}

TEST(MaximumPoolsOnTheServer, GiveTheseMaximumsAtTheEdges)
{
    PoolCase player;
    player.points = make_split(5, 0, 1, 74);
    player.level = 30;
    player.mini_level = 3000;
    player.base_hit = 30;
    EXPECT_EQ(pools_on_server(player), (Pools { 279, 56, 114 }));

    PoolCase above_the_cap = player;
    above_the_cap.level = 31;
    above_the_cap.mini_level = 3100;
    EXPECT_EQ(pools_on_server(above_the_cap), (Pools { 279, 56, 114 }));

    PoolCase stealthy_defender = above_the_cap;
    stealthy_defender.is_defender = true;
    stealthy_defender.stealth = 100;
    EXPECT_EQ(pools_on_server(stealthy_defender), (Pools { 206, 56, 114 }));
}

// Body type 2 hides stealth from GET_RAW_SKILL. Travelling is read with GET_RAW_KNOWLEDGE.
TEST(MaximumPoolsOnTheServer, BodyTypeTwoHidesStealthButNotTravelling)
{
    PoolCase player;
    player.points = make_split(5, 0, 1, 74);
    player.level = 30;
    player.mini_level = 3000;
    const Pools without_skills = pools_on_server(player);

    player.stealth = 100;
    player.travelling = 100;
    const Pools with_skills = pools_on_server(player);
    EXPECT_EQ(with_skills.hit, without_skills.hit - 100);
    EXPECT_EQ(with_skills.move, without_skills.move + 25);

    player.body_type = 2;
    const Pools hidden_skills = pools_on_server(player);
    EXPECT_EQ(hidden_skills.hit, without_skills.hit);
    EXPECT_EQ(hidden_skills.move, without_skills.move + 25);
}

// A character without a knowledge table counts as knowing every skill at 80.
TEST(MaximumPoolsOnTheServer, AMissingKnowledgeTableReadsAsEighty)
{
    PoolCase player;
    player.points = make_split(5, 0, 1, 74);
    player.level = 30;
    player.mini_level = 3000;
    player.stealth = 80;
    player.travelling = 80;
    const Pools known_at_eighty = pools_on_server(player);

    const owned_character character;
    player.stealth = 0;
    player.travelling = 0;
    apply_case(player, character);
    byte* const knowledge = character->knowledge;
    character->knowledge = nullptr;
    const Pools without_table = pools_on_server(character.get());
    character->knowledge = knowledge;
    EXPECT_EQ(without_table, known_at_eighty);
}

// The two pools are stored in 16 bits.
TEST(MaximumPoolsOnTheServer, ManaAndMovementWrapPastSixteenBits)
{
    PoolCase player;
    player.base_mana = 32767;
    player.base_move = 32767;
    EXPECT_EQ(pools_on_server(player), (Pools { 18, -32753, -32735 }));
}

TEST(PracticeSessionsOnTheServer, FollowTheLevelTheLearningAndTheSessionsSpent)
{
    owned_character character;
    character->skills[1] = 4;
    character->skills[MAX_SKILLS - 1] = 7;
    for (int level = 0; level <= 100; ++level) {
        for (int learning = -5; learning <= 40; ++learning) {
            GET_LEVEL(character) = level;
            character->constabilities.lea = static_cast<signed char>(learning);
            character->tmpabilities.lea = 100; // Must not count.
            character->update_available_practice_sessions();
            const int earned = 10 + level * 3 + level * learning / 5;
            ASSERT_EQ(character->get_max_practice_count(), earned) << level << " " << learning;
            ASSERT_EQ(SPELLS_TO_LEARN(character), earned - 11) << level << " " << learning;
        }
    }
}
