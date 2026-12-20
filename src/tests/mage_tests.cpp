#include "../handler.h"
#include "../spells.h"
#include "../utils.h"
#include "../zone.h"
#include "test_random_utils.h"
#include <algorithm>
#include <gtest/gtest.h>
#include <string>

int get_mage_caster_level(const char_data *caster);
int get_magic_power(const char_data *caster);
bool should_apply_spell_penetration(const char_data *caster);
double get_spell_pen_value(const char_data *caster);
double get_victim_saving_throw(const char_data *caster, const char_data *victim);
bool different_zone(int was_in, int to_room);
int random_exit(int room);
bool is_teleportation_room_valid(const room_data *room);
int get_save_bonus(const char_data &caster, const char_data &victim,
                   game_types::player_specs primary_spec, game_types::player_specs opposing_spec);
bool is_friendly_taget(const char_data *caster, const char_data *victim);
void apply_chilled_effect(const char_data *caster, char_data *victim);

struct loclife_coord {
    int number;
    signed char n;
    signed char e;
    signed char u;
};

int loclife_add_rooms(loclife_coord room, loclife_coord *roomlist, int *roomnum, int room_not);

extern room_data world;
extern int top_of_world;

namespace {

void ensure_test_world(int minimum_room_number) {
    if (!room_data::BASE_WORLD) {
        world.create_bulk(minimum_room_number + 2);
        top_of_world = minimum_room_number + 1;
    } else if (top_of_world < minimum_room_number) {
        top_of_world = minimum_room_number;
    }
}

struct ZoneGuard {
    int room_a;
    int room_b;
    int original_zone_a;
    int original_zone_b;

    ZoneGuard(int first_room, int second_room)
        : room_a(first_room), room_b(second_room), original_zone_a(0), original_zone_b(0) {
        ensure_test_world(std::max(first_room, second_room));
        original_zone_a = world[first_room].zone;
        original_zone_b = world[second_room].zone;
    }

    ~ZoneGuard() {
        world[room_a].zone = original_zone_a;
        world[room_b].zone = original_zone_b;
    }
};

struct RoomExitGuard {
    int room_number;
    room_direction_data *original_exits[NUM_OF_DIRS]{};
    long original_room_flags = 0;
    char_data *original_people = nullptr;

    explicit RoomExitGuard(int room)
        : room_number(room), original_room_flags(0), original_people(nullptr) {
        ensure_test_world(room);
        original_room_flags = world[room].room_flags;
        original_people = world[room].people;
        for (int i = 0; i < NUM_OF_DIRS; ++i) {
            original_exits[i] = world[room].dir_option[i];
        }
    }

    ~RoomExitGuard() {
        for (int i = 0; i < NUM_OF_DIRS; ++i) {
            world[room_number].dir_option[i] = original_exits[i];
        }
        world[room_number].room_flags = original_room_flags;
        world[room_number].people = original_people;
    }
};

struct MageTestContext {
    char_data caster{};
    char_data victim{};
    char_data master{};
    char_prof_data caster_profs{};
    char_prof_data victim_profs{};
    char_prof_data master_profs{};
    char caster_name[16] = "test_mage";
    char victim_short_descr[16] = "test_target";
    char master_name[16] = "test_master";

    MageTestContext() {
        caster.profs = &caster_profs;
        victim.profs = &victim_profs;
        master.profs = &master_profs;

        caster.player.name = caster_name;
        victim.player.short_descr = victim_short_descr;
        master.player.name = master_name;

        caster.player.race = RACE_HUMAN;
        victim.player.race = RACE_HUMAN;
        master.player.race = RACE_HUMAN;

        caster.player.level = 30;
        victim.player.level = 30;
        master.player.level = 30;

        caster.tmpabilities.intel = 20;
        victim.tmpabilities.intel = 20;
        caster.points.spell_power = 0;
        victim.specials2.saving_throw = 0;
        caster.abilities.hit = 500;
        victim.abilities.hit = 500;
        caster.tmpabilities.hit = 500;
        victim.tmpabilities.hit = 500;
        caster.specials.position = POSITION_STANDING;
        victim.specials.position = POSITION_STANDING;
        caster.in_room = 7;
        victim.in_room = 7;
    }

    // A spell's damage angers the caster, and an affect puts its character on the global
    // affected list, so the affects go before the characters do.
    ~MageTestContext() {
        for (char_data *character : {&caster, &victim, &master}) {
            while (character->affected) {
                affect_remove(character, character->affected);
            }
        }
    }

    void prepare_for_spell_damage() {
        victim.specials2.act = MOB_ISNPC;
        victim.player.level = 0;
        victim.tmpabilities.intel = 8;
        victim.specials2.saving_throw = 0;
        victim.tmpabilities.hit = 500;
        victim.abilities.hit = 500;
        caster.specials.fighting = nullptr;
        victim.specials.fighting = nullptr;
    }

