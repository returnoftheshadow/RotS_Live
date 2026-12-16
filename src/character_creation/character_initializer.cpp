#include "rots/character_creation/character_initializer.h"

#include "rots/character_creation/ability_rolls.h"
#include "rots/class_catalog/playable_races.h"
#include "rots/class_catalog/profession_coefficient.h"
#include "rots/class_catalog/race_traits.h"
#include "rots/text_formatting/ascii.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>

namespace rots::character_creation {

namespace {

    using persistence_dto::CharacterRecord;

    // Every race starts at 85 to 115 percent of its usual weight and height.
    constexpr int SMALLEST_SIZE_PERCENT = 85;
    constexpr int SIZE_PERCENT_SPREAD = 30;

    constexpr int HOMETOWN_COUNT = 4;

    constexpr int START_LEVEL = 1;
    constexpr int START_EXPERIENCE = 3000;
    constexpr int START_SPIRIT = 9;
    constexpr int MIN_START_GOLD = 200;
    constexpr int MAX_START_GOLD = 300;
    constexpr int START_CONDITION = 48; // How far from hungry and thirsty.
    constexpr int START_WIMP_LEVEL = 10;

    // START_EXPERIENCE in hundredths of a level. Each one from a full level 1 up draws for one
    // more base hit point.
    constexpr int START_MINI_LEVEL = 141;
    constexpr int LEVEL_ONE_MINI_LEVEL = 100;
    constexpr double HIT_POINT_CHANCE_THRESHOLD = 0.98;

    // Base pools; the maximums follow from these, the abilities and the professions.
    constexpr int BASE_HIT = 10;
    constexpr int BASE_MANA = 40;
    constexpr int BASE_MOVE = 80;

    // Practice sessions: some for everyone, some per level, and one per level for every five
    // points of learning.
    constexpr int FREE_PRACTICES = 10;
    constexpr int PRACTICES_PER_LEVEL = 3;
    constexpr int LEARNING_PER_PRACTICE = 5;

    // Every color slot's name. A saved character lists them all, normal colors included.
    constexpr std::array<const char*, 16> COLOR_SLOTS = { "narrate", "chat", "yell", "tell", "say",
        "roomname", "hit", "damage", "character", "object", "enemy", "description", "group",
        "magic", "weather", "mob" };
    constexpr int NORMAL_COLOR = 0;

    // What a race gives a new character beyond its traits in race_traits.h.
    struct RaceStart {
        int race; // The race number.
        const char* title; // The title shown after the name.
        int extra_move; // Movement points above other races.
    };

    // One entry for each race class_catalog::playable_races() lists.
    constexpr RaceStart RACE_STARTS[] = {
        { class_catalog::RACE_HUMAN, "the Human", 0 },
        { class_catalog::RACE_DWARF, "the Dwarf", 0 },
        { class_catalog::RACE_WOOD_ELF, "the Elf", 15 },
        { class_catalog::RACE_HOBBIT, "the Hobbit", 0 },
        { class_catalog::RACE_BEORNING, "the Beorning", 50 },
        { class_catalog::RACE_URUK_HAI, "the Uruk-hai", 0 },
        { class_catalog::RACE_ORC, "the Orc", 0 },
        { class_catalog::RACE_URUK_LHUTH, "the Uruk-lhuth", 0 },
        { class_catalog::RACE_OLOG_HAI, "the Olog-hai", 0 },
        { class_catalog::RACE_HARADRIM, "the Haradrim", 0 },
    };
    using PlayableRaces = std::decay_t<decltype(class_catalog::playable_races())>;
    static_assert(std::size(RACE_STARTS) == std::tuple_size_v<PlayableRaces>);

    // Returns what race gives, or null for a race no player can create.
    const RaceStart* find_race_start(int race)
    {
        const auto found = std::find_if(std::begin(RACE_STARTS), std::end(RACE_STARTS),
            [race](const RaceStart& start) -> bool { return start.race == race; });
        if (found == std::end(RACE_STARTS)) {
            return nullptr;
        }
        return &*found;
    }

    bool is_valid_name(std::string_view name)
    {
        const bool fits = name.size() >= MIN_CHARACTER_NAME_LENGTH
            && name.size() <= MAX_CHARACTER_NAME_LENGTH;
        return fits && std::all_of(name.begin(), name.end(), ascii::is_alpha);
    }

