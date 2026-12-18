#include "fixture_character_maker.h"

#include "account_management.h"
#include "character_json.h"
#include "db.h"
#include "owned_character.h"
#include "profession_points.h"
#include "rots/class_catalog/playable_races.h"
#include "rotstool_fixture_files.h"
#include "server_new_character.h"
#include "spells.h"
#include "structs.h"
#include "temporary_working_directory.h"
#include "test_random_utils.h"
#include "utils.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

extern int top_of_p_table;
extern long top_idnum;

namespace {

// The idnum every test hands the maker.
constexpr long fixture_idnum = 9000001;

// The room every test character loads into.
constexpr int fixture_load_room = 1101;

// The level-30 ranger split consumes the same draws before applying any overrides.
constexpr int LEVEL_30_DRAWS = 3'554;

// Percentages in spec order (travelling, magic missile, stealth).
const std::vector<int> EXPECTED_KNOWLEDGE { 95, 100, 77 };

// Sets top_of_p_table for one test and puts its previous value back when the test ends.
class ScopedPlayerTableTop {
public:
    explicit ScopedPlayerTableTop(int scoped_value)
        : saved_value(top_of_p_table)
    {
        top_of_p_table = scoped_value;
    }

    ~ScopedPlayerTableTop()
    {
        top_of_p_table = saved_value;
    }

    ScopedPlayerTableTop(const ScopedPlayerTableTop&) = delete;
    ScopedPlayerTableTop& operator=(const ScopedPlayerTableTop&) = delete;

private:
    // top_of_p_table before this object changed it.
    int saved_value;
};

// Returns the character stored, read back the way login reads a player file.
owned_character load_stored_character(const char_file_u& stored)
{
    owned_character character;
    store_to_char(&stored, character);
    return character;
}

// Compare every named field in the character file except the two separately bounded wall-clock values.
std::string saved_document(const char_file_u& stored)
{
    auto record = character_json::character_data_from_store(stored);
    record.timers.birth = 1'600'000'000;
    record.timers.played_seconds = 0;
    return character_json::serialize_character_to_json(record);
}

// Expects two ability sets to hold the same values.
void expect_same_abilities(const char_ability_data& expected, const char_ability_data& actual)
{
    EXPECT_EQ(expected.str, actual.str);
    EXPECT_EQ(expected.lea, actual.lea);
    EXPECT_EQ(expected.intel, actual.intel);
    EXPECT_EQ(expected.wil, actual.wil);
    EXPECT_EQ(expected.dex, actual.dex);
    EXPECT_EQ(expected.con, actual.con);
    EXPECT_EQ(expected.hit, actual.hit);
    EXPECT_EQ(expected.mana, actual.mana);
    EXPECT_EQ(expected.move, actual.move);
}

} // namespace

// Gives each test a temporary lib holding one account, as the working directory.
class RotstoolFixtureMaker : public testing::Test {
protected:
    void SetUp() override
    {
        // Values another test queued for the wrapped number() would otherwise be used here.
        clear_test_random_values();

        std::error_code error;
        ASSERT_FALSE(HasFailure()) << "Temporary working directory unavailable";
        lib = std::filesystem::current_path(error);
        ASSERT_FALSE(error) << error.message();
        std::filesystem::permissions(".", std::filesystem::perms::owner_all, error);
        ASSERT_FALSE(error) << error.message();

        now = static_cast<long>(std::time(nullptr));
        account::AccountData account;
        std::string account_error;
        ASSERT_TRUE(account::create_account_for_email(lib.string(), "maker@example.com", "Maker1pass", now, &account,
            &account_error))
            << account_error;
        account_name = account.account_name;
    }

    // Returns a human female with a 70/20/0/60 split at the given level.
    FixtureSpec::Character make_spec(int level) const
    {
        FixtureSpec::Character spec;
        spec.name = "testmage";
        spec.race = RACE_HUMAN;
        spec.sex = SEX_FEMALE;
        std::string split_error;
        spec.profession_points = ProfessionPoints::create({ 0, 70, 20, 0, 60 }, split_error);
        spec.level = level;
        spec.load_room = rots::domain_ids::RoomVnum { fixture_load_room };
        return spec;
    }