    void force_spell_save() {
        victim.specials2.act = MOB_ISNPC;
        victim.player.level = 90;
        victim.tmpabilities.intel = 25;
        victim.specials2.saving_throw = 0;
        victim.tmpabilities.hit = 500;
        victim.abilities.hit = 500;
        caster.specials.fighting = nullptr;
        victim.specials.fighting = nullptr;
    }
};

loclife_coord *find_loclife_room(loclife_coord *roomlist, int roomnum, int target_room) {
    for (int i = 0; i < roomnum; ++i) {
        if (roomlist[i].number == target_room) {
            return &roomlist[i];
        }
    }
    return nullptr;
}

} // namespace

class MageProcTest : public ::testing::Test {
  protected:
    void SetUp() override { ensure_test_world(32); }

    void TearDown() override { clear_test_random_values(); }
};

TEST_F(MageProcTest, MageCasterLevelUsesCurrentIntelRoundingPath) {
    MageTestContext context;
    context.caster_profs.prof_level[PROF_MAGE] = 18;
    context.caster.tmpabilities.intel = 19;

    push_test_random_value(0.0);
    EXPECT_EQ(get_mage_caster_level(&context.caster), 21)
        << "Expected low queued rolls to keep the current partial-intelligence bonus unrounded.";

    push_test_random_value(0.99);
    EXPECT_EQ(get_mage_caster_level(&context.caster), 22)
        << "Expected high queued rolls to trigger the current partial-intelligence rounding bonus.";
}

TEST_F(MageProcTest, MagicPowerUsesBattleMageBonusLevelModifierAndIntelRounding) {
    MageTestContext context;
    context.caster_profs.prof_level[PROF_MAGE] = 24;
    context.caster_profs.specialization = static_cast<int>(game_types::PS_BattleMage);
    context.caster.specials.tactics = TACTICS_AGGRESSIVE;
    context.caster.points.spell_power = 60;
    context.caster.tmpabilities.intel = 19;

    push_test_random_value(0.0);
    push_test_random_value(0.0);
    EXPECT_EQ(get_magic_power(&context.caster), 124)
        << "Expected magic power to combine mage level, battle-mage bonus, level modifier, and the "
           "current low-roll intel contribution.";

    push_test_random_value(0.99);
    push_test_random_value(0.99);
    EXPECT_EQ(get_magic_power(&context.caster), 126)
        << "Expected magic power to increase by one when the queued intel-rounding roll succeeds.";
}

TEST(MageHelpers, SpellPenetrationAppliesForPlayersAndEligibleCharmedOrcFriends) {
    MageTestContext context;

    EXPECT_TRUE(should_apply_spell_penetration(&context.caster))
        << "Expected player casters to always apply spell penetration.";

    context.caster.specials2.act = MOB_ISNPC;
    EXPECT_FALSE(should_apply_spell_penetration(&context.caster))
        << "Expected ordinary NPC casters not to apply spell penetration.";

    context.caster.specials2.act = MOB_ISNPC | MOB_ORC_FRIEND;
    context.caster.specials.affected_by = AFF_CHARM;
    context.caster.master = &context.master;
    EXPECT_TRUE(should_apply_spell_penetration(&context.caster))
        << "Expected charmed orc-friend NPCs with a player master to apply spell penetration.";
}

TEST(MageHelpers, SpellPenetrationRejectsCharmedOrcFriendsWithoutPlayerMaster) {
    MageTestContext context;
    context.caster.specials2.act = MOB_ISNPC | MOB_ORC_FRIEND;
    context.caster.specials.affected_by = AFF_CHARM;

    EXPECT_FALSE(should_apply_spell_penetration(&context.caster))
        << "Expected charmed orc-friend NPCs without a master to skip spell penetration.";

    context.master.specials2.act = MOB_ISNPC;
    context.caster.master = &context.master;
    EXPECT_FALSE(should_apply_spell_penetration(&context.caster))
        << "Expected charmed orc-friend NPCs with a non-player master to skip spell penetration.";
}

TEST(MageHelpers, SpellPenValueUsesCasterAndMasterMageLevelsForCharmedNpcs) {
    MageTestContext context;
    context.caster_profs.prof_level[PROF_MAGE] = 20;

    EXPECT_DOUBLE_EQ(get_spell_pen_value(&context.caster), 4.0)
        << "Expected player spell penetration to use one fifth of the caster's mage level.";

    context.caster.specials2.act = MOB_ISNPC;
    context.caster.specials.affected_by = AFF_CHARM;
    context.caster.master = &context.master;
    context.caster.player.level = 20;
    context.master_profs.prof_level[PROF_MAGE] = 15;

    EXPECT_DOUBLE_EQ(get_spell_pen_value(&context.caster), 5.0)
        << "Expected charmed NPC spell penetration to include one third of the master's mage "
           "level.";
}

