#include "../char_utils.h"
#include "../handler.h"
#include "../object_utils.h"
#include "../spells.h"
#include "../utils.h"
#include "rots/clocks/world_clock.h"
#include <chrono>
#include <gtest/gtest.h>

namespace utils {
int get_race_perception(const char_data& character);
}

namespace {

struct CharUtilsTestContext {
    char_data character{};
    char_prof_data profs{};
    byte skills[MAX_SKILLS]{};
    byte knowledge[MAX_SKILLS]{};

    CharUtilsTestContext()
    {
        character.profs = &profs;
        character.skills = skills;
        character.knowledge = knowledge;
        character.player.name = const_cast<char*>("player-name");
        character.player.short_descr = const_cast<char*>("mob-name");
    }
};

affected_type make_affect(int type, int duration, affected_type* next = nullptr)
{
    affected_type affect{};
    affect.type = type;
    affect.duration = duration;
    affect.next = next;
    return affect;
}

obj_data make_object(int type_flag, int weight = 0, int bulk = 0)
{
    obj_data object{};
    object.obj_flags.type_flag = type_flag;
    object.obj_flags.weight = weight;
    object.obj_flags.value[2] = bulk;
    return object;
}

} // namespace

TEST(CharUtils, UsesDefaultCombatModesWhenCallersPassNonPositiveValues) {
    CharUtilsTestContext context;

    utils::set_tactics(context.character, 0);
    utils::set_shooting(context.character, -2);
    utils::set_casting(context.character, 0);

    EXPECT_EQ(utils::get_tactics(context.character), TACTICS_NORMAL)
        << "Expected invalid tactics values to fall back to normal tactics.";
    EXPECT_EQ(utils::get_shooting(context.character), SHOOTING_NORMAL)
        << "Expected invalid shooting values to fall back to normal shooting.";
    EXPECT_EQ(utils::get_casting(context.character), CASTING_NORMAL)
        << "Expected invalid casting values to fall back to normal casting.";
}

TEST(CharUtils, IgnoresCombatModeUpdatesForNpcCharacters) {
    CharUtilsTestContext context;
    context.character.specials2.act = MOB_ISNPC;

    utils::set_tactics(context.character, TACTICS_BERSERK);
    utils::set_shooting(context.character, SHOOTING_FAST);
    utils::set_casting(context.character, CASTING_FAST);

    EXPECT_EQ(utils::get_tactics(context.character), 0)
        << "Expected NPCs to report no player tactics state.";
    EXPECT_EQ(utils::get_shooting(context.character), 0)
        << "Expected NPCs to report no player shooting state.";
    EXPECT_EQ(utils::get_casting(context.character), 0)
        << "Expected NPCs to report no player casting state.";
}

TEST(CharUtils, ReadsValidConditionsAndReturnsZeroOutsideTheArray) {
    CharUtilsTestContext context;
    char_special2_data& specials = context.character.specials2;
    // Nonzero neighbors keep an unchecked read from looking like the expected zero.
    specials.perception = 55;
    specials.mini_level = 73;
    specials.conditions[DRUNK] = 3;
    specials.conditions[FULL] = 42;
    specials.conditions[THIRST] = 17;

    EXPECT_EQ(utils::get_condition(context.character, DRUNK), 3);
    EXPECT_EQ(utils::get_condition(context.character, FULL), 42);
    EXPECT_EQ(utils::get_condition(context.character, THIRST), 17);
    EXPECT_EQ(utils::get_condition(context.character, -1), 0);
    EXPECT_EQ(utils::get_condition(context.character, 3), 0);
}

TEST(CharUtils, ReturnsPlayerNameForPlayersAndShortDescriptionForNpcs) {
    CharUtilsTestContext player_context;
    CharUtilsTestContext npc_context;
    npc_context.character.specials2.act = MOB_ISNPC;

    EXPECT_STREQ(utils::get_name(player_context.character), "player-name");
    EXPECT_STREQ(utils::get_name(npc_context.character), "mob-name");
}

TEST(CharUtils, NameOrSomeoneGivesTheNameOrAPlaceholderWhenThereIsNone) {
    CharUtilsTestContext named_context;
    EXPECT_STREQ(utils::get_name_or_someone(named_context.character), "player-name");

    CharUtilsTestContext unnamed_context;
    unnamed_context.character.player.name = nullptr;
    EXPECT_STREQ(utils::get_name_or_someone(unnamed_context.character), utils::UNNAMED_CHARACTER_NAME);

    char empty_name[] = "";
    unnamed_context.character.player.name = empty_name;
    EXPECT_STREQ(utils::get_name_or_someone(unnamed_context.character), utils::UNNAMED_CHARACTER_NAME);
}