    // Returns the first reason to refuse draft, or nothing when it can become a character.
    std::optional<CreationError> check_draft(const CharacterCreationDraft& draft)
    {
        if (!is_valid_name(draft.name)) {
            return CreationError::INVALID_NAME;
        }

        if (find_race_start(draft.race) == nullptr) {
            return CreationError::RACE_NOT_PLAYABLE;
        }

        if (draft.sex != class_catalog::SEX_MALE && draft.sex != class_catalog::SEX_FEMALE) {
            return CreationError::INVALID_SEX;
        }
        return std::nullopt;
    }

    // Returns a drawn weight or height for a race whose usual one is usual_size.
    int roll_size(dice::RandomSource& random, int usual_size)
    {
        const int percent = SMALLEST_SIZE_PERCENT + random.next_int(0, SIZE_PERCENT_SPREAD);
        return usual_size * percent / 100;
    }

    // Returns the base hit points: one more than BASE_HIT on a drawn 0.
    int roll_base_hit(dice::RandomSource& random)
    {
        if (random.next_int(0, 1) == 0) {
            return BASE_HIT + 1;
        }
        return BASE_HIT;
    }

    // Returns the base hit points won on the way to START_MINI_LEVEL.
    int roll_lucky_hit_points(dice::RandomSource& random)
    {
        int lucky_hit_points = 0;
        for (int mini_level = LEVEL_ONE_MINI_LEVEL; mini_level <= START_MINI_LEVEL; ++mini_level) {
            if (random.unit() >= HIT_POINT_CHANCE_THRESHOLD) {
                ++lucky_hit_points;
            }
        }
        return lucky_hit_points;
    }

    // Everything chance decides about a new character.
    struct StartRolls {
        int hometown; // The home town number.
        int weight; // Hundredths of a pound.
        int height; // Centimetres.
        BaseAbilities scores; // The six abilities.
        int base_hit; // Hit points before constitution and the professions.
        int gold; // Copper coins.
    };

    // Draws what chance decides about draft. The order of the draws decides which character a seed
    // gives.
    StartRolls roll_start(dice::RandomSource& random, const CharacterCreationDraft& draft)
    {
        const int usual_weight = class_catalog::base_weight(draft.race, draft.sex);
        const int usual_height = class_catalog::base_height(draft.race, draft.sex);
        StartRolls rolls { };
        rolls.hometown = random.next_int(1, HOMETOWN_COUNT);
        rolls.weight = roll_size(random, usual_weight);
        rolls.height = roll_size(random, usual_height);
        rolls.scores = roll_base_abilities(
            random, draft.points.split(), draft.race, CREATION_ABILITY_SUMS);
        rolls.base_hit = roll_base_hit(random);
        rolls.gold = random.next_int(MIN_START_GOLD, MAX_START_GOLD);
        rolls.base_hit += roll_lucky_hit_points(random);
        return rolls;
    }

    // Returns the level a new character has in one profession. No split a player can create
    // reaches level 2.
    int start_profession_level(const CharacterCreationDraft& draft, int profession)
    {
        const int coefficient = class_catalog::profession_coefficient(
            draft.points.points(profession), profession, draft.race);
        return coefficient * START_MINI_LEVEL / 100000;
    }

    CharacterRecord::Profession start_profession(
        const CharacterCreationDraft& draft, int profession)
    {
        const int points = draft.points.points(profession);
        return { start_profession_level(draft, profession), points, points, 0 };
    }

    // Returns the highest hit points the abilities, the professions and base_hit allow.
    int max_hit_points(const CharacterCreationDraft& draft, int constitution, int base_hit)
    {
        const int coefficient
            = class_catalog::hit_point_coefficient(draft.points.split(), draft.race);
        const int from_professions
            = coefficient * (constitution + 20) / 14 * START_MINI_LEVEL / 100000;
        return 10 + START_LEVEL + base_hit * constitution / 20 + from_professions;
    }

    CharacterRecord::Abilities to_record(const BaseAbilities& scores, int hit, int mana, int move)
    {
        return { scores.strength, scores.learning, scores.intelligence, scores.will,
            scores.dexterity, scores.constitution, hit, mana, move };
    }

    // Returns every color slot set to the normal color.
    persistence_dto::ColorSettings normal_colors()
    {
        persistence_dto::ColorSettings colors;
        for (const char* const slot : COLOR_SLOTS) {
            colors[slot].foreground.mode = "ansi16";
            colors[slot].foreground.value = NORMAL_COLOR;
        }
        return colors;
    }

