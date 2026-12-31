#include "rots/equipment_ratings/armor_absorb.h"

#include <gtest/gtest.h>

#include <limits>
#include <optional>

namespace rots::equipment_ratings {
namespace {

    TEST(ArmorAbsorb, AddsTheLevelTheBurdenAndTheLightArmourBonus)
    {
        ArmorStats armor;
        armor.level = 20;
        EXPECT_EQ(armor_absorb_percent(armor), 20);
        // Encumbrance 1 is a burden of 6: 6 * 54 / 90 is 3 more, and any encumbrance adds 3.
        armor.encumbrance = 1;
        EXPECT_EQ(armor_absorb_percent(armor), 20 + 6 + 3 + 3);
        armor.minimum_absorb = 2;
        EXPECT_EQ(armor_absorb_percent(armor), 20 + 6 + 3 + 3 - 18);
    }

    TEST(ArmorAbsorb, SpreadsTheWeightOverTheBodyThenTheLimbs)
    {
        ArmorStats armor;
        armor.weight = 3600;
        // Burdens of 180, 90 and 60; past 50 the rating nears 100 without reaching it.
        EXPECT_EQ(armor_absorb_percent(armor), 100 - 2500 / 180);
        armor.wear = WEAR_ARMS;
        EXPECT_EQ(armor_absorb_percent(armor), 100 - 2500 / 90);
        armor.wear = WEAR_LEGS;
        EXPECT_EQ(armor_absorb_percent(armor), 100 - 2500 / 90);
        armor.wear = WEAR_BODY | WEAR_ARMS;
        EXPECT_EQ(armor_absorb_percent(armor), 100 - 2500 / 60);
    }

    TEST(ArmorAbsorb, StaysFromZeroToOneHundred)
    {
        ArmorStats armor;
        armor.minimum_absorb = 5;
        EXPECT_EQ(armor_absorb_percent(armor), 0);
        armor.minimum_absorb = 0;
        armor.level = 50;
        EXPECT_EQ(armor_absorb_percent(armor), 50);
        armor.level = 51;
        EXPECT_EQ(armor_absorb_percent(armor), 51);
        armor.encumbrance = std::numeric_limits<int>::max();
        EXPECT_EQ(armor_absorb_percent(armor), 100);
    }

    TEST(ArmorAbsorb, AKindOfMinusOneAbsorbsNothing)
    {
        ArmorStats armor;
        armor.kind = -1;
        armor.level = 60;
        EXPECT_EQ(armor_absorb_percent(armor), 0);
    }

    TEST(ArmorAbsorb, GivesNothingWhenTheBonusOverflows)
    {
        ArmorStats armor;
        armor.encumbrance = std::numeric_limits<int>::min();
        EXPECT_EQ(armor_absorb_percent(armor), std::nullopt);
    }

} // namespace
} // namespace rots::equipment_ratings