TEST(CharUtils, ReturnsCharacterLevelForGeneralOrInvalidProfessionQueries) {
    CharUtilsTestContext context;
    context.character.player.level = 31;
    context.profs.prof_level[PROF_MAGE] = 18;

    EXPECT_EQ(utils::get_prof_level(PROF_GENERAL, context.character), 31);
    EXPECT_EQ(utils::get_prof_level(MAX_PROFS + 1, context.character), 31)
        << "Expected invalid profession lookups to fall back to character level.";
}

TEST(CharUtils, StoresProfessionLevelsForPlayerCharactersOnly) {
    CharUtilsTestContext player_context;
    CharUtilsTestContext npc_context;
    npc_context.character.specials2.act = MOB_ISNPC;

    utils::set_prof_level(PROF_MAGE, player_context.character, 22);
    utils::set_prof_level(PROF_MAGE, npc_context.character, 29);

    EXPECT_EQ(utils::get_prof_level(PROF_MAGE, player_context.character), 22);
    EXPECT_EQ(utils::get_prof_level(PROF_MAGE, npc_context.character), 0)
        << "Expected NPC profession writes to be ignored by the player-only setter.";
}

TEST(CharUtils, ComputesCarryLimitsFromCurrentStatsAndLevel) {
    CharUtilsTestContext context;
    context.character.tmpabilities.str = 12;
    context.character.tmpabilities.dex = 9;
    context.character.player.level = 14;

    EXPECT_EQ(utils::get_carry_weight_limit(context.character), 14000);
    EXPECT_EQ(utils::get_carry_item_limit(context.character), 16);
}

TEST(CharUtils, RecognizesTwoHandedFlagFromAffectedBits) {
    CharUtilsTestContext context;
    context.character.specials.affected_by = AFF_TWOHANDED;

    EXPECT_TRUE(utils::is_twohanded(context.character))
        << "Expected the two-handed helper to mirror the affected flag bit.";
}

TEST(CharUtils, AppliesConfusePenaltyToKnowledgeAndSkillLookups) {
    CharUtilsTestContext context;
    context.character.specials.affected_by = AFF_CONFUSE;
    context.knowledge[SKILL_SWIPE] = 80;

    affected_type confuse = make_affect(SPELL_CONFUSE, 8);
    context.character.affected = &confuse;

    EXPECT_EQ(utils::get_knowledge(context.character, SKILL_SWIPE), 74)
        << "Expected confusion to reduce knowledge by the affect-derived modifier.";
    EXPECT_EQ(utils::get_skill(context.character, SKILL_SWIPE), 68)
        << "Expected skill lookup to apply confusion on top of the raw-skill source.";
}

TEST(CharUtils, FindsMatchingSpellAffectAndReturnsNullWhenMissing) {
    CharUtilsTestContext context;
    affected_type tail = make_affect(SPELL_ARMOR, 3);
    affected_type head = make_affect(SPELL_CONFUSE, 5, &tail);
    context.character.affected = &head;

    EXPECT_EQ(utils::is_affected_by_spell(context.character, SPELL_CONFUSE), &head);
    EXPECT_EQ(utils::is_affected_by_spell(context.character, SPELL_HAZE), nullptr)
        << "Expected spell-affect lookup to return null when the spell is absent.";
}

TEST(CharUtils, CapsBalancedStrengthByRaceAndLeavesUnknownRacesUntouched) {
    CharUtilsTestContext hobbit_context;
    hobbit_context.character.player.race = RACE_HOBBIT;
    hobbit_context.character.tmpabilities.str = 25;

    CharUtilsTestContext unknown_context;
    unknown_context.character.player.race = 99;
    unknown_context.character.tmpabilities.str = 25;

    EXPECT_EQ(utils::get_bal_strength(hobbit_context.character), 22);
    EXPECT_EQ(utils::get_bal_strength(unknown_context.character), 25);
}

TEST(CharUtils, RecognizesEvilRaceFamilies) {
    CharUtilsTestContext magus_context;
    magus_context.character.player.race = RACE_MAGUS;

    CharUtilsTestContext human_context;
    human_context.character.player.race = RACE_HUMAN;

    EXPECT_TRUE(utils::is_evil_race(magus_context.character));
    EXPECT_FALSE(utils::is_evil_race(human_context.character));
}

