#include "fixture_character_maker.h"

#include "character_json.h"
#include "db.h"
#include "handler.h"
#include "limits.h"
#include "owned_character.h"
#include "profession_points.h"
#include "rots/character_creation/character_progression.h"
#include "rots/class_catalog/playable_races.h"
#include "rots/class_catalog/race_traits.h"
#include "rots/class_catalog/skill_catalog.h"
#include "rots/dice/random_source.h"
#include "rots/dice/stdlib_random_source.h"
#include "rots/persistence_codec/player_codec.h"
#include "server_new_character.h"
#include "spells.h"
#include "structs.h"
#include "test_random_utils.h"
#include "utils.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <string>
#include <vector>

extern int top_of_p_table;
extern long top_idnum;
extern const char *specialize_name[];

namespace {

static_assert(rots::class_catalog::MAX_SKILLS == static_cast<std::size_t>(MAX_SKILLS));
static_assert(rots::class_catalog::SPECIALIZATION_COUNT == game_types::PS_Count);
static_assert(rots::class_catalog::LEVEL_MAX == LEVEL_MAX);
static_assert(rots::class_catalog::LEVEL_IMMORT == LEVEL_IMMORT);
static_assert(rots::class_catalog::LEVEL_IMPL == LEVEL_IMPL);
static_assert(rots::class_catalog::SKILL_NATURAL_ATTACK == SKILL_NATURAL_ATTACK);
static_assert(rots::class_catalog::SKILL_STEALTH == SKILL_STEALTH);
static_assert(rots::class_catalog::SKILL_TRAVELLING == SKILL_TRAVELLING);
static_assert(rots::class_catalog::SPELL_BLINK == SPELL_BLINK);
static_assert(rots::class_catalog::SPECIALIZATION_DEFENDER == PLRSPEC_DFND);

constexpr std::uint64_t FIXTURE_IDNUM = 9000001u;
constexpr int FIXTURE_LOAD_ROOM = 1101;
constexpr std::int64_t FIXED_TIME = 1'700'000'000;
constexpr int LEVEL_30_DRAWS = 3'554;
const std::vector<int> EXPECTED_KNOWLEDGE{95, 100, 77};

// Deterministic alternating stream matching the F2 scripted-draw contract.
class AlternatingRandomSource final : public rots::dice::RandomSource {
  public:
    int next_int(int from, int to) override {
        const double sample = unit();
        return from + static_cast<int>(sample * static_cast<double>(to - from + 1));
    }

    int roll_dice(int count, int sides) override {
        int total = 0;
        for (int index = 0; index < count; ++index) {
            total += next_int(1, sides);
        }
        return total;
    }

    double unit() override {
        const double value = (count % 2 == 0) ? 0.75 : 0.625;
        ++count;
        return value;
    }

    int draw_count() const { return count; }

  private:
    int count = 0;
};

// Serializes a stored server character with fixed birth/played fields for deterministic comparison.
std::string saved_document(const char_file_u &stored) {
    character_json::CharacterData record = character_json::character_data_from_store(stored);
    record.timers.birth = 1'600'000'000;
    record.timers.played_seconds = 0;
    return character_json::serialize_character_to_json(record);
}

// Encodes a portable CharacterRecord through persistence_codec and reloads it via the server's
// JSON reader so both wire format and login compatibility are checked.
char_file_u round_trip_to_store(const rots::persistence_dto::CharacterRecord &record) {
    const rots::persistence_codec::Result<std::string> encoded = rots::persistence_codec::encode_character(record);
    EXPECT_TRUE(static_cast<bool>(encoded)) << "encode_character failed";
    char_file_u stored{};
    if (encoded) {
        character_json::CharacterData parsed;
        std::string error;
        EXPECT_TRUE(
            character_json::deserialize_character_from_json(*encoded.value(), &parsed, &error))
            << error;
        EXPECT_TRUE(character_json::apply_character_data_to_store(parsed, &stored, &error))
            << error;
    }
    return stored;
}

std::string saved_document(const rots::persistence_dto::CharacterRecord &record) {
    return saved_document(round_trip_to_store(record));
}

owned_character load_stored_character(const char_file_u &stored) {
    owned_character character;
    store_to_char(&stored, character);
    return character;
}

void expect_same_abilities(const rots::persistence_dto::CharacterRecord::Abilities &expected,
                           const rots::persistence_dto::CharacterRecord::Abilities &actual) {
    EXPECT_EQ(expected.strength, actual.strength);
    EXPECT_EQ(expected.learning, actual.learning);
    EXPECT_EQ(expected.intelligence, actual.intelligence);
    EXPECT_EQ(expected.will, actual.will);
    EXPECT_EQ(expected.dexterity, actual.dexterity);
    EXPECT_EQ(expected.constitution, actual.constitution);
    EXPECT_EQ(expected.hit, actual.hit);
    EXPECT_EQ(expected.mana, actual.mana);
    EXPECT_EQ(expected.move, actual.move);
}

class RotstoolFixtureMaker : public testing::Test {
  protected:
    FixtureSpec::Character make_spec(int level) const {
        FixtureSpec::Character spec;
        spec.name = "testmage";
        spec.race = RACE_HUMAN;
        spec.sex = SEX_FEMALE;
        std::string split_error;
        spec.profession_points =
            rots::class_catalog::ProfessionPoints::create({0, 70, 20, 0, 60}, split_error);
        spec.level = level;
        spec.load_room = rots::domain_ids::RoomVnum{FIXTURE_LOAD_ROOM};
        return spec;
    }

