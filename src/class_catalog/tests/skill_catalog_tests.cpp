#include "rots/class_catalog/skill_catalog.h"

#include "rots/class_catalog/profession_points.h"

#include <gtest/gtest.h>

#include <optional>

namespace rots::class_catalog {
namespace {

    TEST(SkillCatalog, ResolvesKnownFileKeysAndRejectsUnknownOrEmptySlots)
    {
        EXPECT_EQ(find_skill_index_for_file_key("magic_missile"), 71);
        EXPECT_EQ(skill_name(71), "magic missile");
        EXPECT_EQ(find_skill_index_for_file_key("travelling"), SKILL_TRAVELLING);
        EXPECT_EQ(find_skill_index_for_file_key("stealth"), SKILL_STEALTH);
        EXPECT_EQ(find_skill_index_for_file_key("trash"), 125);
        EXPECT_EQ(find_skill_index_for_file_key("Trash"), std::nullopt);
        EXPECT_EQ(find_skill_index_for_file_key("magic missile"), std::nullopt);
        EXPECT_EQ(find_skill_index_for_file_key("skill_130"), std::nullopt);
        EXPECT_EQ(find_skill_index_for_file_key(""), std::nullopt);
        EXPECT_EQ(skill_name(130), "");
        EXPECT_EQ(skill_name(255), "");
        EXPECT_EQ(skill_name(-1), "");
        EXPECT_EQ(skill_name(256), "");
    }

    TEST(SkillCatalog, ExposesMetadataForDefinedAndUnusedSlots)
    {
        const SkillEntry* const missile = skill_at(71);
        ASSERT_NE(missile, nullptr);
        EXPECT_EQ(missile->profession, PROFESSION_MAGE);
        EXPECT_EQ(missile->level, 0);
        EXPECT_EQ(missile->learn_diff, 10);

        const SkillEntry* const unused = skill_at(200);
        ASSERT_NE(unused, nullptr);
        EXPECT_TRUE(unused->name.empty());
        EXPECT_EQ(unused->learn_diff, 10);

        const SkillEntry* const last_defined = skill_at(166);
        ASSERT_NE(last_defined, nullptr);
        EXPECT_EQ(last_defined->name, "resist dark");

        const SkillEntry* const first_unused = skill_at(167);
        ASSERT_NE(first_unused, nullptr);
        EXPECT_TRUE(first_unused->name.empty());
        EXPECT_EQ(first_unused->learn_diff, 10);

        EXPECT_EQ(skill_name(126), "trash");
        EXPECT_EQ(find_skill_index_for_file_key("trash"), 125);

        EXPECT_EQ(skill_at(-1), nullptr);
        EXPECT_EQ(skill_at(static_cast<int>(MAX_SKILLS)), nullptr);
    }

    TEST(SkillCatalog, ResolvesSpecializationsCaseInsensitively)
    {
        EXPECT_EQ(find_specialization_named("nothing"), 0);
        EXPECT_EQ(find_specialization_named("Wild Fighting"), 7);
        EXPECT_EQ(find_specialization_named("DEFENDING"), SPECIALIZATION_DEFENDER);
        EXPECT_EQ(find_specialization_named("battle magic"), 19);
        const std::optional<int> unknown = find_specialization_named("juggling");
        EXPECT_FALSE(unknown.has_value());
        EXPECT_EQ(specialization_name(SPECIALIZATION_DEFENDER), "defending");
        EXPECT_EQ(specialization_name(-1), "");
        EXPECT_EQ(specialization_name(SPECIALIZATION_COUNT), "");
    }

} // namespace
} // namespace rots::class_catalog