    // Uses a ranger-heavy split so travelling and stealth both affect the derived limits.
    [[nodiscard]] FixtureSpec::Character make_practised_spec(int level) const
    {
        FixtureSpec::Character spec = make_spec(level);
        std::string split_error;
        spec.profession_points = ProfessionPoints::create({ 0, 60, 0, 70, 20 }, split_error);
        EXPECT_TRUE(spec.profession_points.has_value()) << split_error;
        spec.skill_practices = { { SKILL_TRAVELLING, 14 }, { SPELL_MAGIC_MISSILE, 7 }, { SKILL_STEALTH, 9 } };
        return spec;
    }

    // Checks the draw count even on refusal. Each four alternating rolls give 5, 4, 5, 4
    // in some order, so the six abilities total 84 and pass both roll windows.
    [[nodiscard]] bool make_with_scripted_draws(const FixtureSpec::Character& spec, int draw_count,
        char_file_u& out_stored, std::vector<int>& out_knowledge, std::string& out_error) const
    {
        constexpr long LAST_LOGON = 1'700'000'000;
        for (int draw = 0; draw < draw_count; ++draw) {
            double value = 0.625;
            if (draw % 2 == 0) {
                value = 0.75;
            }
            push_test_random_value(value);
        }

        constexpr double MARKER = 0.125;
        push_test_random_value(MARKER);
        const bool made = make_fixture_character(spec, account_name, fixture_idnum, LAST_LOGON, out_stored,
            out_knowledge, out_error);
        const double next_draw = number();
        clear_test_random_values();
        EXPECT_EQ(next_draw, MARKER) << "Expected " << draw_count << " draws at level " << spec.level;
        return made;
    }

    // Owns a unique directory and restores the caller directory after every test.
    rots_tests::TemporaryWorkingDirectory scratch;
    // The temporary lib the test makes characters in.
    std::filesystem::path lib;
    // The account the test's characters belong to, on disk without them.
    std::string account_name;
    // The time passed to the maker as the last logon.
    long now = 0;
};

TEST_F(RotstoolFixtureMaker, CreatesEachRaceAndSexInOrderOnTheServersRandomStream)
{
    const new_character_tests::ScopedRandomStream random_stream;
    const auto& races = rots::class_catalog::playable_races();
    ASSERT_EQ(races.size(), 10u);
    constexpr unsigned int SEED = 72'321;
    constexpr long LAST_LOGON = 1'700'000'000;
    FixtureSpec::Character spec = make_spec(1);
    spec.name = new_character_tests::CHARACTER_NAME;
    spec.load_room = rots::domain_ids::RoomVnum { login_tests::LOAD_ROOM_VNUM };
    ASSERT_TRUE(spec.profession_points.has_value());
    const auto& split = spec.profession_points->split();

    std::srand(SEED);
    std::vector<std::string> server_documents;
    server_documents.reserve(races.size() * 2);
    for (const auto& race : races) {
        for (const int sex : { SEX_MALE, SEX_FEMALE }) {
            const new_character_tests::CreationChoice choice { race.race, sex, split };
            auto created = new_character_tests::create_on_server(choice);
            created.stored.last_logon = LAST_LOGON;
            std::string document = saved_document(created.stored);
            server_documents.push_back(std::move(document));
        }
    }
    const int next_server_draw = std::rand();

    std::srand(SEED);
    std::size_t position = 0;
    std::vector<int> knowledge;
    std::string error_message;
    for (const auto& race : races) {
        for (const int sex : { SEX_MALE, SEX_FEMALE }) {
            SCOPED_TRACE(testing::Message() << race.name << " sex " << sex);
            spec.race = race.race;
            spec.sex = sex;
            char_file_u stored { };
            const auto started_at = std::time(nullptr);
            ASSERT_TRUE(make_fixture_character(spec, account_name, new_character_tests::NEW_IDNUM,
                LAST_LOGON, stored, knowledge, error_message))
                << error_message;
            const auto finished_at = std::time(nullptr);
            EXPECT_GE(stored.birth, started_at);
            EXPECT_LE(stored.birth, finished_at);
            EXPECT_GE(stored.played, 0);
            EXPECT_LE(stored.played, finished_at - started_at);
            EXPECT_TRUE(knowledge.empty());
            const auto actual = saved_document(stored);
            EXPECT_EQ(actual, server_documents[position]);
            ++position;
        }
    }
    const int next_fixture_draw = std::rand();
    EXPECT_EQ(next_fixture_draw, next_server_draw);
}

