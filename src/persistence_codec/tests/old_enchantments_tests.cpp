#include "rots/persistence_codec/old_enchantments.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

namespace {
using namespace rots::persistence_codec;

// Saved codes from the server's structs.h.
constexpr std::int32_t WEAPON = 5;
constexpr std::int32_t ARMOR = 9;
constexpr unsigned GLOW = 1U << 0;
constexpr unsigned MAGIC = 1U << 6;
constexpr unsigned ANTI_GOOD = 1U << 9;
constexpr unsigned ANTI_EVIL = 1U << 10;
constexpr std::int32_t APPLY_OB = 18;
constexpr std::int32_t NEUTRAL = 0;
constexpr std::int32_t GOOD = 1;
constexpr std::int32_t EVIL = 2;

constexpr std::int32_t PLAIN_SWORD = 1001;

// Returns a plain sword as the spell left it.
SavedObjectTraits enchanted_sword(unsigned caster_flags = 0)
{
    SavedObjectTraits sword;
    sword.item_number = PLAIN_SWORD;
    sword.extra_flags = MAGIC | caster_flags;
    sword.affects[0] = { APPLY_OB, 6 };
    return sword;
}

// Looks every number up as one prototype.
PrototypeLookup always(std::int32_t type, unsigned extra_flags = 0)
{
    return [type, extra_flags](std::int32_t) -> std::optional<PrototypeTraits> {
        return PrototypeTraits { type, extra_flags };
    };
}

// Expects an offensive bonus of 6 from a caster of that alignment.
void expect_alignment(
    const SavedObjectTraits& object, const PrototypeLookup& find_prototype, std::int32_t alignment)
{
    const std::optional<rots::persistence_dto::ObjectRecord::Enchantment> found = find_old_enchantment(object, find_prototype);
    ASSERT_TRUE(found);
    EXPECT_EQ(found->type, 1);
    EXPECT_EQ(found->amount, 6);
    EXPECT_EQ(found->alignment, alignment);
}

TEST(OldEnchantments, TheCastersAlignmentIsReadFromTheFlagsTheSpellLeft)
{
    const PrototypeLookup plain = always(WEAPON);
    const SavedObjectTraits neutral_sword = enchanted_sword();
    expect_alignment(neutral_sword, plain, NEUTRAL);
    const SavedObjectTraits good_sword = enchanted_sword(ANTI_EVIL);
    expect_alignment(good_sword, plain, GOOD);
    const SavedObjectTraits evil_sword = enchanted_sword(ANTI_GOOD | GLOW);
    expect_alignment(evil_sword, plain, EVIL);
}

TEST(OldEnchantments, AFlagThePrototypeHasIsNotTheCastersWhenBothAreSet)
{
    const SavedObjectTraits both = enchanted_sword(ANTI_GOOD | ANTI_EVIL);
    const PrototypeLookup anti_good_weapon = always(WEAPON, ANTI_GOOD);
    expect_alignment(both, anti_good_weapon, GOOD);
    const PrototypeLookup anti_evil_weapon = always(WEAPON, ANTI_EVIL);
    expect_alignment(both, anti_evil_weapon, EVIL);
    const PrototypeLookup both_flags_weapon = always(WEAPON, ANTI_GOOD | ANTI_EVIL);
    expect_alignment(both, both_flags_weapon, NEUTRAL);
    const PrototypeLookup plain_weapon = always(WEAPON);
    expect_alignment(both, plain_weapon, NEUTRAL);
    // A single flag is taken as the caster's even when the prototype has it.
    const SavedObjectTraits anti_good_sword = enchanted_sword(ANTI_GOOD);
    expect_alignment(anti_good_sword, anti_good_weapon, EVIL);
}

TEST(OldEnchantments, AnythingTheSpellWouldNotLeaveIsNotLookedUp)
{
    // An object the spell did not leave in an enchanted-weapon shape.
    struct PlainCase {
        // Case label included in assertion failure output.
        std::string name;
        // Saved object traits expected to be rejected without a prototype lookup.
        SavedObjectTraits object;
    };
    const SavedObjectTraits base_sword = enchanted_sword();
    std::vector<PlainCase> cases;
    cases.push_back({ "not magic", base_sword });
    cases.back().object.extra_flags = ANTI_EVIL;
    cases.push_back({ "already recorded", base_sword });
    cases.back().object.recorded_enchantments = 1;
    cases.push_back({ "plus five", base_sword });
    cases.back().object.affects[0].modifier = 5;
    cases.push_back({ "other attribute", base_sword });
    cases.back().object.affects[0].location = APPLY_OB + 1;
    cases.push_back({ "second affect", base_sword });
    cases.back().object.affects[1] = { 1, 1 };
    cases.push_back({ "second slot only", base_sword });
    std::swap(cases.back().object.affects[0], cases.back().object.affects[1]);
    for (const std::int32_t built_number : { 5039, 5410, 5614 }) {
        const std::string number_text = std::to_string(built_number);
        cases.push_back({ "built with the bonus " + number_text, base_sword });
        cases.back().object.item_number = built_number;
    }

    for (const PlainCase& plain_case : cases) {
        int lookups = 0;
        const std::optional<rots::persistence_dto::ObjectRecord::Enchantment> found = find_old_enchantment(plain_case.object,
            [&lookups](std::int32_t) -> std::optional<PrototypeTraits> {
                ++lookups;
                return PrototypeTraits { WEAPON, 0 };
            });
        EXPECT_FALSE(found) << plain_case.name;
        EXPECT_EQ(lookups, 0) << plain_case.name;
    }
}

TEST(OldEnchantments, OnlyAWeaponThatStillExistsCarriesOne)
{
    const SavedObjectTraits sword = enchanted_sword();
    const PrototypeLookup armor = always(ARMOR);
    const std::optional<rots::persistence_dto::ObjectRecord::Enchantment> armor_result = find_old_enchantment(sword, armor);
    EXPECT_FALSE(armor_result);
    std::int32_t looked_up = 0;
    const std::optional<rots::persistence_dto::ObjectRecord::Enchantment> missing_result = find_old_enchantment(sword,
        [&looked_up](std::int32_t item_number) -> std::optional<PrototypeTraits> {
            looked_up = item_number;
            return std::nullopt;
        });
    EXPECT_FALSE(missing_result);
    EXPECT_EQ(looked_up, PLAIN_SWORD);
}

TEST(OldEnchantments, AnEmptySecondSlotMayHoldAStrayModifier)
{
    SavedObjectTraits sword = enchanted_sword();
    sword.affects[1] = { 0, 3 };
    const PrototypeLookup weapon = always(WEAPON);
    expect_alignment(sword, weapon, NEUTRAL);
}

} // namespace