TEST(MageHelpers, VictimSavingThrowUsesSpellPenetrationAndPlayerLevelAdjustment) {
    MageTestContext context;
    context.caster_profs.prof_level[PROF_MAGE] = 20;
    context.victim.specials2.saving_throw = 10;
    context.victim.player.level = 25;

    EXPECT_DOUBLE_EQ(get_victim_saving_throw(&context.caster, &context.victim), 11.0)
        << "Expected player victims to offset spell penetration with the current level-based "
           "saving-throw adjustment.";

    context.caster.specials2.act = MOB_ISNPC;
    EXPECT_DOUBLE_EQ(get_victim_saving_throw(&context.caster, &context.victim), 10.0)
        << "Expected NPC casters without spell penetration eligibility to leave the victim saving "
           "throw unchanged.";
}

TEST(MageHelpers, DifferentZoneReflectsCurrentWorldZoneNumbers) {
    ZoneGuard zone_guard(7, 8);

    world[7].zone = 12;
    world[8].zone = 12;
    EXPECT_FALSE(different_zone(7, 8))
        << "Expected rooms in the same zone to report that they are not in different zones.";

    world[8].zone = 13;
    EXPECT_TRUE(different_zone(7, 8))
        << "Expected rooms with different zone numbers to report that they are in different zones.";
}

TEST_F(MageProcTest, RandomExitReturnsNowhereForInvalidRoomNumbers) {
    EXPECT_EQ(random_exit(-1), NOWHERE);
    EXPECT_EQ(random_exit(999999), NOWHERE);
}

TEST_F(MageProcTest, RandomExitFallsBackToSameRoomWhenNoBlinkableExitsExist) {
    RoomExitGuard room_guard(7);
    RoomExitGuard destination_guard(8);
    room_direction_data blocked_exit{};
    for (int i = 0; i < NUM_OF_DIRS; ++i) {
        world[7].dir_option[i] = nullptr;
    }
    blocked_exit.to_room = 8;
    blocked_exit.exit_info = EX_NOBLINK;
    world[7].dir_option[NORTH] = &blocked_exit;
    world[8].room_flags = 0;

    EXPECT_EQ(random_exit(7), 7) << "Expected random_exit to leave the caster in place when every "
                                    "exit is excluded from blinking.";
}

TEST_F(MageProcTest, RandomExitChoosesAmongEligibleExitsUsingQueuedRandomRolls) {
    RoomExitGuard room_guard(7);
    RoomExitGuard north_guard(8);
    RoomExitGuard east_guard(9);
    room_direction_data north_exit{};
    room_direction_data east_exit{};

    for (int i = 0; i < NUM_OF_DIRS; ++i) {
        world[7].dir_option[i] = nullptr;
    }
    north_exit.to_room = 8;
    east_exit.to_room = 9;
    world[7].dir_option[NORTH] = &north_exit;
    world[7].dir_option[EAST] = &east_exit;
    world[8].room_flags = 0;
    world[9].room_flags = 0;

    push_test_random_value(0.0);
    EXPECT_EQ(random_exit(7), 8)
        << "Expected the lowest queued roll to choose the first eligible blink exit.";

    push_test_random_value(0.99);
    EXPECT_EQ(random_exit(7), 9)
        << "Expected the highest queued roll to choose the last eligible blink exit.";
}

TEST(MageHelpers, TeleportationRoomValidationRejectsOccupiedAndRestrictedRooms) {
    room_data test_room{};
    char_data occupant{};

    test_room.people = &occupant;
    EXPECT_FALSE(is_teleportation_room_valid(&test_room))
        << "Expected occupied rooms to be invalid teleportation destinations.";

    test_room.people = nullptr;
    test_room.room_flags = DEATH;
    EXPECT_FALSE(is_teleportation_room_valid(&test_room))
        << "Expected death rooms to be invalid teleportation destinations.";

    test_room.room_flags = SECURITYROOM;
    EXPECT_FALSE(is_teleportation_room_valid(&test_room))
        << "Expected security rooms to be invalid teleportation destinations.";

    test_room.room_flags = NO_TELEPORT;
    EXPECT_FALSE(is_teleportation_room_valid(&test_room))
        << "Expected no-teleport rooms to be invalid teleportation destinations.";

    test_room.room_flags = GODROOM;
    EXPECT_FALSE(is_teleportation_room_valid(&test_room))
        << "Expected god rooms to be invalid teleportation destinations.";
}

TEST(MageHelpers, TeleportationRoomValidationAcceptsEmptyOrdinaryRooms) {
    room_data test_room{};
    test_room.room_flags = 0;
    test_room.people = nullptr;

    EXPECT_TRUE(is_teleportation_room_valid(&test_room))
        << "Expected empty rooms without teleport restrictions to be valid teleportation "
           "destinations.";
}

