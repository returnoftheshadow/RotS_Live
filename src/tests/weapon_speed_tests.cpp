// Tests for weapon swing speed, attack energy regen, and melee weapon damage.

#include "../spells.h"
#include "../structs.h"
#include "../utils.h"
#include "ObjFlagDataBuilder.h"

#include <gtest/gtest.h>

namespace {

constexpr int WEAPON_LEVEL = 20;

obj_data make_weapon(int weight, int bulk, game_types::weapon_type weapon_type = game_types::WT_SLASHING)
{
    obj_data weapon {};
    weapon.obj_flags = builders::ObjFlagDataBuilder()
                           .setObCoef(0)
                           .setParryCoef(0)
                           .setBulk(bulk)
                           .setLevel(WEAPON_LEVEL)
                           .setWeight(weight)
                           .setWeaponType(weapon_type)
                           .build();
    weapon.obj_flags.type_flag = ITEM_WEAPON;
    return weapon;
}

// Test fixture for a level 20 human wielding one weapon (20 STR, 20 DEX, 20 CON).
class Wielder {
public:
    explicit Wielder(const obj_data& weapon)
        : m_weapon(weapon)
    {
        m_character.profs = &m_professions;
        m_character.player.race = RACE_HUMAN;
        m_character.player.level = 20;
        m_character.tmpabilities.str = 20;
        m_character.tmpabilities.dex = 20;
        m_character.tmpabilities.con = 20;
        m_character.equipment[WIELD] = &m_weapon;
    }

    Wielder(const Wielder&) = delete;
    Wielder& operator=(const Wielder&) = delete;

    char_data& character() { return m_character; }