    FixtureSpec::Character make_practised_spec(int level) const {
        FixtureSpec::Character spec = make_spec(level);
        std::string split_error;
        spec.profession_points =
            rots::class_catalog::ProfessionPoints::create({0, 60, 0, 70, 20}, split_error);
        EXPECT_TRUE(spec.profession_points.has_value()) << split_error;
        spec.skill_practices = {
            {SKILL_TRAVELLING, 14}, {SPELL_MAGIC_MISSILE, 7}, {SKILL_STEALTH, 9}};
        return spec;
    }

    FixtureResult make_with_scripted_draws(const FixtureSpec::Character &spec,
                                           int draw_count) const {
        AlternatingRandomSource random;
        const FixtureResult result = make_fixture_character(
            spec, rots::domain_ids::PersistentId{FIXTURE_IDNUM}, FIXED_TIME, "", random);
        EXPECT_EQ(random.draw_count(), draw_count) << "level " << spec.level;
        return result;
    }
};

TEST_F(RotstoolFixtureMaker, CreatesEachRaceAndSexInOrderOnTheServersRandomStream) {
    const new_character_tests::ScopedRandomStream random_stream;
    const std::array<rots::class_catalog::PlayableRace, 10> &races = rots::class_catalog::playable_races();
    ASSERT_EQ(races.size(), 10u);
    constexpr unsigned int SEED = 72'321;
    FixtureSpec::Character spec = make_spec(1);
    spec.name = new_character_tests::CHARACTER_NAME;
    spec.load_room = rots::domain_ids::RoomVnum{login_tests::LOAD_ROOM_VNUM};
    ASSERT_TRUE(spec.profession_points.has_value());
    const rots::class_catalog::ProfessionPoints::Split &split = spec.profession_points->split();

    std::srand(SEED);
    std::vector<std::string> server_documents;
    server_documents.reserve(races.size() * 2);
    for (const rots::class_catalog::PlayableRace &race : races) {
        for (const int sex : {SEX_MALE, SEX_FEMALE}) {
            const new_character_tests::CreationChoice choice{race.race, sex, split};
            new_character_tests::NewCharacter created = new_character_tests::create_on_server(choice);
            created.stored.last_logon = static_cast<long>(FIXED_TIME);
            // The creation dialogue sets wimp_level = 10, not create_on_server().
            created.stored.specials2.wimp_level = 10;
            server_documents.push_back(saved_document(created.stored));
        }
    }
    const int next_server_draw = std::rand();

    std::srand(SEED);
    rots::dice::StdlibRandomSource random;
    std::size_t position = 0;
    for (const rots::class_catalog::PlayableRace &race : races) {
        for (const int sex : {SEX_MALE, SEX_FEMALE}) {
            SCOPED_TRACE(testing::Message() << race.name << " sex " << sex);
            spec.race = race.race;
            spec.sex = sex;
            const FixtureResult result =
                make_fixture_character(spec,
                                       rots::domain_ids::PersistentId{static_cast<std::uint64_t>(
                                           new_character_tests::NEW_IDNUM)},
                                       FIXED_TIME, "", random);
            ASSERT_TRUE(static_cast<bool>(result)) << result.error()->reason;
            EXPECT_TRUE(result.value()->knowledge.empty());
            EXPECT_EQ(result.value()->record.birth, FIXED_TIME);
            EXPECT_EQ(result.value()->record.played_seconds, 0);
            EXPECT_EQ(result.value()->record.last_logon, FIXED_TIME);
            EXPECT_EQ(saved_document(result.value()->record), server_documents[position]);
            ++position;
        }
    }
    EXPECT_EQ(std::rand(), next_server_draw);
}

TEST_F(RotstoolFixtureMaker, PreservesProgressionAndPracticeOrderThroughTheLastLevel) {
    struct Progression {
        int level;
        int draws;
        int experience;
        int mini_level;
        int sessions;
        int mage;
        int ranger;
        int warrior;
        int hit;
        int mana;
        int move;
    };
    constexpr Progression CASES[] = {
        {1, 71, 3'000, 141, 16, 1, 1, 0, 18, 64, 116},
        {2, 130, 6'000, 200, 22, 1, 1, 0, 22, 64, 116},
        {6, 554, 54'000, 600, 46, 4, 5, 2, 44, 64, 116},
        {30, LEVEL_30_DRAWS, 1'350'000, 3'000, 190, 23, 25, 13, 182, 64, 116},
        {LEVEL_IMPL, 12'304, 15'000'000, 10'000, 610, 23, 25, 13, 182, 64, 116},
    };

    for (const Progression &expected : CASES) {
        SCOPED_TRACE(expected.level);
        const FixtureResult result =
            make_with_scripted_draws(make_practised_spec(expected.level), expected.draws);
        ASSERT_TRUE(static_cast<bool>(result)) << result.error()->reason;
        const rots::persistence_dto::CharacterRecord &record = result.value()->record;
        EXPECT_EQ(record.level, expected.level);
        EXPECT_EQ(record.points.experience, expected.experience);
        EXPECT_EQ(record.mini_level, expected.mini_level);
        EXPECT_EQ(record.max_mini_level, expected.mini_level);
        EXPECT_EQ(record.spells_to_learn, expected.sessions);
        EXPECT_EQ(record.professions[0].level, expected.mage);
        EXPECT_EQ(record.professions[1].level, 0);
        EXPECT_EQ(record.professions[2].level, expected.ranger);
        EXPECT_EQ(record.professions[3].level, expected.warrior);
        EXPECT_EQ(record.temporary_abilities.hit, expected.hit);
        EXPECT_EQ(record.temporary_abilities.mana, expected.mana);
        EXPECT_EQ(record.temporary_abilities.move, expected.move);
        EXPECT_EQ(record.skills[SKILL_TRAVELLING], 14);
        EXPECT_EQ(record.skills[SPELL_MAGIC_MISSILE], 7);
        EXPECT_EQ(record.skills[SKILL_STEALTH], 9);
        EXPECT_EQ(result.value()->knowledge, EXPECTED_KNOWLEDGE);
        EXPECT_EQ(record.points.gold, 275);
        EXPECT_EQ(record.rolled_abilities.hit, 10);
        EXPECT_EQ(record.rolled_abilities.mana, 40);
        EXPECT_EQ(record.rolled_abilities.move, 80);

        if (expected.level == LEVEL_IMPL) {
            EXPECT_EQ(record.race, RACE_GOD);
            EXPECT_EQ(record.full, 255);
            EXPECT_EQ(record.thirst, 255);
            EXPECT_EQ(record.drunk, 255);
        } else {
            EXPECT_EQ(record.race, RACE_HUMAN);
            EXPECT_EQ(record.full, 48);
            EXPECT_EQ(record.thirst, 48);
            EXPECT_EQ(record.drunk, 0);
        }
    }
}

TEST_F(RotstoolFixtureMaker, AcceptsTheExactDerivedLimitsAndRejectsOneExtraPointInEachPool) {
    FixtureSpec::Character spec = make_practised_spec(30);
    spec.stored.constitution = 25;
    spec.stored.dexterity = 20;
    spec.stored.intelligence = 22;
    spec.stored.learning = 30;
    spec.stored.max_stamina = 300;
    spec.stored.specialization = game_types::PS_Defender;
    spec.stored.gold = 0;
    spec.stored.hunger = 0;
    spec.stored.thirst = -1;
    spec.hit = 279;
    spec.mana = 375;
    spec.move = 173;

    const FixtureResult ok = make_with_scripted_draws(spec, LEVEL_30_DRAWS);
    ASSERT_TRUE(static_cast<bool>(ok)) << ok.error()->reason;
    EXPECT_EQ(ok.value()->record.points.gold, 0);
    EXPECT_EQ(ok.value()->record.full, 0);
    EXPECT_EQ(ok.value()->record.thirst, -1);
    EXPECT_EQ(ok.value()->record.specialization, game_types::PS_Defender);
    EXPECT_EQ(ok.value()->record.temporary_abilities.hit, 279);
    EXPECT_EQ(ok.value()->record.temporary_abilities.mana, 375);
    EXPECT_EQ(ok.value()->record.temporary_abilities.move, 173);
    EXPECT_EQ(ok.value()->knowledge, EXPECTED_KNOWLEDGE);

    const char_file_u round_tripped = round_trip_to_store(ok.value()->record);
    const owned_character loaded = load_stored_character(round_tripped);
    EXPECT_EQ(GET_MAX_HIT(loaded.get()), 279);
    EXPECT_EQ(GET_MAX_MANA(loaded.get()), 375);
    EXPECT_EQ(GET_MAX_MOVE(loaded.get()), 173);
    EXPECT_EQ(GET_HIT(loaded.get()), 279);
    EXPECT_EQ(GET_MANA(loaded.get()), 375);
    EXPECT_EQ(GET_MOVE(loaded.get()), 173);

    // Check order is hit, then mana, then move when multiple pools exceed maximums.
    spec.hit = 280;
    spec.mana = 376;
    spec.move = 174;
    const FixtureResult bad_hit = make_with_scripted_draws(spec, LEVEL_30_DRAWS);
    ASSERT_FALSE(static_cast<bool>(bad_hit));
    EXPECT_EQ(bad_hit.error()->stage, "validate");
    EXPECT_EQ(bad_hit.error()->item, "hit");
    EXPECT_EQ(bad_hit.error()->reason, "Testmage's hit 280 is above its maximum of 279.");

    spec.hit = 279;
    spec.mana = 376;
    const FixtureResult bad_mana = make_with_scripted_draws(spec, LEVEL_30_DRAWS);
    ASSERT_FALSE(static_cast<bool>(bad_mana));
    EXPECT_EQ(bad_mana.error()->item, "mana");
    EXPECT_EQ(bad_mana.error()->reason, "Testmage's mana 376 is above its maximum of 375.");

    spec.mana = 375;
    spec.move = 174;
    const FixtureResult bad_move = make_with_scripted_draws(spec, LEVEL_30_DRAWS);
    ASSERT_FALSE(static_cast<bool>(bad_move));
    EXPECT_EQ(bad_move.error()->item, "move");
    EXPECT_EQ(bad_move.error()->reason, "Testmage's move 174 is above its maximum of 173.");
}

TEST_F(RotstoolFixtureMaker, MissingPointsRefuseTheSecondCharacterWithoutDrawing) {
    const FixtureSpec::Character first = make_practised_spec(2);
    FixtureSpec::Character second = make_spec(2);
    second.name = "second";
    second.profession_points.reset();

    ASSERT_TRUE(static_cast<bool>(make_with_scripted_draws(first, 130)));
    const FixtureResult rejected = make_with_scripted_draws(second, 0);
    ASSERT_FALSE(static_cast<bool>(rejected));
    EXPECT_EQ(rejected.error()->stage, "draft");
    EXPECT_EQ(rejected.error()->item, "profession");
    EXPECT_EQ(rejected.error()->reason, "The character has no profession points.");
}

TEST_F(RotstoolFixtureMaker, MakesACustomMageAtTheRequestedLevelAndLeavesGlobalsUntouched) {
    const int saved_top_of_p_table = top_of_p_table;
    const long saved_top_idnum = top_idnum;
    top_of_p_table = 0; // Would promote level-1 characters to implementor in legacy do_start.
    AlternatingRandomSource random;
    const FixtureResult level_one = make_fixture_character(
        make_spec(1), rots::domain_ids::PersistentId{FIXTURE_IDNUM}, FIXED_TIME, "", random);
    ASSERT_TRUE(static_cast<bool>(level_one)) << level_one.error()->reason;
    EXPECT_EQ(level_one.value()->record.level, 1);

    const FixtureResult result = make_fixture_character(
        make_spec(30), rots::domain_ids::PersistentId{FIXTURE_IDNUM}, FIXED_TIME, "", random);
    top_of_p_table = saved_top_of_p_table;
    ASSERT_TRUE(static_cast<bool>(result)) << result.error()->reason;
    const rots::persistence_dto::CharacterRecord &record = result.value()->record;
    EXPECT_EQ(record.level, 30);
    EXPECT_EQ(record.persistent_id.value(), FIXTURE_IDNUM);
    EXPECT_EQ(record.load_room.value(), FIXTURE_LOAD_ROOM);
    EXPECT_EQ(record.last_logon, FIXED_TIME);
    EXPECT_EQ(record.name, "Testmage");
    EXPECT_EQ(record.professions[0].coeff, 70);
    EXPECT_EQ(record.professions[1].coeff, 20);
    EXPECT_EQ(record.professions[2].coeff, 0);
    EXPECT_EQ(record.professions[3].coeff, 60);
    EXPECT_EQ(top_idnum, saved_top_idnum);
}

TEST_F(RotstoolFixtureMaker, ReachesAnImmortalLevelAndRejectsOutOfRangeLevels) {
    AlternatingRandomSource imm_rng;
    const FixtureResult immortal = make_fixture_character(
        make_spec(95), rots::domain_ids::PersistentId{FIXTURE_IDNUM}, FIXED_TIME, "", imm_rng);
    ASSERT_TRUE(static_cast<bool>(immortal)) << immortal.error()->reason;
    EXPECT_EQ(immortal.value()->record.level, 95);
    EXPECT_EQ(immortal.value()->record.race, RACE_GOD);

    const FixtureResult too_low = make_with_scripted_draws(make_spec(0), 71);
    ASSERT_FALSE(static_cast<bool>(too_low));
    EXPECT_EQ(too_low.error()->stage, "progress");
    EXPECT_EQ(too_low.error()->item, "level");
    EXPECT_EQ(too_low.error()->reason, "testmage's level 0 is outside 1 to 100.");

    AlternatingRandomSource high_rng;
    const FixtureResult too_high = make_fixture_character(make_spec(LEVEL_IMPL + 1),
                                                 rots::domain_ids::PersistentId{FIXTURE_IDNUM},
                                                 FIXED_TIME, "", high_rng);
    ASSERT_FALSE(static_cast<bool>(too_high));
    EXPECT_EQ(too_high.error()->stage, "progress");
    EXPECT_EQ(too_high.error()->item, "level");
}

TEST_F(RotstoolFixtureMaker, SameSeedMakesTheSameCharacter) {
    const FixtureSpec::Character spec = make_spec(30);
    std::srand(1234);
    rots::dice::StdlibRandomSource random;
    const FixtureResult first = make_fixture_character(spec, rots::domain_ids::PersistentId{FIXTURE_IDNUM},
                                              FIXED_TIME, "", random);
    std::srand(1234);
    const FixtureResult second = make_fixture_character(spec, rots::domain_ids::PersistentId{FIXTURE_IDNUM},
                                               FIXED_TIME, "", random);
    ASSERT_TRUE(static_cast<bool>(first)) << first.error()->reason;
    ASSERT_TRUE(static_cast<bool>(second)) << second.error()->reason;
    expect_same_abilities(first.value()->record.rolled_abilities,
                          second.value()->record.rolled_abilities);
    expect_same_abilities(first.value()->record.temporary_abilities,
                          second.value()->record.temporary_abilities);
    for (std::size_t prof = 0; prof < 4; ++prof) {
        EXPECT_EQ(first.value()->record.professions[prof].level,
                  second.value()->record.professions[prof].level);
    }
}

TEST_F(RotstoolFixtureMaker, RefusesALevelItCannotReach) {
    AlternatingRandomSource random;
    const FixtureResult result = make_fixture_character(
        make_spec(0), rots::domain_ids::PersistentId{FIXTURE_IDNUM}, FIXED_TIME, "", random);
    ASSERT_FALSE(static_cast<bool>(result));
    EXPECT_EQ(result.error()->stage, "progress");
    EXPECT_EQ(result.error()->item, "level");
}

TEST_F(RotstoolFixtureMaker, LoginReadsStoredValuesAndCurrentPools) {
    FixtureSpec::Character spec = make_spec(30);
    spec.stored.gold = 500;
    spec.stored.spirit = 120;
    spec.stored.alignment = -400;
    spec.stored.specialization = PLRSPEC_FIRE;
    spec.stored.drunk = 3;
    spec.stored.hunger = 10;
    spec.stored.thirst = -1;
    spec.stored.strength = 21;
    spec.stored.intelligence = 22;
    spec.stored.will = 23;
    spec.stored.dexterity = 24;
    spec.stored.constitution = 25;
    spec.stored.learning = 26;
    spec.stored.max_stamina = 300;
    spec.hit = 50;
    spec.mana = 200;
    spec.move = 30;

    const std::int64_t recent_logon = static_cast<std::int64_t>(std::time(nullptr));
    AlternatingRandomSource random;
    const FixtureResult result = make_fixture_character(spec, rots::domain_ids::PersistentId{FIXTURE_IDNUM},
                                               recent_logon, "", random);
    ASSERT_TRUE(static_cast<bool>(result)) << result.error()->reason;

    const char_file_u stored = round_trip_to_store(result.value()->record);
    EXPECT_EQ(stored.points.gold, 500);
    EXPECT_EQ(stored.points.spirit, 120);
    EXPECT_EQ(stored.specials2.alignment, -400);
    EXPECT_EQ(stored.profs.specialization, PLRSPEC_FIRE);
    EXPECT_EQ(stored.specials2.conditions[DRUNK], 3);
    EXPECT_EQ(stored.specials2.conditions[FULL], 10);
    EXPECT_EQ(stored.specials2.conditions[THIRST], -1);

    const owned_character character = load_stored_character(stored);
    EXPECT_EQ(character->constabilities.str, 21);
    EXPECT_EQ(character->abilities.str, 21);
    EXPECT_EQ(character->tmpabilities.str, 21);
    EXPECT_EQ(character->constabilities.intel, 22);
    EXPECT_EQ(character->abilities.intel, 22);
    EXPECT_EQ(character->tmpabilities.intel, 22);
    EXPECT_EQ(character->constabilities.wil, 23);
    EXPECT_EQ(character->abilities.wil, 23);
    EXPECT_EQ(character->tmpabilities.wil, 23);
    EXPECT_EQ(character->constabilities.dex, 24);
    EXPECT_EQ(character->abilities.dex, 24);
    EXPECT_EQ(character->tmpabilities.dex, 24);
    EXPECT_EQ(character->constabilities.con, 25);
    EXPECT_EQ(character->abilities.con, 25);
    EXPECT_EQ(character->tmpabilities.con, 25);
    EXPECT_EQ(character->constabilities.lea, 26);
    EXPECT_EQ(character->abilities.lea, 26);
    EXPECT_EQ(character->tmpabilities.lea, 26);
    EXPECT_EQ(character->constabilities.mana, 300);
    EXPECT_GE(GET_MAX_MANA(character.get()), 300);
    EXPECT_EQ(GET_SPEC(character.get()), PLRSPEC_FIRE);
    EXPECT_EQ(GET_HIT(character.get()), 50);
    EXPECT_EQ(GET_MANA(character.get()), 200);
    EXPECT_EQ(GET_MOVE(character.get()), 30);
}

TEST_F(RotstoolFixtureMaker, AcceptsASetManaUpToTheStoredMaximumStamina) {
    FixtureSpec::Character spec = make_spec(30);
    spec.stored.max_stamina = 1000;
    spec.mana = 900;
    const std::int64_t recent_logon = static_cast<std::int64_t>(std::time(nullptr));
    AlternatingRandomSource random;
    const FixtureResult result = make_fixture_character(spec, rots::domain_ids::PersistentId{FIXTURE_IDNUM},
                                               recent_logon, "", random);
    ASSERT_TRUE(static_cast<bool>(result)) << result.error()->reason;
    EXPECT_EQ(result.value()->record.temporary_abilities.mana, 900);
    const owned_character loaded =
        load_stored_character(round_trip_to_store(result.value()->record));
    EXPECT_EQ(GET_MANA(loaded.get()), 900);
}

TEST_F(RotstoolFixtureMaker, RejectsInvalidDraftsAndOutOfRangeSkillIndicesWithoutDrawing) {
    FixtureSpec::Character bad_name = make_spec(1);
    bad_name.name = "a1";
    const FixtureResult name_res = make_with_scripted_draws(bad_name, 0);
    ASSERT_FALSE(static_cast<bool>(name_res));
    EXPECT_EQ(name_res.error()->stage, "draft");
    EXPECT_EQ(name_res.error()->item, "name");

    FixtureSpec::Character bad_race = make_spec(1);
    bad_race.race = RACE_HIGH;
    const FixtureResult race_res = make_with_scripted_draws(bad_race, 0);
    ASSERT_FALSE(static_cast<bool>(race_res));
    EXPECT_EQ(race_res.error()->stage, "draft");
    EXPECT_EQ(race_res.error()->item, "race");

    FixtureSpec::Character bad_sex = make_spec(1);
    bad_sex.sex = SEX_NEUTRAL;
    const FixtureResult sex_res = make_with_scripted_draws(bad_sex, 0);
    ASSERT_FALSE(static_cast<bool>(sex_res));
    EXPECT_EQ(sex_res.error()->stage, "draft");
    EXPECT_EQ(sex_res.error()->item, "sex");

    for (int bad_index : {-1, MAX_SKILLS}) {
        FixtureSpec::Character bad_skill = make_spec(1);
        bad_skill.skill_practices = {{bad_index, 5}};
        const FixtureResult skill_res = make_with_scripted_draws(bad_skill, 71);
        ASSERT_FALSE(static_cast<bool>(skill_res));
        EXPECT_EQ(skill_res.error()->stage, "validate");
        EXPECT_EQ(skill_res.error()->item, "skills");
    }
}

TEST_F(RotstoolFixtureMaker, MatchesLegacySkillAndSpecializationTablesCompletely) {
    const skill_data *legacy_skills = get_skill_array();
    for (int index = 0; index < MAX_SKILLS; ++index) {
        const rots::class_catalog::SkillEntry *entry = rots::class_catalog::skill_at(index);
        ASSERT_NE(entry, nullptr) << index;
        EXPECT_EQ(entry->name, legacy_skills[index].name) << index;
        EXPECT_EQ(entry->profession, static_cast<int>(legacy_skills[index].type)) << index;
        EXPECT_EQ(entry->level, static_cast<int>(legacy_skills[index].level)) << index;
        const int expected_diff =
            legacy_skills[index].learn_diff == 0 ? 10 : legacy_skills[index].learn_diff;
        EXPECT_EQ(entry->learn_diff, expected_diff) << index;
        if (legacy_skills[index].name[0] != '\0') {
            const std::optional<int> catalog_index = rots::class_catalog::find_skill_index_for_file_key(entry->file_key);
            ASSERT_TRUE(catalog_index.has_value()) << index << " (" << entry->file_key << ")";
            EXPECT_EQ(*catalog_index,
                character_json::skill_index_for_file_key(entry->file_key))
                << index << " (" << entry->file_key << ")";
        } else {
            EXPECT_TRUE(entry->file_key.empty()) << index;
        }
    }
    for (int spec = 0; spec < game_types::PS_Count; ++spec) {
        EXPECT_EQ(rots::class_catalog::specialization_name(spec), specialize_name[spec]) << spec;
        EXPECT_EQ(rots::class_catalog::find_specialization_named(specialize_name[spec]), spec)
            << spec;
    }
}

TEST_F(RotstoolFixtureMaker, CountsKnowledgeBelowZeroAsTheServerStoresIt) {
    // Without ranger points, travelling comes to -5, which the server stores as 251.
    FixtureSpec::Character spec = make_spec(1);
    spec.skill_practices = {{SKILL_TRAVELLING, 14}};
    const auto make = [&spec] {
        AlternatingRandomSource random;
        return make_fixture_character(spec, rots::domain_ids::PersistentId{FIXTURE_IDNUM},
                                      FIXED_TIME, "", random);
    };
    const FixtureResult made = make();
    ASSERT_TRUE(static_cast<bool>(made)) << made.error()->reason;
    EXPECT_EQ(made.value()->knowledge, std::vector<int>{251});

    const rots::persistence_dto::CharacterRecord &record = made.value()->record;
    const int highest_move = record.rolled_abilities.move +
                             record.temporary_abilities.constitution + 20 +
                             record.professions[2].level + 251 / 4;
    spec.move = highest_move;
    EXPECT_TRUE(static_cast<bool>(make()));
    spec.move = highest_move + 1;
    EXPECT_FALSE(static_cast<bool>(make()));
}

TEST_F(RotstoolFixtureMaker, MatchesLegacyRecalcSkillsAcrossAll256Slots) {
    AlternatingRandomSource random;
    const FixtureSpec::Character spec = make_practised_spec(20);
    const FixtureResult made = make_fixture_character(spec, rots::domain_ids::PersistentId{FIXTURE_IDNUM},
                                             FIXED_TIME, "", random);
    ASSERT_TRUE(static_cast<bool>(made)) << made.error()->reason;
    rots::persistence_dto::CharacterRecord record = made.value()->record;
    const skill_data *legacy_skills = get_skill_array();
    for (int slot = 1; slot < MAX_SKILLS; ++slot) {
        // persistence_codec forbids nonzero values in slot 126 (duplicate "trash" key).
        if (slot != 126 && legacy_skills[slot].name[0] != '\0') {
            record.skills[static_cast<std::size_t>(slot)] = (slot % 11) + 1;
        }
    }
    record.skills[rots::class_catalog::SKILL_WEAPON_MASTERY] = 9;

    const rots::character_creation::SkillKnowledge actual = rots::character_creation::compute_knowledge(record);
    const char_file_u stored = round_trip_to_store(record);
    const owned_character legacy = load_stored_character(stored);
    // load_stored_character does not allocate knowledge or skills; provide temporary storage.
    std::array<byte, MAX_SKILLS> legacy_knowledge{};
    std::array<byte, MAX_SKILLS> legacy_skills_buf{};
    for (int slot = 0; slot < MAX_SKILLS; ++slot) {
        legacy_skills_buf[static_cast<std::size_t>(slot)] =
            static_cast<byte>(record.skills[static_cast<std::size_t>(slot)]);
    }
    legacy->knowledge = legacy_knowledge.data();
    legacy->skills = legacy_skills_buf.data();
    recalc_skills(legacy.get());
    legacy->knowledge = nullptr;
    legacy->skills = nullptr;
    for (int slot = 1; slot < MAX_SKILLS; ++slot) {
        const auto index = static_cast<std::size_t>(slot);
        EXPECT_EQ(actual[index], static_cast<int>(legacy_knowledge[index])) << "slot " << slot;
    }
}

TEST_F(RotstoolFixtureMaker, MatchesLegacyProgressionAcrossSeedsRacesAndHighLevels) {
    const new_character_tests::ScopedRandomStream random_stream;
    const std::array<rots::class_catalog::PlayableRace, 10> &races = rots::class_catalog::playable_races();
    FixtureSpec::Character spec = make_spec(1);
    spec.name = new_character_tests::CHARACTER_NAME;
    spec.load_room = rots::domain_ids::RoomVnum{login_tests::LOAD_ROOM_VNUM};
    ASSERT_TRUE(spec.profession_points.has_value());
    const rots::class_catalog::ProfessionPoints::Split &split = spec.profession_points->split();

    constexpr unsigned int SEEDS[] = {101u, 9001u};
    constexpr int LEVELS[] = {7, 30, 95, LEVEL_IMPL};
    for (const unsigned int seed : SEEDS) {
        for (const int target_level : LEVELS) {
            for (const rots::class_catalog::PlayableRace &race : races) {
                SCOPED_TRACE(testing::Message() << "seed=" << seed << " level=" << target_level
                                                << " race=" << race.name);
                spec.race = race.race;
                spec.sex = SEX_MALE;
                spec.level = target_level;

                std::srand(seed);
                const new_character_tests::CreationChoice choice{race.race, SEX_MALE, split};
                new_character_tests::NewCharacter created = new_character_tests::create_on_server(choice);
                owned_character legacy = load_stored_character(created.stored);
                std::array<byte, MAX_SKILLS> legacy_knowledge{};
                std::array<byte, MAX_SKILLS> legacy_skills_buf{};
                legacy->knowledge = legacy_knowledge.data();
                legacy->skills = legacy_skills_buf.data();
                const new_character_tests::ScopedCreationConnection connection(*legacy);
                const int exp_needed = xp_to_level(target_level) - GET_EXP(legacy.get());
                if (exp_needed > 0) {
                    gain_exp_regardless(legacy.get(), exp_needed);
                }
                recalc_skills(legacy.get());
                affect_total(legacy.get());
                legacy->specials2.load_room = login_tests::LOAD_ROOM_VNUM;
                char_file_u legacy_stored{};
                char_to_store(legacy.get(), &legacy_stored);
                legacy->knowledge = nullptr;
                legacy->skills = nullptr;
                legacy_stored.last_logon = static_cast<long>(FIXED_TIME);
                legacy_stored.specials2.load_room = login_tests::LOAD_ROOM_VNUM;
                legacy_stored.specials2.wimp_level = 10;
                const std::string expected_doc = saved_document(legacy_stored);
                const int next_server_draw = std::rand();

                std::srand(seed);
                rots::dice::StdlibRandomSource random;
                const FixtureResult actual = make_fixture_character(
                    spec,
                    rots::domain_ids::PersistentId{
                        static_cast<std::uint64_t>(new_character_tests::NEW_IDNUM)},
                    FIXED_TIME, "", random);
                ASSERT_TRUE(static_cast<bool>(actual)) << actual.error()->reason;
                EXPECT_EQ(saved_document(actual.value()->record), expected_doc);
                EXPECT_EQ(std::rand(), next_server_draw);
            }
        }
    }
}

} // namespace
