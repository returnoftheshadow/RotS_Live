// Pins the damage, absorption and hit type the server gives weapons and armour.

#include "db.h"
#include "owned_character.h"
#include "rots/equipment_ratings/armor_absorb.h"
#include "rots/equipment_ratings/weapon_hit_type.h"
#include "spells.h"
#include "structs.h"
#include "utils.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <ostream>
#include <string>

int weapon_hit_type(int weapon_type);

namespace equipment_ratings = rots::equipment_ratings;

// The component's numbers are the server's.
static_assert(equipment_ratings::HIT_PLAIN == TYPE_HIT);
static_assert(equipment_ratings::HIT_BLUDGEON == TYPE_BLUDGEON);
static_assert(equipment_ratings::HIT_PIERCE == TYPE_PIERCE);
static_assert(equipment_ratings::HIT_SLASH == TYPE_SLASH);
static_assert(equipment_ratings::HIT_WHIP == TYPE_WHIP);
static_assert(equipment_ratings::HIT_SPEAR == TYPE_SPEARS);
static_assert(equipment_ratings::HIT_CLEAVE == TYPE_CLEAVE);
static_assert(equipment_ratings::HIT_FLAIL == TYPE_FLAIL);
static_assert(equipment_ratings::HIT_SMITE == TYPE_SMITE);
static_assert(equipment_ratings::HIT_CRUSH == TYPE_CRUSH);
static_assert(equipment_ratings::WEAR_BODY == ITEM_WEAR_BODY);
static_assert(equipment_ratings::WEAR_LEGS == ITEM_WEAR_LEGS);
static_assert(equipment_ratings::WEAR_ARMS == ITEM_WEAR_ARMS);

namespace {

// The numbers of a weapon that decide its damage.
struct WeaponCase {
    int offense = 0; // Offensive bonus.
    int parry = 0; // Parry bonus.
    int bulk = 3; // Bulk.
    int weapon_type = game_types::WT_STABBING; // Server weapon type number.
    int level = 20; // Object level.
    int weight = 500; // Hundredths of a pound.
};

std::ostream& operator<<(std::ostream& out, const WeaponCase& weapon)
{
    return out << "offense " << weapon.offense << " parry " << weapon.parry << " bulk " << weapon.bulk << " type "
               << weapon.weapon_type << " level " << weapon.level << " weight " << weapon.weight;
}

obj_data make_object(int item_type)
{
    obj_data object;
    clear_object(&object);
    object.obj_flags.type_flag = item_type;
    return object;
}

obj_data make_weapon(const WeaponCase& stats)
{
    obj_data weapon = make_object(ITEM_WEAPON);
    weapon.obj_flags.value[0] = stats.offense;
    weapon.obj_flags.value[1] = stats.parry;
    weapon.obj_flags.value[2] = stats.bulk;
    weapon.obj_flags.value[3] = stats.weapon_type;
    weapon.obj_flags.level = static_cast<ubyte>(stats.level);
    weapon.obj_flags.weight = stats.weight;
    return weapon;
}

int damage_on_server(const WeaponCase& stats)
{
    obj_data weapon = make_weapon(stats);
    return get_weapon_damage(&weapon);
}

// The rule written out a second time, for a weapon nobody carries whose speed divides nothing by
// zero. Keep it independent of the component the server calls.
int expected_damage(const WeaponCase& stats)
{
    if (stats.weapon_type == game_types::WT_BOW || stats.weapon_type == game_types::WT_CROSSBOW) {
        return stats.level / 3 + stats.offense + stats.bulk;
    }

    int parry = stats.parry;
    int offense = stats.offense;
    if (stats.weapon_type == 2) {
        parry += 8;
        offense -= 5;
    } else if (stats.weapon_type == 3 || stats.weapon_type == 4) {
        parry -= 2;
    } else if (stats.weapon_type == 6 || stats.weapon_type == 7) {
        parry += 3;
    }

    if (parry < -7) {
        parry = parry / 3 - 1;
    } else if (parry < 0) {
        parry = parry / 2;
    }
    if (parry > 5) {
        parry = parry * 2 - 5;
    }
    if (offense < -7) {
        offense = offense / 2 - 1;
    } else if (offense < 0) {
        offense = offense * 2 / 3;
    }
    offense = std::min(offense, 40);

    int damage = (40 + stats.level - parry) * (50 - offense) * 4 / 3;
    damage = damage * (20 - std::abs(stats.bulk - 3)) / 20;
    const int swing_speed = 100000000 / (std::max(stats.weight, 1) * (stats.bulk + 3));
    const int speed = 1000000 / (1000000 / swing_speed + 19);
    const int energy = static_cast<int>(std::sqrt(speed / 100) * 200.0) / 20;
    damage = damage / energy * 3;
    if (damage > 70) {
        damage = 70 + (damage - 70) * 3 / 4;
    }
    if (damage > 90) {
        damage = 90 + (damage - 90) * 3 / 4;
    }
    return damage;
}

// The numbers of a piece of armour that decide its absorption.
struct ArmorCase {
    int kind = 0; // Object value 0; -1 marks armour that absorbs nothing.
    int minimum = 0; // Smallest amount absorbed.
    int encumbrance = 0; // Encumbrance.
    int level = 0; // Object level.
    int weight = 0; // Hundredths of a pound.
    int wear = 0; // ITEM_WEAR_ bits.
};

std::ostream& operator<<(std::ostream& out, const ArmorCase& armor)
{
    return out << "kind " << armor.kind << " minimum " << armor.minimum << " encumbrance " << armor.encumbrance
               << " level " << armor.level << " weight " << armor.weight << " wear " << armor.wear;
}

int absorb_on_server(const ArmorCase& stats)
{
    obj_data armor = make_object(ITEM_ARMOR);
    armor.obj_flags.value[0] = stats.kind;
    armor.obj_flags.value[1] = stats.minimum;
    armor.obj_flags.value[2] = stats.encumbrance;
    armor.obj_flags.level = static_cast<ubyte>(stats.level);
    armor.obj_flags.weight = stats.weight;
    armor.obj_flags.wear_flags = stats.wear;
    return armor_absorb(&armor);
}

int expected_absorb(const ArmorCase& stats)
{
    if (stats.kind == -1) {
        return 0;
    }

    int divisor = 1;
    if ((stats.wear & ITEM_WEAR_BODY) != 0) {
        divisor = 3;
    } else if ((stats.wear & (ITEM_WEAR_ARMS | ITEM_WEAR_LEGS)) != 0) {
        divisor = 2;
    }

    const int burden = stats.encumbrance * 6 + stats.weight / divisor / 20;
    int points = stats.level + burden;
    if (burden < 30) {
        points += burden * (60 - burden) / 90;
    }
    if (stats.encumbrance != 0) {
        points += 3;
    }
    const int absorb = std::max(0, points - stats.minimum * 9);
    return absorb > 50 ? 100 - 2500 / absorb : absorb;
}

} // namespace