TEST(MageHelpers, SaveBonusUsesCasterAndVictimSpecializationMatchups) {
    MageTestContext context;
    context.caster_profs.specialization = static_cast<int>(game_types::PS_Fire);
    context.victim_profs.specialization = static_cast<int>(game_types::PS_Cold);

    EXPECT_EQ(
        get_save_bonus(context.caster, context.victim, game_types::PS_Fire, game_types::PS_Cold),
        -4)
        << "Expected matching caster specialization and opposing victim specialization to stack "
           "the current save-bonus reductions.";

    context.caster_profs.specialization = static_cast<int>(game_types::PS_Cold);
    context.victim_profs.specialization = static_cast<int>(game_types::PS_Fire);
    EXPECT_EQ(
        get_save_bonus(context.caster, context.victim, game_types::PS_Fire, game_types::PS_Cold), 4)
        << "Expected opposing caster specialization and matching victim specialization to stack "
           "the current save-bonus increases.";

    context.caster_profs.specialization = static_cast<int>(game_types::PS_Arcane);
    context.victim_profs.specialization = static_cast<int>(game_types::PS_Arcane);
    EXPECT_EQ(
        get_save_bonus(context.caster, context.victim, game_types::PS_Fire, game_types::PS_Cold),
        -4)
        << "Expected arcane specialization to count as primary for the caster and opposing for the "
           "victim in the current implementation.";
}

TEST(MageHelpers, FriendlyTargetTreatsSelfFollowersAndSameSideCharactersAsFriendly) {
    MageTestContext context;
    char_data follower{};
    follower.master = &context.caster;

    EXPECT_TRUE(is_friendly_taget(&context.caster, &context.caster))
        << "Expected a caster to always count as a friendly target to themselves.";
    EXPECT_TRUE(is_friendly_taget(&context.caster, &follower))
        << "Expected follower chains ending at the caster to count as friendly targets.";
    EXPECT_TRUE(is_friendly_taget(&context.caster, &context.victim))
        << "Expected same-side characters to count as friendly targets.";

    context.victim.player.race = RACE_ORC;
    EXPECT_FALSE(is_friendly_taget(&context.caster, &context.victim))
        << "Expected characters on the opposing side to count as non-friendly targets.";
}

TEST(MageHelpers, ChilledEffectUsesVictimEnergyAndTracksColdSpecDrain) {
    MageTestContext context;
    context.victim.specials.ENERGY = 120;
    context.victim.points.ENE_regen = 3;

    apply_chilled_effect(&context.caster, &context.victim);

    EXPECT_EQ(context.victim.specials.ENERGY, 48)
        << "Expected chilled effect to remove half the victim's energy plus four rounds of current "
           "energy regeneration.";

    context.caster_profs.specialization = static_cast<int>(game_types::PS_Cold);
    context.caster.extra_specialization_data.set(context.caster);
    context.victim.specials.ENERGY = 120;

    apply_chilled_effect(&context.caster, &context.victim);

    auto *cold_data =
        static_cast<cold_spec_data *>(context.caster.extra_specialization_data.current_spec_info);
    ASSERT_NE(cold_data, nullptr);
    EXPECT_EQ(cold_data->get_total_energy_sapped(), 72)
        << "Expected cold specialization bookkeeping to track the exact energy drained by chilled "
           "effect.";
}

TEST_F(MageProcTest, MagicMissileHalvesDamageWhenSaveIsForced) {
    MageTestContext context;
    context.caster.tmpabilities.intel = 25;
    context.force_spell_save();
    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);

    spell_magic_missile(&context.caster, nullptr, 0, &context.victim, nullptr, 0, 0);

    EXPECT_EQ(context.victim.tmpabilities.hit, 494)
        << "Expected strong-saving victims to halve magic missile's minimum deterministic damage "
           "on the real damage path.";
}

TEST_F(MageProcTest, ChillRayAppliesChilledEffectAndTracksColdSpecOnFailedSave) {
    MageTestContext context;
    context.caster.tmpabilities.intel = 25;
    context.caster_profs.specialization = static_cast<int>(game_types::PS_Cold);
    context.caster.extra_specialization_data.set(context.caster);
    context.victim.specials.ENERGY = 120;
    context.victim.points.ENE_regen = 3;
    context.prepare_for_spell_damage();

    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);

    spell_chill_ray(&context.caster, nullptr, 0, &context.victim, nullptr, 0, 0);

    auto *cold_data =
        static_cast<cold_spec_data *>(context.caster.extra_specialization_data.current_spec_info);
    ASSERT_NE(cold_data, nullptr);
    EXPECT_EQ(context.victim.tmpabilities.hit, 480);
    EXPECT_EQ(context.victim.specials.ENERGY, 48);
    EXPECT_EQ(cold_data->get_successful_chills(), 1);
    EXPECT_EQ(cold_data->get_total_energy_sapped(), 72);
}

