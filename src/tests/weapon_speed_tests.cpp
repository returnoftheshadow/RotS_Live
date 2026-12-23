// Tests for the weapon speed formula behind get_weapon_damage() and recalc_abilities().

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

// A level 20 human player with 20 strength and 20 dexterity, wielding one weapon.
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
    char_data m_character {}; // the player whose attack speed is worked out
    char_prof_data m_professions {}; // m_character's professions, all at zero
    obj_data m_weapon; // the weapon in m_character's hand
};

struct WeaponShape {
    int weight; // in 1/100 lb
    int bulk;
};

// Shapes whose weight * (bulk + 3) is zero, too large to give any speed, or negative enough to
// cancel the wielder's own speed limit.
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
    struct Case {
        WeaponShape shape;
        int damage;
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

// Before the check for a zero speed, each of these divided by zero and stopped the server.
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
    struct Case {
        WeaponShape shape;
        int one_handed;
        int two_handed;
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

// Dexterity lowered far enough by worn items brings the wielder's own limit to exactly 0.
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

TEST(WeaponSpeed, CombinedSpeedIsZeroWhenTheTermsCancel)
{
    // 1000000 / 225 / 225 is 19, and so is 1000000 / 52000.
    EXPECT_EQ(combined_swing_speed(-52000, 225), 0);
}

} // namespace