TEST(CharUtils, UsesStoredEncumbranceAndWeightsForNonSpecialists) {
    CharUtilsTestContext context;
    context.character.specials.encumb_weight = 321;
    context.character.specials.worn_weight = 654;
    context.character.points.encumb = 7;
    context.character.specials2.leg_encumb = 8;

    EXPECT_EQ(utils::get_encumbrance_weight(context.character), 321);
    EXPECT_EQ(utils::get_worn_weight(context.character), 654);
    EXPECT_EQ(utils::get_encumbrance(context.character), 7);
    EXPECT_EQ(utils::get_leg_encumbrance(context.character), 8);
}

TEST(CharUtils, RecalculatesHeavyFightingEncumbranceAndWeightsFromEquipment) {
    CharUtilsTestContext context;
    context.profs.specialization = static_cast<int>(game_types::PS_HeavyFighting);

    obj_data body = make_object(ITEM_ARMOR, 1200, 4);
    obj_data weapon = make_object(ITEM_WEAPON, 400, 5);
    context.character.equipment[WEAR_BODY] = &body;
    context.character.equipment[WIELD] = &weapon;

    EXPECT_EQ(utils::get_encumbrance_weight(context.character), 1350);
    EXPECT_EQ(utils::get_worn_weight(context.character), 1350);
    EXPECT_EQ(utils::get_encumbrance(context.character), 5);
}

TEST(CharUtils, RecalculatesLightFightingEncumbranceAndWeightsFromEquipment) {
    CharUtilsTestContext context;
    context.profs.specialization = static_cast<int>(game_types::PS_LightFighting);

    obj_data body = make_object(ITEM_ARMOR, 300, 3);
    obj_data weapon = make_object(ITEM_WEAPON, 250, 4);
    context.character.equipment[WEAR_BODY] = &body;
    context.character.equipment[WIELD] = &weapon;

    EXPECT_EQ(utils::get_encumbrance_weight(context.character), 160);
    EXPECT_EQ(utils::get_worn_weight(context.character), 160);
    EXPECT_EQ(utils::get_encumbrance(context.character), 4);
}

TEST(CharUtils, ComputesSkillAndDodgePenaltiesFromEncumbranceAndStrength) {
    CharUtilsTestContext context;
    context.character.tmpabilities.str = 20;
    context.character.specials.encumb_weight = 400;
    context.character.points.encumb = 5;
    context.character.specials.worn_weight = 300;
    context.character.specials2.leg_encumb = 4;

    EXPECT_EQ(utils::get_skill_penalty(context.character), 2);
    EXPECT_EQ(utils::get_dodge_penalty(context.character), 4);
}

TEST(CharUtils, ReturnsPlayerIdnumAndNpcSentinel) {
    CharUtilsTestContext player_context;
    player_context.character.specials2.idnum = 4444;

    CharUtilsTestContext npc_context;
    npc_context.character.specials2.act = MOB_ISNPC;
    npc_context.character.specials2.idnum = 9999;

    EXPECT_EQ(utils::get_idnum(player_context.character), 4444);
    EXPECT_EQ(utils::get_idnum(npc_context.character), -1);
}

TEST(CharUtils, CapsRankingTierAtFour) {
    EXPECT_EQ(utils::get_ranking_tier(3), 3);
    EXPECT_EQ(utils::get_ranking_tier(9), 4);
}

TEST(CharUtils, UsesKnowledgeFallbackForRawKnowledgeAndRawSkill) {
    CharUtilsTestContext context;
    context.character.player.bodytype = 1;
    context.knowledge[SKILL_SWIPE] = 61;

    EXPECT_EQ(utils::get_raw_knowledge(context.character, SKILL_SWIPE), 61);
    EXPECT_EQ(utils::get_raw_skill(context.character, SKILL_SWIPE), 61);

    context.character.player.bodytype = 2;
    EXPECT_EQ(utils::get_raw_skill(context.character, SKILL_SWIPE), 0)
        << "Expected bodytype 2 to suppress raw skill access.";
}

TEST(CharUtils, DistinguishesShadowFlagsForPlayersAndNpcs) {
    CharUtilsTestContext player_context;
    player_context.character.specials2.act = PLR_ISSHADOW;

    CharUtilsTestContext npc_context;
    npc_context.character.specials2.act = MOB_ISNPC | MOB_SHADOW;

    EXPECT_TRUE(utils::is_shadow(player_context.character));
    EXPECT_TRUE(utils::is_shadow(npc_context.character));
}