TEST_F(MageProcTest, ChillRayTracksColdSpecFailureOnSavedCast) {
    MageTestContext context;
    context.caster.tmpabilities.intel = 25;
    context.caster_profs.specialization = static_cast<int>(game_types::PS_Cold);
    context.caster.extra_specialization_data.set(context.caster);
    context.force_spell_save();

    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);

    spell_chill_ray(&context.caster, nullptr, 0, &context.victim, nullptr, 0, 0);

    auto *cold_data =
        static_cast<cold_spec_data *>(context.caster.extra_specialization_data.current_spec_info);
    ASSERT_NE(cold_data, nullptr);
    EXPECT_EQ(context.victim.tmpabilities.hit, 490);
    EXPECT_EQ(cold_data->get_saved_chills(), 1);
}

TEST_F(MageProcTest, LightningBoltUsesSpecializationBonusAndSaveReduction) {
    MageTestContext context;
    context.caster.tmpabilities.intel = 25;
    context.caster_profs.specialization = static_cast<int>(game_types::PS_Lightning);
    context.force_spell_save();

    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);

    spell_lightning_bolt(&context.caster, nullptr, 0, &context.victim, nullptr, 0, 0);

    EXPECT_EQ(context.victim.tmpabilities.hit, 485)
        << "Expected lightning specialization to boost indoor lightning bolt damage before the "
           "strong victim save halves it on the real damage path.";
}

TEST_F(MageProcTest, DarkBoltUsesSpecializationBonusWithoutSunPenalty) {
    MageTestContext context;
    context.caster.tmpabilities.intel = 25;
    context.caster_profs.specialization = static_cast<int>(game_types::PS_Darkness);
    context.prepare_for_spell_damage();

    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);

    spell_dark_bolt(&context.caster, nullptr, 0, &context.victim, nullptr, 0, 0);

    EXPECT_EQ(context.victim.tmpabilities.hit, 469)
        << "Expected darkness specialization to apply its current 10% raw-damage bonus when "
           "sunlight is not weakening the spell.";
}

TEST_F(MageProcTest, FireboltUsesFireSpecMinimumDamageAndSaveReduction) {
    MageTestContext context;
    context.caster.tmpabilities.intel = 25;
    context.caster_profs.specialization = static_cast<int>(game_types::PS_Fire);
    context.force_spell_save();

    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);

    spell_firebolt(&context.caster, nullptr, 0, &context.victim, nullptr, 0, 0);

    EXPECT_EQ(context.victim.tmpabilities.hit, 498)
        << "Expected firebolt's strong-save path to halve the specialization-clamped minimum "
           "damage on the real damage path.";
}

TEST_F(MageProcTest, ConeOfColdAppliesChilledEffectAndColdSpecTrackingOnFailedSave) {
    MageTestContext context;
    context.caster.tmpabilities.intel = 25;
    context.caster_profs.specialization = static_cast<int>(game_types::PS_Cold);
    context.caster.extra_specialization_data.set(context.caster);
    context.victim.specials.ENERGY = 120;
    context.victim.points.ENE_regen = 3;
    context.prepare_for_spell_damage();

    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);
    push_test_random_value(0.0);

    spell_cone_of_cold(&context.caster, nullptr, 0, &context.victim, nullptr, 0, 0);

    auto *cold_data =
        static_cast<cold_spec_data *>(context.caster.extra_specialization_data.current_spec_info);
    ASSERT_NE(cold_data, nullptr);
    EXPECT_EQ(context.victim.tmpabilities.hit, 465);
    EXPECT_EQ(context.victim.specials.ENERGY, 48);
    EXPECT_EQ(cold_data->get_successful_cones(), 1);
    EXPECT_EQ(cold_data->get_total_energy_sapped(), 72);
}

TEST_F(MageProcTest, LocateLifeAddsReachableRoomsWithUpdatedCoordinates) {
    RoomExitGuard room_guard(7);
    room_direction_data north_exit{};
    room_direction_data east_exit{};
    room_direction_data down_exit{};
    loclife_coord origin{7, 2, -1, 3};
    loclife_coord roomlist[8]{};
    int roomnum = 0;

    for (int i = 0; i < NUM_OF_DIRS; ++i) {
        world[7].dir_option[i] = nullptr;
    }

    north_exit.to_room = 8;
    east_exit.to_room = 9;
    down_exit.to_room = 10;
    world[7].dir_option[NORTH] = &north_exit;
    world[7].dir_option[EAST] = &east_exit;
    world[7].dir_option[DOWN] = &down_exit;

    EXPECT_EQ(loclife_add_rooms(origin, roomlist, &roomnum, NOWHERE), 3)
        << "Expected locate-life room expansion to add each reachable adjacent room once.";
    EXPECT_EQ(roomnum, 3);

    loclife_coord *north_room = find_loclife_room(roomlist, roomnum, 8);
    loclife_coord *east_room = find_loclife_room(roomlist, roomnum, 9);
    loclife_coord *down_room = find_loclife_room(roomlist, roomnum, 10);

    ASSERT_NE(north_room, nullptr);
    ASSERT_NE(east_room, nullptr);
    ASSERT_NE(down_room, nullptr);

    EXPECT_EQ(north_room->n, 3);
    EXPECT_EQ(north_room->e, -1);
    EXPECT_EQ(north_room->u, 3);

    EXPECT_EQ(east_room->n, 2);
    EXPECT_EQ(east_room->e, 0);
    EXPECT_EQ(east_room->u, 3);

    EXPECT_EQ(down_room->n, 2);
    EXPECT_EQ(down_room->e, -1);
    EXPECT_EQ(down_room->u, 2);
}