TEST(WeaponDamageOnTheServer, FollowsTheRuleForAnUncarriedWeapon)
{
    constexpr std::array<int, 9> BULKS = { -2, -1, 0, 1, 3, 4, 8, 23, 40 };
    constexpr std::array<int, 9> WEIGHTS = { 0, 1, 33, 100, 500, 1350, 5000, 20000, 23020 };
    constexpr std::array<int, 11> BONUSES = { -30, -10, -8, -7, -1, 0, 3, 5, 6, 40, 47 };
    WeaponCase weapon;
    for (weapon.weapon_type = -1; weapon.weapon_type <= 16; ++weapon.weapon_type) {
        for (const int bulk : BULKS) {
            weapon.bulk = bulk;
            for (const int weight : WEIGHTS) {
                weapon.weight = weight;
                for (const int offense : BONUSES) {
                    weapon.offense = offense;
                    for (const int parry : BONUSES) {
                        weapon.parry = parry;
                        for (const int level : { 0, 1, 20, 60, 255 }) {
                            weapon.level = level;
                            ASSERT_EQ(damage_on_server(weapon), expected_damage(weapon)) << weapon;
                        }
                    }
                }
            }
        }
    }
}

// Weight times (bulk + 3) reaches 990,100 before the speed falls to zero.
TEST(WeaponDamageOnTheServer, RatesTheHeaviestWeaponsThatStillHaveASpeed)
{
    WeaponCase weapon;
    weapon.weight = 165016;
    EXPECT_EQ(damage_on_server(weapon), 710);
    weapon.bulk = 8;
    weapon.weight = 90009;
    EXPECT_EQ(damage_on_server(weapon), 541);
}

// Bulk below -3 or a negative weight makes the swing speed negative, which still gives a number.
TEST(WeaponDamageOnTheServer, RatesWeaponsWithANegativeSwingSpeed)
{
    WeaponCase weapon;
    weapon.bulk = -4;
    weapon.weight = 100;
    EXPECT_EQ(damage_on_server(weapon), 33);
    weapon.weight = 500;
    EXPECT_EQ(damage_on_server(weapon), 27);
    weapon.bulk = 3;
    weapon.weight = -100;
    EXPECT_EQ(damage_on_server(weapon), 42);
}

// Each of these once divided by zero and stopped the server.
// The log line comes once in a run of the program, so --gtest_repeat fails from the second pass.
TEST(WeaponDamageOnTheServer, LogsAWeaponWithoutARatingAndGivesItNoDamage)
{
    WeaponCase weapon;
    weapon.bulk = -3;
    testing::internal::CaptureStderr();
    EXPECT_EQ(damage_on_server(weapon), 0);
    EXPECT_NE(testing::internal::GetCapturedStderr().find("has no damage rating (weight 500, bulk -3)"), std::string::npos);

    weapon.bulk = 3;
    weapon.weight = 165017;
    EXPECT_EQ(damage_on_server(weapon), 0);
    weapon.bulk = 8;
    weapon.weight = 90010;
    EXPECT_EQ(damage_on_server(weapon), 0);
    weapon.bulk = -4;
    weapon.weight = 1900;
    EXPECT_EQ(damage_on_server(weapon), 0);
}