TEST(CharUtils, ClassifiesGoodAndEvilRaces) {
    CharUtilsTestContext good_context;
    good_context.character.player.race = RACE_HUMAN;

    CharUtilsTestContext evil_context;
    evil_context.character.player.race = RACE_ORC;

    EXPECT_TRUE(utils::is_race_good(good_context.character));
    EXPECT_TRUE(utils::is_race_evil(evil_context.character));
}

// Big Brother's race-war sides use these two checks.
TEST(CharUtils, RecognizesHaradrimAndEasterlingRaceNumbers) {
    EXPECT_TRUE(utils::is_race_haradrim(RACE_HARADRIM));
    EXPECT_FALSE(utils::is_race_haradrim(RACE_EASTERLING));
    EXPECT_TRUE(utils::is_race_easterling(RACE_EASTERLING));
    EXPECT_FALSE(utils::is_race_easterling(RACE_HARADRIM));
}

TEST(CharUtils, RidingHelpersDependOnMountedPointersAndRegisteredCharacters) {
    CharUtilsTestContext context;
    char_data mount{};
    char_data rider{};

    context.character.mount_data.mount = &mount;
    context.character.mount_data.mount_number = 8;
    context.character.mount_data.rider = &rider;
    context.character.mount_data.rider_number = 9;

    set_char_exists(8);
    set_char_exists(9);

    EXPECT_TRUE(utils::is_riding(context.character));
    EXPECT_TRUE(utils::is_ridden(context.character));

    remove_char_exists(8);
    remove_char_exists(9);
}

TEST(CharUtils, ReturnsRaceAndPerceptionValuesWithClampingAndShadowOverride) {
    CharUtilsTestContext context;
    context.character.player.race = RACE_WOOD;
    context.character.specials2.perception = 140;

    EXPECT_EQ(utils::get_race(context.character), RACE_WOOD);
    EXPECT_EQ(utils::get_minimum_insight_perception(context.character), 30);
    EXPECT_EQ(utils::get_race_perception(context.character), 50);
    EXPECT_EQ(utils::get_perception(context.character), 100);

    context.character.specials2.perception = -1;
    EXPECT_EQ(utils::get_perception(context.character), 50);

    context.character.specials2.act = PLR_ISSHADOW;
    EXPECT_EQ(utils::get_perception(context.character), 100);
}

TEST(CharUtils, ReportsTheCharactersSpecialization) {
    CharUtilsTestContext spec_context;
    spec_context.profs.specialization = static_cast<int>(game_types::PS_WeaponMaster);

    EXPECT_EQ(utils::get_specialization(spec_context.character), game_types::PS_WeaponMaster);
}

TEST(CharUtils, TracksResistanceGuardianAndEnergyRegen) {
    CharUtilsTestContext context;
    context.character.specials.resistance = 1 << 3;
    context.character.specials.affected_by = AFF_CHARM;
    context.character.specials2.act = MOB_ISNPC | MOB_GUARDIAN;
    context.character.master = &context.character;
    context.character.points.ENE_regen = 12;

    EXPECT_TRUE(utils::is_resistant(context.character, 3));
    EXPECT_TRUE(utils::is_guardian(context.character));
    EXPECT_EQ(utils::get_energy_regen(context.character), 12);
}

TEST(CharDataMethods, TracksPracticeSpending) {
    CharUtilsTestContext context;
    context.character.player.level = 10;
    context.character.constabilities.lea = 15;
    context.skills[1] = 3;
    context.skills[2] = 4;
    context.knowledge[1] = 9;
    context.character.specials2.spells_to_learn = 1;

    EXPECT_EQ(context.character.get_spent_practice_count(), 7);
    EXPECT_EQ(context.character.get_max_practice_count(), 70);

    context.character.update_available_practice_sessions();
    EXPECT_EQ(context.character.specials2.spells_to_learn, 63);
    EXPECT_FALSE(context.character.is_affected());
}

TEST(CharDataMethods, ReportsAffectedStateWhenAffectListExists) {
    CharUtilsTestContext context;
    affected_type affect = make_affect(SPELL_ARMOR, 2);
    context.character.affected = &affect;

    EXPECT_TRUE(context.character.is_affected());
}