    // Fills in the abilities, pools and scores that follow from the rolls, the race and the
    // professions.
    void fill_scores(const CharacterCreationDraft& draft, const RaceStart& race_start,
        const StartRolls& rolls, CharacterRecord& out_character)
    {
        const BaseAbilities& scores = rolls.scores;
        const int mage_level = start_profession_level(draft, class_catalog::PROFESSION_MAGE);
        const int mystic_level = start_profession_level(draft, class_catalog::PROFESSION_MYSTIC);
        const int ranger_level = start_profession_level(draft, class_catalog::PROFESSION_RANGER);

        const int hit = max_hit_points(draft, scores.constitution, rolls.base_hit);
        const int mana = BASE_MANA + scores.intelligence + scores.will / 2 + mage_level * 2;
        const int move
            = BASE_MOVE + scores.constitution + 20 + ranger_level + race_start.extra_move;
        out_character.rolled_abilities = to_record(scores, rolls.base_hit, BASE_MANA, BASE_MOVE);
        out_character.temporary_abilities = to_record(scores, hit, mana, move);

        out_character.points.energy_regen = 60 + 5 * scores.dexterity;
        out_character.points.willpower = mystic_level + scores.will;
        out_character.perception = class_catalog::base_perception(draft.race) + mystic_level * 2;
        out_character.raw_perception = out_character.perception;
        out_character.spells_to_learn = FREE_PRACTICES + START_LEVEL * PRACTICES_PER_LEVEL
            + START_LEVEL * scores.learning / LEARNING_PER_PRACTICE;
    }

    // Returns the character draft becomes with these rolls, without its ID, room and times.
    CharacterRecord make_character(
        const CharacterCreationDraft& draft, const RaceStart& race_start, const StartRolls& rolls)
    {
        CharacterRecord character;
        character.name = draft.name;
        character.name.front() = ascii::to_upper(character.name.front());
        character.title = race_start.title;
        character.race = draft.race;
        character.sex = draft.sex;
        character.bodytype = class_catalog::player_body_type(draft.race);
        character.language = class_catalog::spoken_language(draft.race);
        character.hometown = rolls.hometown;
        character.weight = rolls.weight;
        character.height = rolls.height;

        character.level = START_LEVEL;
        character.mini_level = START_MINI_LEVEL;
        character.max_mini_level = START_MINI_LEVEL;
        character.points.experience = START_EXPERIENCE;
        character.points.spirit = START_SPIRIT;
        character.points.gold = rolls.gold;
        character.professions = { start_profession(draft, class_catalog::PROFESSION_MAGE),
            start_profession(draft, class_catalog::PROFESSION_MYSTIC),
            start_profession(draft, class_catalog::PROFESSION_RANGER),
            start_profession(draft, class_catalog::PROFESSION_WARRIOR) };
        fill_scores(draft, race_start, rolls, character);

        character.full = START_CONDITION;
        character.thirst = START_CONDITION;
        character.wimp_level = START_WIMP_LEVEL;
        character.preference_flags = { "narrate", "prompt", "echo", "sing", "wiz", "chat", "spam",
            "msdp", "msdp_standard", "spinner" };
        character.colors = normal_colors();
        return character;
    }

    // Returns a history holding only the character's birth.
    persistence_dto::ExploitHistory make_birth_history(std::string_view birth_time_text)
    {
        persistence_dto::ExploitEntry birth;
        birth.type = BIRTH_EXPLOIT;
        birth.time_text = birth_time_text;
        persistence_dto::ExploitHistory history;
        history.entries.push_back(std::move(birth));
        return history;
    }

} // namespace

CharacterInitializer::CharacterInitializer(dice::RandomSource& random)
    : random_source(random)
{
}

outcome::Outcome<persistence_dto::InitialCharacterBundle, CreationError>
CharacterInitializer::materialize(const CharacterCreationDraft& draft,
    domain_ids::PersistentId persistent_id,
    domain_ids::RoomVnum start_room, std::int64_t now, std::string_view birth_time_text)
{
    using Result = outcome::Outcome<persistence_dto::InitialCharacterBundle, CreationError>;
    if (const std::optional<CreationError> refusal = check_draft(draft)) {
        return Result::failure(*refusal);
    }

    const RaceStart& race_start = *find_race_start(draft.race);
    const StartRolls rolls = roll_start(random_source, draft);
    persistence_dto::InitialCharacterBundle bundle;
    bundle.character = make_character(draft, race_start, rolls);
    bundle.character.persistent_id = persistent_id;
    bundle.character.load_room = start_room;
    bundle.character.birth = now;
    bundle.character.last_logon = now;
    bundle.inventory.rent_code = CRASH_RENT_CODE;
    bundle.exploits = make_birth_history(birth_time_text);
    return Result::success(std::move(bundle));
}

} // namespace rots::character_creation