TEST(WeaponDamageOnTheServer, StoresAWeightOfOneInAWeightlessWeapon)
{
    WeaponCase stats;
    stats.weight = 0;
    obj_data weapon = make_weapon(stats);
    EXPECT_EQ(get_weapon_damage(&weapon), 51);
    EXPECT_EQ(weapon.obj_flags.weight, 1);

    stats.weapon_type = game_types::WT_BOW;
    obj_data bow = make_weapon(stats);
    EXPECT_EQ(get_weapon_damage(&bow), 9);
    EXPECT_EQ(bow.obj_flags.weight, 0);
}

TEST(WeaponDamageOnTheServer, CarrierLowersTheLevelByTheirOwnLevelAndSkill)
{
    const owned_character carrier;
    for (const int weapon_type : { 3, 6, 11, 13 }) {
        for (const int carrier_level : { 1, 10, 20, 30 }) {
            for (const int skill : { 0, 30, 100, 251 }) {
                for (const int object_level : { 0, 7, 20, 21, 34, 60 }) {
                    GET_LEVEL(carrier) = carrier_level;
                    carrier->knowledge[weapon_skill_num(weapon_type)] = static_cast<byte>(skill);
                    WeaponCase stats;
                    stats.weapon_type = weapon_type;
                    stats.level = object_level;
                    obj_data weapon = make_weapon(stats);
                    weapon.carried_by = carrier;

                    if (weapon_type == game_types::WT_BOW) {
                        stats.level = std::min(object_level, carrier_level);
                    } else {
                        const int limit = carrier_level * 4 / 3 + 7;
                        if (object_level > limit) {
                            stats.level -= (object_level - carrier_level * 4 / 3 - 7) * 2 / 3;
                        }
                        stats.level = stats.level * skill / 100;
                    }
                    ASSERT_EQ(get_weapon_damage(&weapon), expected_damage(stats))
                        << stats << " carrier " << carrier_level << " skill " << skill;
                }
            }
        }
    }
}

TEST(WeaponDamageOnTheServer, AnythingButAWeaponDoesOne)
{
    obj_data armor = make_object(ITEM_ARMOR);
    testing::internal::CaptureStderr();
    EXPECT_EQ(get_weapon_damage(&armor), 1);
    EXPECT_NE(testing::internal::GetCapturedStderr().find("Calculating damage for non-weapon!"), std::string::npos);
}

TEST(ArmorAbsorbOnTheServer, FollowsTheRuleForEverySlotAndWeight)
{
    constexpr std::array<int, 7> WEARS = { 0, ITEM_WEAR_BODY, ITEM_WEAR_ARMS, ITEM_WEAR_LEGS,
        ITEM_WEAR_BODY | ITEM_WEAR_ARMS, ITEM_WEAR_ARMS | ITEM_WEAR_LEGS, ITEM_WEAR_HEAD };
    ArmorCase armor;
    for (const int wear : WEARS) {
        armor.wear = wear;
        for (armor.encumbrance = -3; armor.encumbrance <= 12; ++armor.encumbrance) {
            for (const int weight : { -400, 0, 19, 20, 399, 600, 1799, 3000, 50000 }) {
                armor.weight = weight;
                for (const int minimum : { -20, -1, 0, 1, 4, 9 }) {
                    armor.minimum = minimum;
                    for (const int level : { 0, 1, 20, 60, 255 }) {
                        armor.level = level;
                        for (const int kind : { -2, -1, 0, 3 }) {
                            armor.kind = kind;
                            ASSERT_EQ(absorb_on_server(armor), expected_absorb(armor)) << armor;
                        }
                    }
                }
            }
        }
    }
}

TEST(WeaponHitTypeOnTheServer, EachWeaponTypeHasItsHit)
{
    constexpr std::array<int, 15> HIT_TYPES = { TYPE_WHIP, TYPE_WHIP, TYPE_WHIP, TYPE_SLASH, TYPE_SLASH, TYPE_FLAIL,
        TYPE_CRUSH, TYPE_BLUDGEON, TYPE_CLEAVE, TYPE_CLEAVE, TYPE_SPEARS, TYPE_PIERCE, TYPE_SMITE, TYPE_BLUDGEON,
        TYPE_BLUDGEON };
    for (int weapon_type = 0; weapon_type < 15; ++weapon_type) {
        EXPECT_EQ(weapon_hit_type(weapon_type), HIT_TYPES[weapon_type]) << weapon_type;
    }
    for (const int weapon_type : { -1, 15, 255 }) {
        EXPECT_EQ(weapon_hit_type(weapon_type), TYPE_HIT) << weapon_type;
    }
}