TEST(SpecializationData, ColdSpecializationTracksCountersAndCreatesReportText) {
    cold_spec_data data;
    CharUtilsTestContext context;

    data.on_chill_applied(25);
    data.on_chill_ray_success(30);
    data.on_chill_ray_fail(10);
    data.on_cone_of_cold_success(40);
    data.on_cone_of_cold_failed(15);

    EXPECT_EQ(data.get_chill_ray_count(), 2);
    EXPECT_EQ(data.get_successful_chills(), 1);
    EXPECT_EQ(data.get_saved_chills(), 1);
    EXPECT_EQ(data.get_cone_count(), 2);
    EXPECT_EQ(data.get_successful_cones(), 1);
    EXPECT_EQ(data.get_saved_cones(), 1);
    EXPECT_EQ(data.get_total_energy_sapped(), 25);
    EXPECT_NE(data.to_string(context.character).find("You are specialized in cold."), std::string::npos);
}

TEST(SpecializationData, CreatesAndResetsConcreteSpecializationInfo) {
    CharUtilsTestContext context;
    context.profs.specialization = static_cast<int>(game_types::PS_LightFighting);

    context.character.extra_specialization_data.set(context.character);
    EXPECT_EQ(context.character.extra_specialization_data.get_current_spec(), game_types::PS_LightFighting);
    EXPECT_NE(
        context.character.extra_specialization_data.to_string(context.character).find("light fighting"),
        std::string::npos);

    context.character.extra_specialization_data.reset();
    EXPECT_EQ(context.character.extra_specialization_data.get_current_spec(), game_types::PS_None);
    EXPECT_EQ(
        context.character.extra_specialization_data.to_string(context.character),
        std::string("You are not specialized in anything.\r\n"));
}

TEST(GroupData, ManagesMembershipPcCountsAndRoomFiltering) {
    CharUtilsTestContext leader_context;
    CharUtilsTestContext pc_member_context;
    CharUtilsTestContext npc_member_context;

    leader_context.character.in_room = 10;
    pc_member_context.character.in_room = 10;
    npc_member_context.character.in_room = 20;
    npc_member_context.character.specials2.act = MOB_ISNPC;

    group_data group(&leader_context.character);
    group.add_member(&pc_member_context.character);
    group.add_member(&npc_member_context.character);
    group.add_member(&pc_member_context.character);

    EXPECT_EQ(group.size(), 3u);
    EXPECT_EQ(group.get_pc_count(), 2);

    char_vector pcs_in_room;
    group.get_pcs_in_room(pcs_in_room, 10);
    EXPECT_EQ(pcs_in_room.size(), 2u);

    EXPECT_FALSE(group.remove_member(&leader_context.character));
    EXPECT_TRUE(group.remove_member(&npc_member_context.character));
    EXPECT_EQ(group.size(), 2u);
}

TEST(DamageReports, ReturnsFriendlyEmptyReports) {
    player_damage_details player_report;
    group_damaga_data group_report;
    CharUtilsTestContext context;

    EXPECT_NE(player_report.get_damage_report(&context.character).find("has not recorded any damage dealt"), std::string::npos);
    EXPECT_NE(group_report.get_damage_report().find("have not recorded any damage dealt"), std::string::npos);
}

namespace {

// The width get_damage_report pads each attack type's label to ("%-24s").
constexpr size_t DAMAGE_LABEL_WIDTH = 24;

// How the damage report's row for <label> starts when the attack type hit once: the label padded
// to DAMAGE_LABEL_WIDTH, then the hit count.
std::string damage_row_for_one_hit(const std::string& label)
{
    return label + std::string(DAMAGE_LABEL_WIDTH - label.size(), ' ') + "<Count: 1";
}

} // namespace

// Attacks that all missed do no damage at all; the share used to be shown as "-nan%".
TEST(DamageReports, NoDamageAtAllIsShownAsNoShareOfIt)
{
    char name[] = "Aragorn";
    char_data attacker {};
    attacker.player.name = name;
    player_damage_details player_report;
    player_report.add_damage(TYPE_SLASH, 0);
    group_damaga_data group_report;
    group_report.add_damage(&attacker, 0);

    const std::string player_text = player_report.get_damage_report(&attacker);
    const std::string group_text = group_report.get_damage_report();

    EXPECT_NE(player_text.find("> 0.00% of damage"), std::string::npos) << player_text;
    EXPECT_NE(group_text.find("> 0.00% of group damage"), std::string::npos) << group_text;
}