TEST_F(MageProcTest, LocateLifeSkipsBlockedDuplicateAndExcludedRooms) {
    RoomExitGuard room_guard(7);
    room_direction_data north_exit{};
    room_direction_data east_exit{};
    room_direction_data south_exit{};
    room_direction_data west_exit{};
    loclife_coord origin{7, 0, 0, 0};
    loclife_coord roomlist[8]{};
    int roomnum = 1;

    for (int i = 0; i < NUM_OF_DIRS; ++i) {
        world[7].dir_option[i] = nullptr;
    }

    roomlist[0].number = 8;
    north_exit.to_room = 8;
    east_exit.to_room = 11;
    east_exit.exit_info = EX_CLOSED | EX_DOORISHEAVY;
    south_exit.to_room = 12;
    west_exit.to_room = 13;

    world[7].dir_option[NORTH] = &north_exit; // duplicate
    world[7].dir_option[EAST] = &east_exit;   // blocked
    world[7].dir_option[SOUTH] = &south_exit; // excluded
    world[7].dir_option[WEST] = &west_exit;   // valid

    EXPECT_EQ(loclife_add_rooms(origin, roomlist, &roomnum, 12), 1)
        << "Expected locate-life room expansion to skip duplicates, excluded rooms, and heavy "
           "closed exits.";
    EXPECT_EQ(roomnum, 2);

    loclife_coord *west_room = find_loclife_room(roomlist, roomnum, 13);
    ASSERT_NE(west_room, nullptr);
    EXPECT_EQ(west_room->n, 0);
    EXPECT_EQ(west_room->e, -1);
    EXPECT_EQ(west_room->u, 0);
}

namespace {

// The room the freeze tests' mage stands in: any slot of the test world.
constexpr int FREEZE_ROOM = 7;
// What spell_freeze tells a caster whose direction has no closed exit.
constexpr char FREEZE_NEEDS_A_CLOSED_EXIT[] = "You must first have a closed exit to cast upon.\r\n";

// A mage standing alone in FREEZE_ROOM with a connection whose output the test reads; the room's
// exits and people are put back afterwards.
struct FreezeTestContext {
    // The room's exits, flags and people from before the test, put back on destruction.
    RoomExitGuard room_guard{FREEZE_ROOM};
    // The caster and its target data.
    MageTestContext mage;
    // The caster's connection; its output buffer holds what the caster and the room were sent.
    descriptor_data descriptor{};
    // The exit a test opens toward the north, owned here.
    room_direction_data north_exit{};
    // The door keyword the north exit carries.
    char door_keyword[8] = "door";

    FreezeTestContext() {
        descriptor.output = descriptor.small_outbuf;
        descriptor.bufspace = SMALL_BUFSIZE - 1;
        descriptor.connected = CON_PLYNG;
        mage.caster.desc = &descriptor;
        mage.caster.in_room = FREEZE_ROOM;
        mage.caster.next_in_room = nullptr;
        world[FREEZE_ROOM].people = &mage.caster;
        for (int direction = 0; direction < NUM_OF_DIRS; ++direction) {
            world[FREEZE_ROOM].dir_option[direction] = nullptr;
        }
        north_exit.keyword = door_keyword;
        north_exit.to_room = FREEZE_ROOM;
    }

    void open_north_exit(long exit_info) {
        north_exit.exit_info = exit_info;
        world[FREEZE_ROOM].dir_option[NORTH] = &north_exit;
    }

    std::string cast_north(int choice) {
        mage.caster.delay.targ2.choice = choice;
        spell_freeze(&mage.caster, nullptr, 0, nullptr, nullptr, NORTH, 0);
        return descriptor.output;
    }
};

} // namespace

TEST_F(MageProcTest, FreezeTowardADirectionWithNoExitAsksForAClosedExit) {
    FreezeTestContext context;

    EXPECT_EQ(context.cast_north(TAR_DIR_WAY), FREEZE_NEEDS_A_CLOSED_EXIT);
}

TEST_F(MageProcTest, FreezeOnAnOpenExitAsksForAClosedExit) {
    FreezeTestContext context;
    context.open_north_exit(EX_ISDOOR);

    EXPECT_EQ(context.cast_north(TAR_DIR_WAY), FREEZE_NEEDS_A_CLOSED_EXIT);
}