    int recalculated_energy_regen()
    {
        recalc_abilities(&m_character);
        return GET_ENE_REGEN(&m_character);
    }

private:
    char_data m_character {}; // Character under test whose attack speed is recalculated.
    char_prof_data m_professions {}; // Zeroed profession data attached to m_character.
    obj_data m_weapon; // Weapon equipped in m_character's wield slot.
};

// Weight and bulk pair describing a melee weapon's physical profile.
struct WeaponShape {
    int weight; // Weapon weight in 1/100 lb.
    int bulk; // Weapon bulk rating (value[2]).
};

// Unswingable weapon profiles: zero divisor (bulk -3), extreme weight/bulk that zeroes swing
// speed or overflows 32-bit math, and negative bulk that cancels base speed.
constexpr WeaponShape UNUSABLE_SHAPES[] = {
    { 500, -3 },
    { 1, -3 },
    { 200000000, 3 },
    { 100000001, 8 },
    { 2147483647, 2147483647 },
    { 1900, -4 },
};

TEST(WeaponDamage, KeepsDamageOfUsableWeapons)
{
    // One row in the weapon damage table below.
    struct Case {
        WeaponShape shape; // Weapon weight and bulk under test.
        int damage; // Expected get_weapon_damage() result.
    };
    const Case cases[] = {
        { { 0, 3 }, 51 },
        { { 100, 0 }, 48 },
        { { 300, 1 }, 60 },
        { { 500, 3 }, 80 },
        { { 1000, 4 }, 96 },
        { { 2500, 8 }, 123 },
        { { 10000, 3 }, 205 },
        { { 165016, 3 }, 720 },
        { { 90009, 8 }, 548 },
        { { 100, -2 }, 39 },
        { { 100, -4 }, 33 },
        { { 500, -4 }, 27 },
    };

    for (const Case& expected : cases) {
        obj_data weapon = make_weapon(expected.shape.weight, expected.shape.bulk);
        EXPECT_EQ(get_weapon_damage(&weapon), expected.damage)
            << "weight " << expected.shape.weight << ", bulk " << expected.shape.bulk;
    }
}

TEST(WeaponSpeed, LightWeaponUsesDexterityWhenItBeatsStrength)
{
    Wielder wielder(make_weapon(300, 1));
    wielder.character().tmpabilities.str = 14;
    wielder.character().tmpabilities.dex = 24;

    EXPECT_EQ(wielder.recalculated_energy_regen(), 166);
}

// Bulk 3 is the last at which dexterity counts.
TEST(WeaponSpeed, DexterityStopsCountingAtBulkFour)
{
    Wielder light(make_weapon(300, 3));
    light.character().tmpabilities.str = 10;
    light.character().tmpabilities.dex = 25;
    EXPECT_EQ(light.recalculated_energy_regen(), 128);

    Wielder heavy(make_weapon(300, 4));
    heavy.character().tmpabilities.str = 10;
    heavy.character().tmpabilities.dex = 25;
    EXPECT_EQ(heavy.recalculated_energy_regen(), 100);
}

// Both hands double the strength before dexterity is weighed against it.
TEST(WeaponSpeed, BothHandsDoubleTheStrengthOfALightWeapon)
{
    Wielder wielder(make_weapon(300, 1));
    wielder.character().specials.affected_by = AFF_TWOHANDED;
    wielder.character().tmpabilities.str = 14;
    wielder.character().tmpabilities.dex = 24;

    EXPECT_EQ(wielder.recalculated_energy_regen(), 176);
}

// Stealth raises the speed half as much as attack does.
TEST(WeaponSpeed, AttackAndStealthRaiseTheSpeed)
{
    byte knowledge[MAX_SKILLS] = {};
    Wielder wielder(make_weapon(500, 3));
    wielder.character().knowledge = knowledge;

    knowledge[SKILL_ATTACK] = 90;
    EXPECT_EQ(wielder.recalculated_energy_regen(), 111);

    knowledge[SKILL_STEALTH] = 60;
    EXPECT_EQ(wielder.recalculated_energy_regen(), 113);

    knowledge[SKILL_ATTACK] = 0;
    EXPECT_EQ(wielder.recalculated_energy_regen(), 105);

    wielder.character().knowledge = nullptr;
}

// Guards against dividing by zero on unswingable weapons.
TEST(WeaponDamage, GivesNoDamageForWeaponsThatCannotBeSwung)
{
    for (const WeaponShape& shape : UNUSABLE_SHAPES) {
        obj_data weapon = make_weapon(shape.weight, shape.bulk);
        EXPECT_EQ(get_weapon_damage(&weapon), 0)
            << "weight " << shape.weight << ", bulk " << shape.bulk;
    }
}

TEST(WeaponDamage, GivesNoDamageJustPastTheHeaviestUsableWeight)
{
    obj_data one_handed_weapon = make_weapon(165017, 3);
    obj_data two_handed_weapon = make_weapon(90010, 8);

    EXPECT_EQ(get_weapon_damage(&one_handed_weapon), 0);
    EXPECT_EQ(get_weapon_damage(&two_handed_weapon), 0);
}

TEST(WeaponSpeed, KeepsEnergyRegenOfUsableWeapons)
{
    // One row in the attack energy regen table below.
    struct Case {
        WeaponShape shape; // Weapon weight and bulk under test.
        int one_handed; // Expected ENE_regen when wielded one-handed.
        int two_handed; // Expected ENE_regen when wielded two-handed.
    };
    const Case cases[] = {
        { { 0, 3 }, 242, 242 },
        { { 100, 0 }, 208, 223 },
        { { 300, 1 }, 155, 185 },
        { { 500, 3 }, 113, 145 },
        { { 1000, 4 }, 79, 106 },
        { { 2500, 8 }, 41, 58 },
        { { 10000, 3 }, 28, 40 },
        { { 165016, 3 }, 0, 0 },
        { { 90009, 8 }, 0, 0 },
        { { 100, -2 }, 229, 235 },
    };

    for (const Case& expected : cases) {
        const obj_data weapon = make_weapon(expected.shape.weight, expected.shape.bulk);

        Wielder one_handed(weapon);
        EXPECT_EQ(one_handed.recalculated_energy_regen(), expected.one_handed)
            << "one-handed, weight " << expected.shape.weight << ", bulk " << expected.shape.bulk;

        Wielder two_handed(weapon);
        two_handed.character().specials.affected_by = AFF_TWOHANDED;
        EXPECT_EQ(two_handed.recalculated_energy_regen(), expected.two_handed)
            << "two-handed, weight " << expected.shape.weight << ", bulk " << expected.shape.bulk;
    }
}

TEST(WeaponSpeed, NeverSwingsWeaponsThatCannotBeSwung)
{
    for (const WeaponShape& shape : UNUSABLE_SHAPES) {
        Wielder wielder(make_weapon(shape.weight, shape.bulk));
        EXPECT_EQ(wielder.recalculated_energy_regen(), 0)
            << "weight " << shape.weight << ", bulk " << shape.bulk;
    }
}

// Heavy dexterity penalties from worn gear can drop a wielder's base speed (null_speed) to 0.
TEST(WeaponSpeed, NeverSwingsWhenTheWielderHasNoSpeed)
{
    byte knowledge[MAX_SKILLS] = {};
    knowledge[SKILL_ATTACK] = 30;
    Wielder wielder(make_weapon(500, 3));
    wielder.character().knowledge = knowledge;
    wielder.character().tmpabilities.dex = -40;

    EXPECT_EQ(wielder.recalculated_energy_regen(), 0);

    wielder.character().knowledge = nullptr;
}

} // namespace