TEST(DamageReports, AnUnnamedAttackTypeGetsANumberedLabel)
{
    player_damage_details player_report;
    CharUtilsTestContext context;
    player_report.add_damage(TYPE_SUFFERING, 3);

    const std::string report = player_report.get_damage_report(&context.character);

    const std::string label = "attack type " + std::to_string(TYPE_SUFFERING);
    EXPECT_NE(report.find(damage_row_for_one_hit(label)), std::string::npos) << report;
}

TEST(DamageReports, ASpellIsListedByItsName)
{
    player_damage_details player_report;
    CharUtilsTestContext context;
    player_report.add_damage(SPELL_MAGIC_MISSILE, 7);

    const std::string report = player_report.get_damage_report(&context.character);

    EXPECT_NE(report.find(damage_row_for_one_hit("magic missile")), std::string::npos) << report;
}

TEST(DamageReports, AWeaponHitIsListedByItsVerb)
{
    player_damage_details player_report;
    CharUtilsTestContext context;
    player_report.add_damage(TYPE_HIT, 7);
    player_report.add_damage(TYPE_CRUSH, 9);

    const std::string report = player_report.get_damage_report(&context.character);

    EXPECT_NE(report.find(damage_row_for_one_hit("hit")), std::string::npos) << report;
    EXPECT_NE(report.find(damage_row_for_one_hit("crush")), std::string::npos) << report;
}

// A trap's number is among the weapon hits' but past the end of their names, which were read anyway.
TEST(DamageReports, ATrapIsListedByItsName)
{
    player_damage_details player_report;
    CharUtilsTestContext context;
    player_report.add_damage(SKILL_TRAP, 118);

    const std::string report = player_report.get_damage_report(&context.character);

    EXPECT_NE(report.find(damage_row_for_one_hit("trap") + ", Total: 118, Max: 118"), std::string::npos)
        << report;
}

TEST(DamageReports, ANumberPastTheWeaponHitsGetsANumberedLabel)
{
    for (int attack_type = TYPE_CRUSH + 1; attack_type < SKILL_TRAP; ++attack_type) {
        player_damage_details player_report;
        CharUtilsTestContext context;
        player_report.add_damage(attack_type, 3);

        const std::string report = player_report.get_damage_report(&context.character);

        const std::string label = "attack type " + std::to_string(attack_type);
        EXPECT_NE(report.find(damage_row_for_one_hit(label)), std::string::npos) << report;
    }
}

namespace {
// An arbitrary fixed instant for the mob-age tests, so each sets the time explicitly.
const WorldClock::time_point MOB_AGE_TEST_NOW = WorldClock::time_point {} + std::chrono::hours(10);
// The world time one game hour (tick) lasts, from the production constant.
constexpr std::chrono::seconds GAME_HOUR(SECS_PER_MUD_HOUR);
} // namespace

TEST(MobAge, IsZeroWhenTheMobileHasJustEntered) {
    char_data mob {};
    utils::set_mob_age_in_ticks(mob, 0, MOB_AGE_TEST_NOW);

    EXPECT_EQ(utils::get_mob_age_in_ticks(mob, MOB_AGE_TEST_NOW), 0);
}

TEST(MobAge, ReportsTheAgeItWasGiven) {
    char_data mob {};
    utils::set_mob_age_in_ticks(mob, 37, MOB_AGE_TEST_NOW);

    EXPECT_EQ(utils::get_mob_age_in_ticks(mob, MOB_AGE_TEST_NOW), 37);
}

TEST(MobAge, CountsOnlyWholeGameHours) {
    char_data mob {};
    utils::set_mob_age_in_ticks(mob, 0, MOB_AGE_TEST_NOW);

    const WorldClock::time_point almost_three_hours_later
        = MOB_AGE_TEST_NOW + 3 * GAME_HOUR - std::chrono::seconds(1);
    const WorldClock::time_point three_hours_later = MOB_AGE_TEST_NOW + 3 * GAME_HOUR;
    EXPECT_EQ(utils::get_mob_age_in_ticks(mob, almost_three_hours_later), 2);
    EXPECT_EQ(utils::get_mob_age_in_ticks(mob, three_hours_later), 3);
}

TEST(MobAge, ReadsAsZeroWhenItStartsLaterThanNow) {
    char_data mob {};
    utils::set_mob_age_in_ticks(mob, 0, MOB_AGE_TEST_NOW);

    const WorldClock::time_point an_hour_earlier = MOB_AGE_TEST_NOW - GAME_HOUR;
    EXPECT_EQ(utils::get_mob_age_in_ticks(mob, an_hour_earlier), 0);
}