TEST_F(MageProcTest, FreezeTowardAClosedDoorFrostsTheWayForTheRoom) {
    FreezeTestContext context;
    context.open_north_exit(EX_ISDOOR | EX_CLOSED);

    EXPECT_EQ(context.cast_north(TAR_DIR_WAY),
              "A thick sheet of hardened frost forms to the north.\r\n");
}

TEST_F(MageProcTest, FreezeOnANamedClosedDoorFreezesItShut) {
    FreezeTestContext context;
    context.open_north_exit(EX_ISDOOR | EX_CLOSED);

    EXPECT_EQ(context.cast_north(TAR_DIR_NAME), "The door is frozen shut.\r\n");
}

namespace {

// The two zone_table entries the summon tests use: the caster's zone and another one.
constexpr int SUMMON_CASTER_ZONE = 0;
constexpr int SUMMON_OTHER_ZONE = 1;
// The rooms the summon tests use: the caster's in SUMMON_CASTER_ZONE and the victim's.
constexpr int SUMMON_CASTER_ROOM = 7;
constexpr int SUMMON_VICTIM_ROOM = 8;

// A zone's square on the world map, as zone_data's x and y hold it.
struct MapSquare {
    // The square's column.
    int x;
    // The square's row.
    int y;
};

// Points zone_table at two zones for the guard's lifetime: char_to_room() and spell_summon()
// read it, and no test boot fills it.
class ZoneTableGuard {
public:
    ZoneTableGuard()
        : m_saved_zone_table(zone_table)
    {
        zone_table = m_zones;
    }

    ~ZoneTableGuard() { zone_table = m_saved_zone_table; }

    ZoneTableGuard(const ZoneTableGuard&) = delete;
    ZoneTableGuard& operator=(const ZoneTableGuard&) = delete;

    // Puts zone SUMMON_CASTER_ZONE or SUMMON_OTHER_ZONE at square.
    void place(int zone_number, MapSquare square)
    {
        m_zones[zone_number].x = square.x;
        m_zones[zone_number].y = square.y;
    }

private:
    // The table zone_table points at while the guard lives.
    zone_data m_zones[2] { };
    // The table zone_table pointed at before the guard; the destructor restores it.
    zone_data* m_saved_zone_table;
};

// Makes descriptor a playing connection whose output collects in its small buffer.
void prepare_capture_descriptor(descriptor_data& descriptor)
{
    descriptor.output = descriptor.small_outbuf;
    descriptor.small_outbuf[0] = '\0';
    descriptor.bufptr = 0;
    descriptor.bufspace = SMALL_BUFSIZE - 1;
    descriptor.connected = CON_PLYNG;
}

// What one summon cast did.
struct SummonOutcome {
    // True when the victim ended in the caster's room.
    bool victim_arrived;
    // Everything the caster was sent during the cast.
    std::string caster_output;
};

// Casts summon from SUMMON_CASTER_ROOM, in SUMMON_CASTER_ZONE at caster_square, at a player in
// SUMMON_VICTIM_ROOM, in victim_zone, with SUMMON_OTHER_ZONE at other_square and the save roll
// forced to save_roll (1 to 20). Both characters have mage level 0 and intelligence 20, so
// new_saves_spell()'s DC is 13 and the victim's base save is 3: the victim saves when
// save_roll + 3 + the distance bonus is above 13, and always once the bonus reaches 20.
SummonOutcome cast_summon_at_zone(int victim_zone, MapSquare caster_square, MapSquare other_square,
    int save_roll)
{
    ZoneTableGuard zone_table_guard;
    zone_table_guard.place(SUMMON_CASTER_ZONE, caster_square);
    zone_table_guard.place(SUMMON_OTHER_ZONE, other_square);
    ZoneGuard zone_guard(SUMMON_CASTER_ROOM, SUMMON_VICTIM_ROOM);
    world[SUMMON_CASTER_ROOM].zone = SUMMON_CASTER_ZONE;
    world[SUMMON_VICTIM_ROOM].zone = victim_zone;
    RoomExitGuard caster_room_guard(SUMMON_CASTER_ROOM);
    RoomExitGuard victim_room_guard(SUMMON_VICTIM_ROOM);
    // A NO_TELEPORT flag left by another suite would refuse the summon before the save.
    world[SUMMON_CASTER_ROOM].room_flags = 0;
    world[SUMMON_CASTER_ROOM].people = nullptr;
    world[SUMMON_VICTIM_ROOM].people = nullptr;

    MageTestContext context;
    char victim_name[16] = "test_target";
    context.victim.player.name = victim_name;
    descriptor_data caster_descriptor { };
    prepare_capture_descriptor(caster_descriptor);
    context.caster.desc = &caster_descriptor;
    char_to_room(&context.caster, SUMMON_CASTER_ROOM);
    char_to_room(&context.victim, SUMMON_VICTIM_ROOM);

    // The middle of save_roll's band of number(1, 20), the save's only draw.
    push_test_random_value((save_roll - 0.5) / 20);
    spell_summon(&context.caster, nullptr, 0, &context.victim, nullptr, 0, 0);

    const bool victim_arrived = context.victim.in_room == SUMMON_CASTER_ROOM;
    SummonOutcome outcome { victim_arrived, caster_descriptor.output };
    char_from_room(&context.victim);
    char_from_room(&context.caster);
    return outcome;
}

// Casts summon from a zone at (0, 0) at a player in another zone at victim_square, as
// cast_summon_at_zone() describes.
SummonOutcome cast_summon_across_zones(MapSquare victim_square, int save_roll)
{
    return cast_summon_at_zone(SUMMON_OTHER_ZONE, MapSquare { 0, 0 }, victim_square, save_roll);
}

// Casts summon at a player in another room of the caster's own zone, as cast_summon_at_zone()
// describes.
SummonOutcome cast_summon_within_one_zone(int save_roll)
{
    const MapSquare origin { 0, 0 };
    return cast_summon_at_zone(SUMMON_CASTER_ZONE, origin, origin, save_roll);
}

} // namespace