TEST_F(RotstoolFixtureMaker, PreservesProgressionAndPracticeOrderThroughTheLastLevel)
{
    // Results observed for fixed draws, including the reroll at six and conversion to a god.
    struct Progression {
        int level; // Requested whole level.
        int draws; // Rolls consumed through this level.
        int experience; // Saved XP, including the starting grant.
        int mini_level; // Saved progress between whole levels.
        int sessions; // Practice sessions available at this level.
        int mage; // Levels earned in the secondary profession.
        int ranger; // Levels earned in the primary profession.
        int warrior; // Levels earned in the weakest nonzero profession.
        int hit; // Current HP after applying stealth.
        int mana; // Current mana after levelling.
        int move; // Current movement after travelling.
    };
    constexpr Progression CASES[] = {
        { 1, 71, 3'000, 141, 16, 1, 1, 0, 18, 64, 116 },
        { 2, 130, 6'000, 200, 22, 1, 1, 0, 22, 64, 116 },
        { 6, 554, 54'000, 600, 46, 4, 5, 2, 44, 64, 116 },
        { 30, LEVEL_30_DRAWS, 1'350'000, 3'000, 190, 23, 25, 13, 182, 64, 116 },
        { LEVEL_IMPL, 12'304, 15'000'000, 10'000, 610, 23, 25, 13, 182, 64, 116 },
    };

    std::vector<int> knowledge;
    std::string error_message;
    for (const auto& expected : CASES) {
        SCOPED_TRACE(expected.level);
        const auto spec = make_practised_spec(expected.level);
        char_file_u stored { };
        ASSERT_TRUE(make_with_scripted_draws(spec, expected.draws, stored, knowledge, error_message))
            << error_message;
        EXPECT_EQ(stored.level, expected.level);
        EXPECT_EQ(stored.points.exp, expected.experience);
        EXPECT_EQ(stored.specials2.mini_level, expected.mini_level);
        EXPECT_EQ(stored.specials2.max_mini_level, expected.mini_level);
        EXPECT_EQ(stored.specials2.spells_to_learn, expected.sessions);
        EXPECT_EQ(stored.profs.prof_level[PROF_MAGE], expected.mage);
        EXPECT_EQ(stored.profs.prof_level[PROF_CLERIC], 0);
        EXPECT_EQ(stored.profs.prof_level[PROF_RANGER], expected.ranger);
        EXPECT_EQ(stored.profs.prof_level[PROF_WARRIOR], expected.warrior);
        EXPECT_EQ(stored.tmpabilities.hit, expected.hit);
        EXPECT_EQ(stored.tmpabilities.mana, expected.mana);
        EXPECT_EQ(stored.tmpabilities.move, expected.move);
        EXPECT_EQ(stored.skills[SKILL_TRAVELLING], 14);
        EXPECT_EQ(stored.skills[SPELL_MAGIC_MISSILE], 7);
        EXPECT_EQ(stored.skills[SKILL_STEALTH], 9);
        EXPECT_EQ(knowledge, EXPECTED_KNOWLEDGE);
        EXPECT_EQ(stored.points.gold, 275);
        EXPECT_EQ(stored.constabilities.hit, 10);
        EXPECT_EQ(stored.constabilities.mana, 40);
        EXPECT_EQ(stored.constabilities.move, 80);

        if (expected.level == LEVEL_IMPL) {
            EXPECT_EQ(stored.race, RACE_GOD);
            EXPECT_EQ(stored.specials2.conditions[FULL], 255);
            EXPECT_EQ(stored.specials2.conditions[THIRST], 255);
            EXPECT_EQ(stored.specials2.conditions[DRUNK], 255);
        } else {
            EXPECT_EQ(stored.race, RACE_HUMAN);
            EXPECT_EQ(stored.specials2.conditions[FULL], 48);
            EXPECT_EQ(stored.specials2.conditions[THIRST], 48);
            EXPECT_EQ(stored.specials2.conditions[DRUNK], 0);
        }
    }
}

TEST_F(RotstoolFixtureMaker, AcceptsTheExactDerivedLimitsAndRejectsOneExtraPointInEachPool)
{
    auto spec = make_practised_spec(30);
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

    char_file_u stored { };
    std::vector<int> knowledge;
    std::string error_message;
    ASSERT_TRUE(make_with_scripted_draws(spec, LEVEL_30_DRAWS, stored, knowledge, error_message))
        << error_message;
    EXPECT_EQ(stored.points.gold, 0);
    EXPECT_EQ(stored.specials2.conditions[FULL], 0);
    EXPECT_EQ(stored.specials2.conditions[THIRST], -1);
    EXPECT_EQ(stored.profs.specialization, game_types::PS_Defender);
    EXPECT_EQ(stored.tmpabilities.hit, 279);
    EXPECT_EQ(stored.tmpabilities.mana, 375);
    EXPECT_EQ(stored.tmpabilities.move, 173);
    EXPECT_EQ(knowledge, EXPECTED_KNOWLEDGE);

    const int table_top = top_of_p_table;
    const long highest_id = top_idnum;
    spec.hit = 279 + 1;
    EXPECT_FALSE(make_with_scripted_draws(spec, LEVEL_30_DRAWS, stored, knowledge, error_message));
    EXPECT_EQ(error_message, "Testmage's hit 280 is above its maximum of 279.");

    spec.hit = 279;
    spec.mana = 375 + 1;
    EXPECT_FALSE(make_with_scripted_draws(spec, LEVEL_30_DRAWS, stored, knowledge, error_message));
    EXPECT_EQ(error_message, "Testmage's mana 376 is above its maximum of 375.");

    spec.mana = 375;
    spec.move = 173 + 1;
    EXPECT_FALSE(make_with_scripted_draws(spec, LEVEL_30_DRAWS, stored, knowledge, error_message));
    EXPECT_EQ(error_message, "Testmage's move 174 is above its maximum of 173.");
    EXPECT_EQ(top_of_p_table, table_top);
    EXPECT_EQ(top_idnum, highest_id);
}

TEST_F(RotstoolFixtureMaker, MissingPointsRefuseTheSecondCharacterWithoutDrawingOrWriting)
{
    const auto first = make_practised_spec(2);
    auto second = make_spec(2);
    second.name = "second";
    second.profession_points.reset();
    const auto before = rots_tests::files_under(lib);
    const int table_top = top_of_p_table;
    const long highest_id = top_idnum;

    char_file_u stored { };
    std::string error_message;
    std::vector<int> knowledge;
    ASSERT_TRUE(make_with_scripted_draws(first, 130, stored, knowledge, error_message))
        << error_message;
    EXPECT_FALSE(make_with_scripted_draws(second, 0, stored, knowledge, error_message));
    EXPECT_EQ(error_message, "The character has no profession points.");
    EXPECT_EQ(top_of_p_table, table_top);
    EXPECT_EQ(top_idnum, highest_id);
    const auto after = rots_tests::files_under(lib);
    EXPECT_EQ(rots_tests::changed_paths(before, after), std::set<std::string> { }) << "A rejected fixture changed the account tree";
}

TEST_F(RotstoolFixtureMaker, MakesACustomMageAtTheRequestedLevel)
{
    const FixtureSpec::Character spec = make_spec(30);
    ASSERT_TRUE(spec.profession_points.has_value());
    char_file_u stored {};
    std::vector<int> knowledge;
    std::string error_message;
    ASSERT_TRUE(make_fixture_character(spec, account_name, fixture_idnum, now, stored, knowledge, error_message))
        << error_message;

    EXPECT_EQ(stored.level, 30);
    EXPECT_EQ(stored.specials2.idnum, fixture_idnum);
    EXPECT_EQ(stored.specials2.load_room, fixture_load_room);
    EXPECT_EQ(stored.last_logon, now);
    EXPECT_STREQ(stored.name, "Testmage");
    EXPECT_EQ(stored.profs.prof_coof[PROF_MAGE], 70);
    EXPECT_EQ(stored.profs.prof_coof[PROF_CLERIC], 20);
    EXPECT_EQ(stored.profs.prof_coof[PROF_RANGER], 0);
    EXPECT_EQ(stored.profs.prof_coof[PROF_WARRIOR], 60);
}

TEST_F(RotstoolFixtureMaker, ANewCharacterStartsInTheStandardMsdpMode)
{
    const FixtureSpec::Character spec = make_spec(1);
    char_file_u stored {};
    std::vector<int> knowledge;
    std::string error_message;
    ASSERT_TRUE(make_fixture_character(
        spec, account_name, fixture_idnum, now, stored, knowledge, error_message))
        << error_message;

    // init_char (db.cpp) gives every new character the default preferences.
    const long standard_mode_bits = PRF_MSDP | PRF_MSDP_STANDARD;
    EXPECT_EQ(stored.specials2.pref & standard_mode_bits, standard_mode_bits);
}

TEST_F(RotstoolFixtureMaker, StoresPracticesAndReportsKnowledge)
{
    FixtureSpec::Character spec = make_spec(30);
    spec.skill_practices.emplace_back(SPELL_MAGIC_MISSILE, 5);
    char_file_u stored {};
    std::vector<int> knowledge;
    std::string error_message;
    ASSERT_TRUE(make_fixture_character(spec, account_name, fixture_idnum, now, stored, knowledge, error_message))
        << error_message;

    EXPECT_EQ(stored.skills[SPELL_MAGIC_MISSILE], 5);
    ASSERT_EQ(knowledge.size(), 1u);
    EXPECT_GT(knowledge[0], 0);
}

TEST_F(RotstoolFixtureMaker, DoesNotPromoteTheFirstCharacterToImplementor)
{
    // 0 is the value at which do_start promotes a new character to implementor.
    const ScopedPlayerTableTop only_one_player(0);
    const FixtureSpec::Character spec = make_spec(1);
    char_file_u stored {};
    std::vector<int> knowledge;
    std::string error_message;
    ASSERT_TRUE(make_fixture_character(spec, account_name, fixture_idnum, now, stored, knowledge, error_message))
        << error_message;

    EXPECT_EQ(stored.level, 1);
    EXPECT_EQ(top_of_p_table, 0);
}

TEST_F(RotstoolFixtureMaker, ReachesAnImmortalLevel)
{
    const FixtureSpec::Character spec = make_spec(95);
    char_file_u stored {};
    std::vector<int> knowledge;
    std::string error_message;
    ASSERT_TRUE(make_fixture_character(spec, account_name, fixture_idnum, now, stored, knowledge, error_message))
        << error_message;

    EXPECT_EQ(stored.level, 95);
}

TEST_F(RotstoolFixtureMaker, StoresSetValuesBelowTheMaximumAsCurrentValues)
{
    FixtureSpec::Character spec = make_spec(30);
    spec.hit = 50;
    spec.mana = 20;
    spec.move = 30;
    char_file_u stored {};
    std::vector<int> knowledge;
    std::string error_message;
    ASSERT_TRUE(make_fixture_character(spec, account_name, fixture_idnum, now, stored, knowledge, error_message))
        << error_message;

    EXPECT_EQ(stored.tmpabilities.hit, 50);
    EXPECT_EQ(stored.tmpabilities.mana, 20);
    EXPECT_EQ(stored.tmpabilities.move, 30);
}

TEST_F(RotstoolFixtureMaker, RefusesASetValueAboveTheMaximum)
{
    FixtureSpec::Character spec = make_spec(30);
    spec.hit = 5000;
    char_file_u stored {};
    std::vector<int> knowledge;
    std::string error_message;
    EXPECT_FALSE(make_fixture_character(spec, account_name, fixture_idnum, now, stored, knowledge, error_message));

    const std::string expected_start = "Testmage's hit 5000 is above its maximum of ";
    ASSERT_EQ(error_message.compare(0, expected_start.size(), expected_start), 0) << error_message;
    const int maximum = std::atoi(error_message.c_str() + expected_start.size());
    EXPECT_GT(maximum, 0) << error_message;
    EXPECT_LT(maximum, 5000) << error_message;
}

TEST_F(RotstoolFixtureMaker, WritesNothingWhileMakingACharacter)
{
    const auto files_before = rots_tests::files_under(lib);
    const FixtureSpec::Character spec = make_spec(30);
    // A fixed seed makes the level-ups' stat gains, whose records the orphan guard drops, repeatable.
    std::srand(4242);
    char_file_u stored {};
    std::vector<int> knowledge;
    std::string error_message;
    ASSERT_TRUE(make_fixture_character(spec, account_name, fixture_idnum, now, stored, knowledge, error_message))
        << error_message;

    const auto files_after = rots_tests::files_under(lib);
    EXPECT_EQ(rots_tests::changed_paths(files_before, files_after), std::set<std::string> { }) << "Character creation changed the account tree";
    bool lists_the_account_file = false;
    for (const auto& file : files_after) {
        if (std::filesystem::path(file.first).filename() == "account.json") {
            lists_the_account_file = true;
        }
    }
    EXPECT_TRUE(lists_the_account_file);
}

TEST_F(RotstoolFixtureMaker, SameSeedMakesTheSameCharacter)
{
    const FixtureSpec::Character spec = make_spec(30);
    char_file_u first {};
    char_file_u second {};
    std::vector<int> knowledge;
    std::string error_message;
    std::srand(1234);
    ASSERT_TRUE(make_fixture_character(spec, account_name, fixture_idnum, now, first, knowledge, error_message))
        << error_message;
    std::srand(1234);
    ASSERT_TRUE(make_fixture_character(spec, account_name, fixture_idnum, now, second, knowledge, error_message))
        << error_message;

    expect_same_abilities(first.constabilities, second.constabilities);
    expect_same_abilities(first.tmpabilities, second.tmpabilities);
    for (int profession = PROF_MAGE; profession <= PROF_WARRIOR; ++profession) {
        EXPECT_EQ(first.profs.prof_level[profession], second.profs.prof_level[profession]) << profession;
    }
}

TEST_F(RotstoolFixtureMaker, RestoresThePlayerTableAndIdnumGlobals)
{
    const int saved_top_of_p_table = top_of_p_table;
    const long saved_top_idnum = top_idnum;
    const FixtureSpec::Character spec = make_spec(30);
    char_file_u stored {};
    std::vector<int> knowledge;
    std::string error_message;
    ASSERT_TRUE(make_fixture_character(spec, account_name, fixture_idnum, now, stored, knowledge, error_message))
        << error_message;

    EXPECT_EQ(top_of_p_table, saved_top_of_p_table);
    EXPECT_EQ(top_idnum, saved_top_idnum);
}

TEST_F(RotstoolFixtureMaker, RefusesALevelItCannotReach)
{
    const FixtureSpec::Character spec = make_spec(0);
    char_file_u stored {};
    std::vector<int> knowledge;
    std::string error_message;
    EXPECT_FALSE(make_fixture_character(spec, account_name, fixture_idnum, now, stored, knowledge, error_message));
    EXPECT_FALSE(error_message.empty());
}

TEST_F(RotstoolFixtureMaker, StoresEachStoredValueInTheFieldWizsetWrites)
{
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
    char_file_u stored {};
    std::vector<int> knowledge;
    std::string error_message;
    ASSERT_TRUE(make_fixture_character(spec, account_name, fixture_idnum, now, stored, knowledge, error_message))
        << error_message;

    EXPECT_EQ(stored.points.gold, 500);
    EXPECT_EQ(stored.points.spirit, 120);
    EXPECT_EQ(stored.specials2.alignment, -400);
    EXPECT_EQ(stored.profs.specialization, PLRSPEC_FIRE);
    EXPECT_EQ(stored.specials2.conditions[DRUNK], 3);
    EXPECT_EQ(stored.specials2.conditions[FULL], 10);
    EXPECT_EQ(stored.specials2.conditions[THIRST], -1);
    EXPECT_EQ(stored.constabilities.str, 21);
    EXPECT_EQ(stored.constabilities.intel, 22);
    EXPECT_EQ(stored.constabilities.wil, 23);
    EXPECT_EQ(stored.constabilities.dex, 24);
    EXPECT_EQ(stored.constabilities.con, 25);
    EXPECT_EQ(stored.constabilities.lea, 26);
    EXPECT_EQ(stored.constabilities.mana, 300);
}

TEST_F(RotstoolFixtureMaker, LoginReadsStoredAbilitiesAsBaseMaximumAndCurrentValues)
{
    FixtureSpec::Character spec = make_spec(30);
    spec.stored.intelligence = 22;
    spec.stored.learning = 26;
    char_file_u stored {};
    std::vector<int> knowledge;
    std::string error_message;
    ASSERT_TRUE(make_fixture_character(spec, account_name, fixture_idnum, now, stored, knowledge, error_message))
        << error_message;

    const owned_character character = load_stored_character(stored);
    EXPECT_EQ(character->constabilities.intel, 22);
    EXPECT_EQ(character->abilities.intel, 22);
    EXPECT_EQ(character->tmpabilities.intel, 22);
    EXPECT_EQ(character->constabilities.lea, 26);
    EXPECT_EQ(character->tmpabilities.lea, 26);
}

TEST_F(RotstoolFixtureMaker, LoginReadsStoredMaximumStaminaAndSpecialization)
{
    FixtureSpec::Character spec = make_spec(30);
    spec.stored.max_stamina = 300;
    spec.stored.specialization = PLRSPEC_FIRE;
    char_file_u stored { };
    std::vector<int> knowledge;
    std::string error_message;
    ASSERT_TRUE(make_fixture_character(spec, account_name, fixture_idnum, now, stored, knowledge, error_message))
        << error_message;

    const owned_character character = load_stored_character(stored);
    EXPECT_EQ(character->constabilities.mana, 300);
    EXPECT_GE(GET_MAX_MANA(character.get()), 300);
    EXPECT_EQ(GET_SPEC(character.get()), PLRSPEC_FIRE);
}

TEST_F(RotstoolFixtureMaker, AcceptsASetManaUpToTheStoredMaximumStamina)
{
    FixtureSpec::Character spec = make_spec(30);
    spec.stored.max_stamina = 1000;
    spec.mana = 900;
    char_file_u stored {};
    std::vector<int> knowledge;
    std::string error_message;
    ASSERT_TRUE(make_fixture_character(spec, account_name, fixture_idnum, now, stored, knowledge, error_message))
        << error_message;

    EXPECT_EQ(stored.tmpabilities.mana, 900);
}

TEST_F(RotstoolFixtureMaker, LoginKeepsSetCurrentValuesBecauseTheLastLogonIsNow)
{
    FixtureSpec::Character spec = make_spec(30);
    spec.hit = 50;
    spec.move = 30;
    char_file_u stored {};
    std::vector<int> knowledge;
    std::string error_message;
    ASSERT_TRUE(make_fixture_character(spec, account_name, fixture_idnum, now, stored, knowledge, error_message))
        << error_message;

    const owned_character character = load_stored_character(stored);
    EXPECT_EQ(GET_HIT(character.get()), 50);
    EXPECT_EQ(GET_MOVE(character.get()), 30);
}