// A (3, 4) offset saves a roll of 6, which the XOR formula's -3 let through.
TEST_F(MageProcTest, SummonDistanceBonusIsNotTheXorFormula)
{
    const SummonOutcome outcome = cast_summon_across_zones(MapSquare { 3, 4 }, 6);

    EXPECT_FALSE(outcome.victim_arrived);
    EXPECT_EQ(outcome.caster_output, "You failed.\n\r");
}

// A summon within the caster's own zone lands on a roll of 7, which the XOR formula's 4 saved.
TEST_F(MageProcTest, SummonWithinTheCastersZoneIsNotTheXorFormulasFour)
{
    const SummonOutcome outcome = cast_summon_within_one_zone(7);

    EXPECT_TRUE(outcome.victim_arrived) << "The caster read: " << outcome.caster_output;
}

// A (3, 4) offset is 5 squares: a save roll of 5 reaches 13 and lands, a roll of 6 passes it.
TEST_F(MageProcTest, SummonDistanceBonusIsTheStraightLineDistance)
{
    const SummonOutcome landed = cast_summon_across_zones(MapSquare { 3, 4 }, 5);
    const SummonOutcome saved = cast_summon_across_zones(MapSquare { 3, 4 }, 6);

    EXPECT_TRUE(landed.victim_arrived) << "The caster read: " << landed.caster_output;
    EXPECT_FALSE(saved.victim_arrived);
}

// A (2, 3) offset is 3.6 squares, counted as 3: a save roll of 7 lands, a roll of 8 is saved.
TEST_F(MageProcTest, SummonDistanceBonusRoundsDown)
{
    const SummonOutcome landed = cast_summon_across_zones(MapSquare { 2, 3 }, 7);
    const SummonOutcome saved = cast_summon_across_zones(MapSquare { 2, 3 }, 8);

    EXPECT_TRUE(landed.victim_arrived) << "The caster read: " << landed.caster_output;
    EXPECT_FALSE(saved.victim_arrived);
}

// Casting from (3, 4) at a victim at (0, 0) gives the same 5 as the opposite way.
TEST_F(MageProcTest, SummonDistanceBonusIsTheSameInBothDirections)
{
    const SummonOutcome landed
        = cast_summon_at_zone(SUMMON_OTHER_ZONE, MapSquare { 3, 4 }, MapSquare { 0, 0 }, 5);
    const SummonOutcome saved
        = cast_summon_at_zone(SUMMON_OTHER_ZONE, MapSquare { 3, 4 }, MapSquare { 0, 0 }, 6);

    EXPECT_TRUE(landed.victim_arrived) << "The caster read: " << landed.caster_output;
    EXPECT_FALSE(saved.victim_arrived);
}

// A save roll of 10 reaches 13 and lands, a roll of 11 passes it.
TEST_F(MageProcTest, SummonWithinTheCastersZoneHasNoDistanceBonus)
{
    const SummonOutcome landed = cast_summon_within_one_zone(10);
    const SummonOutcome saved = cast_summon_within_one_zone(11);

    EXPECT_TRUE(landed.victim_arrived) << "The caster read: " << landed.caster_output;
    EXPECT_FALSE(saved.victim_arrived);
}

// A (12, 16) offset is 20 squares, the bonus at which new_saves_spell() saves whatever the roll.
TEST_F(MageProcTest, SummonAtTwentySquaresAlwaysFails)
{
    const SummonOutcome outcome = cast_summon_across_zones(MapSquare { 12, 16 }, 1);

    EXPECT_FALSE(outcome.victim_arrived);
    EXPECT_EQ(outcome.caster_output, "You failed.\n\r");
}
