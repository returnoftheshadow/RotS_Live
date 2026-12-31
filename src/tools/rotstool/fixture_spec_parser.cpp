#include "fixture_spec_parser.h"

#include "rots/account_domain/identity_rules.h"
#include "rots/character_creation/character_initializer.h"
#include "rots/class_catalog/playable_races.h"
#include "rots/class_catalog/profession_points.h"
#include "rots/class_catalog/race_traits.h"
#include "rots/class_catalog/skill_catalog.h"
#include "rots/class_catalog/standard_classes.h"
#include "rots/json/json_utils.h"
#include "rots/text_formatting/ascii.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <ios>
#include <limits>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>

namespace {

// Most practice sessions one skill can store, because a character file keeps them in a byte.
constexpr int MAX_PRACTICES = std::numeric_limits<unsigned char>::max();

// Most a set value can be, because legacy abilities are stored as 16-bit signed integers.
constexpr int MAX_SET_VALUE = std::numeric_limits<std::int16_t>::max();

// Most bytes read_fixture_spec_file() reads: one past the limit, so a larger file is detected
// without reading it in full.
constexpr std::uintmax_t FIXTURE_SPEC_READ_LIMIT = FIXTURE_SPEC_BYTE_LIMIT + 1;

static_assert(FIXTURE_SPEC_READ_LIMIT <=
                  static_cast<std::uintmax_t>(std::numeric_limits<std::streamsize>::max()),
              "the read limit must fit the stream's read count");
static_assert(FIXTURE_SPEC_READ_LIMIT <= std::numeric_limits<std::size_t>::max(),
              "the read limit must fit a string's size");

using rots::json::JsonReader;
using rots::json::JsonResult;
using rots::json::JsonStatus;

// Records key as seen in the current object; refuses a key the object already had.
bool note_new_key(std::string_view key, std::set<std::string>& seen_keys,
    std::string& out_error_message)
{
    const std::string key_text(key);
    if (!seen_keys.insert(key_text).second) {
        out_error_message = "Repeated key '" + key_text + "'.";
        return false;
    }
    return true;
}

// Prefixes an error found inside the value of key with the key's name.
void prefix_with_key(std::string_view key, std::string &error_message) {
    error_message.insert(0, "'" + std::string(key) + "': ");
}

bool read_string_value(JsonReader &reader, std::string_view key, std::string &out_value,
                       std::string &out_error_message) {
    const JsonResult<std::string> parsed = reader.parse_string();
    if (!parsed) {
        out_error_message = parsed.error()->message;
        prefix_with_key(key, out_error_message);
        return false;
    }
    out_value = *parsed.value();
    return true;
}

// Reads an integer and refuses one outside minimum to maximum.
bool read_bounded_integer(JsonReader &reader, std::string_view key, int minimum, int maximum,
                          int &out_value, std::string &out_error_message) {
    const JsonResult<int> parsed = reader.parse_integer();
    if (!parsed) {
        out_error_message = parsed.error()->message;
        prefix_with_key(key, out_error_message);
        return false;
    }
    const int value = *parsed.value();
    if (value < minimum || value > maximum) {
        out_error_message = std::to_string(value) + " is outside " + std::to_string(minimum) +
                            " to " + std::to_string(maximum) + ".";
        prefix_with_key(key, out_error_message);
        return false;
    }
    out_value = value;
    return true;
}

bool resolve_race(std::string_view race_name, int &out_race, std::string &out_error_message) {
    const rots::class_catalog::PlayableRace *const playable_race =
        rots::class_catalog::find_playable_race_named(race_name);
    if (playable_race != nullptr) {
        out_race = playable_race->race;
        return true;
    }
    out_error_message =
        "'race': '" + std::string(race_name) + "' is not a race the creation menu offers.";
    return false;
}

bool resolve_sex(std::string_view sex_name, int &out_sex, std::string &out_error_message) {
    const std::string wanted = ascii::to_lower_copy(sex_name);
    if (wanted == "male") {
        out_sex = rots::class_catalog::SEX_MALE;
        return true;
    }
    if (wanted == "female") {
        out_sex = rots::class_catalog::SEX_FEMALE;
        return true;
    }
    out_error_message = "'sex': '" + std::string(sex_name) + "' is not 'male' or 'female'.";
    return false;
}

bool resolve_class(std::string_view class_name,
                   std::optional<rots::class_catalog::ProfessionPoints> &out_profession_points,
                   std::string &out_error_message) {
    const rots::class_catalog::StandardClass *const standard_class =
        rots::class_catalog::find_standard_class_named(class_name);
    if (standard_class == nullptr) {
        out_error_message =
            "'class': '" + std::string(class_name) + "' is not a class the creation menu offers.";
        return false;
    }
    out_profession_points = standard_class->points;
    return true;
}

// Returns true when name is MIN_CHARACTER_NAME_LENGTH to MAX_CHARACTER_NAME_LENGTH ASCII letters,
// checked as written so spaces are not trimmed away.
bool is_letters_only_name(std::string_view name) {
    if (name.size() < rots::character_creation::MIN_CHARACTER_NAME_LENGTH ||
        name.size() > rots::character_creation::MAX_CHARACTER_NAME_LENGTH) {
        return false;
    }
    return std::all_of(name.begin(), name.end(), ascii::is_alpha);
}

bool parse_account_object(JsonReader &reader, FixtureSpec &out_spec,
                          std::string &out_error_message) {
    std::set<std::string> seen_keys;
    const JsonReader::ObjectPropertyParser parse_property =
        [&seen_keys, &out_spec, &out_error_message](
            std::string_view key, JsonReader& property_reader) -> JsonStatus {
        if (!note_new_key(key, seen_keys, out_error_message)) {
            return rots::json::callback_failure(out_error_message);
        }

        if (key == "email") {
            const bool ok = read_string_value(property_reader, key, out_spec.email, out_error_message);
            if (!ok) {
                return rots::json::callback_failure(out_error_message);
            }
            return rots::json::json_ok();
        }

        if (key == "password") {
            const bool ok = read_string_value(property_reader, key, out_spec.password, out_error_message);
            if (!ok) {
                return rots::json::callback_failure(out_error_message);
            }
            return rots::json::json_ok();
        }
        out_error_message = "Unknown key '" + std::string(key) + "'.";
        return rots::json::callback_failure(out_error_message);
    };
    const JsonStatus status = reader.parse_object(parse_property);
    if (!status) {
        out_error_message = status.error()->message;
        return false;
    }

    for (const char *required_key : {"email", "password"}) {
        if (seen_keys.count(required_key) == 0) {
            out_error_message = "Missing key '" + std::string(required_key) + "'.";
            return false;
        }
    }

    if (const std::optional<rots::account_domain::IdentityError> refusal = rots::account_domain::check_email(out_spec.email)) {
        out_error_message = "'email': " + std::string(rots::account_domain::describe(*refusal));
        return false;
    }
    if (const std::optional<rots::account_domain::IdentityError> refusal = rots::account_domain::check_password(out_spec.password)) {
        out_error_message = "'password': " + std::string(rots::account_domain::describe(*refusal));
        return false;
    }
    return true;
}

bool parse_points_object(
    JsonReader &reader, std::optional<rots::class_catalog::ProfessionPoints> &out_profession_points,
    std::string &out_error_message) {
    constexpr std::array<std::pair<std::string_view, int>, 4> profession_keys = {{
        {"mage", rots::class_catalog::PROFESSION_MAGE},
        {"mystic", rots::class_catalog::PROFESSION_MYSTIC},
        {"ranger", rots::class_catalog::PROFESSION_RANGER},
        {"warrior", rots::class_catalog::PROFESSION_WARRIOR},
    }};

    std::set<std::string> seen_keys;
    rots::class_catalog::ProfessionPoints::Split split{};
    const JsonReader::ObjectPropertyParser parse_property =
        [&seen_keys, &split, &profession_keys, &out_error_message](
            std::string_view key, JsonReader& property_reader) -> JsonStatus {
        if (!note_new_key(key, seen_keys, out_error_message)) {
            return rots::json::callback_failure(out_error_message);
        }

        for (const std::pair<std::string_view, int> &profession_key : profession_keys) {
            if (key == profession_key.first) {
                const JsonResult<int> parsed = property_reader.parse_integer();
                if (!parsed) {
                    out_error_message = parsed.error()->message;
                    prefix_with_key(key, out_error_message);
                    return rots::json::callback_failure(out_error_message);
                }
                split[static_cast<std::size_t>(profession_key.second)] = *parsed.value();
                return rots::json::json_ok();
            }
        }
        out_error_message = "Unknown key '" + std::string(key) + "'.";
        return rots::json::callback_failure(out_error_message);
    };
    const JsonStatus status = reader.parse_object(parse_property);
    if (!status) {
        out_error_message = status.error()->message;
        return false;
    }

    const std::optional<rots::class_catalog::ProfessionPoints> profession_points =
        rots::class_catalog::ProfessionPoints::create(split, out_error_message);
    if (!profession_points) {
        return false;
    }
    out_profession_points = profession_points;
    return true;
}

bool parse_skills_object(JsonReader &reader, std::vector<std::pair<int, int>> &out_skill_practices,
                         std::string &out_error_message) {
    std::set<std::string> seen_keys;
    const JsonReader::ObjectPropertyParser parse_property =
        [&seen_keys, &out_skill_practices, &out_error_message](
            std::string_view key, JsonReader& property_reader) -> JsonStatus {
        if (!note_new_key(key, seen_keys, out_error_message)) {
            return rots::json::callback_failure(out_error_message);
        }
        const std::optional<int> skill_index = rots::class_catalog::find_skill_index_for_file_key(key);
        if (!skill_index.has_value()) {
            out_error_message = "Unknown skill key '" + std::string(key) + "'.";
            return rots::json::callback_failure(out_error_message);
        }
        int practices = 0;
        if (!read_bounded_integer(property_reader, key, 1, MAX_PRACTICES, practices,
                out_error_message)) {
            return rots::json::callback_failure(out_error_message);
        }
        out_skill_practices.emplace_back(*skill_index, practices);
        return rots::json::json_ok();
    };
    const JsonStatus status = reader.parse_object(parse_property);
    if (!status) {
        out_error_message = status.error()->message;
        return false;
    }
    return true;
}

bool resolve_specialization(std::string_view specialization_name, int &out_specialization,
                            std::string &out_error_message) {
    const std::optional<int> found =
        rots::class_catalog::find_specialization_named(specialization_name);
    if (found.has_value()) {
        out_specialization = *found;
        return true;
    }
    out_error_message =
        "'specialization': '" + std::string(specialization_name) + "' is not a specialization.";
    return false;
}

// A numeric key of the set object, the field it fills and the values it accepts.
struct SetIntegerKey {
    std::string_view name;
    int minimum;
    int maximum;
    std::optional<int> FixtureSpec::Character::*current_field;
    std::optional<int> FixtureSpec::StoredValues::*stored_field;
};

constexpr std::array<SetIntegerKey, 16> SET_INTEGER_KEYS = {{
    {"hit", 1, MAX_SET_VALUE, &FixtureSpec::Character::hit, nullptr},
    {"mana", 1, MAX_SET_VALUE, &FixtureSpec::Character::mana, nullptr},
    {"move", 1, MAX_SET_VALUE, &FixtureSpec::Character::move, nullptr},
    {"gold", MIN_GOLD, MAX_GOLD, nullptr, &FixtureSpec::StoredValues::gold},
    {"spirit", std::numeric_limits<int>::min(), std::numeric_limits<int>::max(), nullptr,
     &FixtureSpec::StoredValues::spirit},
    {"alignment", -MAX_ALIGNMENT, MAX_ALIGNMENT, nullptr, &FixtureSpec::StoredValues::alignment},
    {"hunger", CONDITION_OFF, MAX_CONDITION, nullptr, &FixtureSpec::StoredValues::hunger},
    {"thirst", CONDITION_OFF, MAX_CONDITION, nullptr, &FixtureSpec::StoredValues::thirst},
    {"drunk", CONDITION_OFF, MAX_CONDITION, nullptr, &FixtureSpec::StoredValues::drunk},
    {"str", MIN_BASE_ABILITY, MAX_BASE_ABILITY, nullptr, &FixtureSpec::StoredValues::strength},
    {"int", MIN_BASE_ABILITY, MAX_BASE_ABILITY, nullptr, &FixtureSpec::StoredValues::intelligence},
    {"wil", MIN_BASE_ABILITY, MAX_BASE_ABILITY, nullptr, &FixtureSpec::StoredValues::will},
    {"dex", MIN_BASE_ABILITY, MAX_BASE_ABILITY, nullptr, &FixtureSpec::StoredValues::dexterity},
    {"con", MIN_BASE_ABILITY, MAX_BASE_ABILITY, nullptr, &FixtureSpec::StoredValues::constitution},
    {"lea", MIN_BASE_ABILITY, MAX_BASE_ABILITY, nullptr, &FixtureSpec::StoredValues::learning},
    {"maxstamina", MIN_BASE_STAMINA, MAX_BASE_STAMINA, nullptr,
     &FixtureSpec::StoredValues::max_stamina},
}};

bool parse_set_object(JsonReader &reader, FixtureSpec::Character &out_character,
                      std::string &out_error_message) {
    std::set<std::string> seen_keys;
    const JsonReader::ObjectPropertyParser parse_property =
        [&seen_keys, &out_character, &out_error_message](
            std::string_view key, JsonReader& property_reader) -> JsonStatus {
        if (!note_new_key(key, seen_keys, out_error_message)) {
            return rots::json::callback_failure(out_error_message);
        }

        if (key == "specialization") {
            std::string specialization_name;
            int specialization = 0;
            const bool read_ok = read_string_value(property_reader, key, specialization_name, out_error_message);
            if (!read_ok) {
                return rots::json::callback_failure(out_error_message);
            }

            const bool resolved = resolve_specialization(specialization_name, specialization, out_error_message);
            if (!resolved) {
                return rots::json::callback_failure(out_error_message);
            }
            out_character.stored.specialization = specialization;
            return rots::json::json_ok();
        }
        const auto set_key = std::find_if(
            SET_INTEGER_KEYS.begin(), SET_INTEGER_KEYS.end(),
            [key](const SetIntegerKey& candidate) -> bool { return candidate.name == key; });
        if (set_key == SET_INTEGER_KEYS.end()) {
            out_error_message = "Unknown key '" + std::string(key) + "'.";
            return rots::json::callback_failure(out_error_message);
        }
        int value = 0;
        if (!read_bounded_integer(property_reader, key, set_key->minimum, set_key->maximum, value,
                out_error_message)) {
            return rots::json::callback_failure(out_error_message);
        }

        if (set_key->current_field != nullptr) {
            out_character.*(set_key->current_field) = value;
        } else {
            out_character.stored.*(set_key->stored_field) = value;
        }
        return rots::json::json_ok();
    };
    const JsonStatus status = reader.parse_object(parse_property);
    if (!status) {
        out_error_message = status.error()->message;
        return false;
    }
    return true;
}

bool parse_character_object(JsonReader &reader, FixtureSpec::Character &out_character,
                            std::string &out_error_message) {
    std::set<std::string> seen_keys;
    const JsonReader::ObjectPropertyParser parse_property =
        [&seen_keys, &out_character, &out_error_message](
            std::string_view key, JsonReader& property_reader) -> JsonStatus {
        if (!note_new_key(key, seen_keys, out_error_message)) {
            return rots::json::callback_failure(out_error_message);
        }

        if (key == "name") {
            const bool ok = read_string_value(property_reader, key, out_character.name, out_error_message);
            if (!ok) {
                return rots::json::callback_failure(out_error_message);
            }
            return rots::json::json_ok();
        }

        if (key == "race") {
            std::string race_name;
            const bool read_ok = read_string_value(property_reader, key, race_name, out_error_message);
            if (!read_ok) {
                return rots::json::callback_failure(out_error_message);
            }

            const bool resolved = resolve_race(race_name, out_character.race, out_error_message);
            if (!resolved) {
                return rots::json::callback_failure(out_error_message);
            }
            return rots::json::json_ok();
        }

        if (key == "sex") {
            std::string sex_name;
            const bool read_ok = read_string_value(property_reader, key, sex_name, out_error_message);
            if (!read_ok) {
                return rots::json::callback_failure(out_error_message);
            }

            const bool resolved = resolve_sex(sex_name, out_character.sex, out_error_message);
            if (!resolved) {
                return rots::json::callback_failure(out_error_message);
            }
            return rots::json::json_ok();
        }

        if (key == "class") {
            std::string class_name;
            const bool read_ok = read_string_value(property_reader, key, class_name, out_error_message);
            if (!read_ok) {
                return rots::json::callback_failure(out_error_message);
            }

            const bool resolved = resolve_class(class_name, out_character.profession_points, out_error_message);
            if (!resolved) {
                return rots::json::callback_failure(out_error_message);
            }
            return rots::json::json_ok();
        }

        if (key == "points") {
            if (!parse_points_object(property_reader, out_character.profession_points,
                    out_error_message)) {
                prefix_with_key(key, out_error_message);
                return rots::json::callback_failure(out_error_message);
            }
            return rots::json::json_ok();
        }

        if (key == "level") {
            const bool ok = read_bounded_integer(property_reader, key, 1,
                rots::class_catalog::LEVEL_IMPL, out_character.level, out_error_message);
            if (!ok) {
                return rots::json::callback_failure(out_error_message);
            }
            return rots::json::json_ok();
        }

        if (key == "load_room") {
            int room_number = 0;
            if (!read_bounded_integer(property_reader, key, std::numeric_limits<int>::min(),
                    std::numeric_limits<int>::max(), room_number,
                    out_error_message)) {
                return rots::json::callback_failure(out_error_message);
            }
            out_character.load_room = rots::domain_ids::RoomVnum{room_number};
            return rots::json::json_ok();
        }

        if (key == "skills") {
            if (!parse_skills_object(property_reader, out_character.skill_practices,
                    out_error_message)) {
                prefix_with_key(key, out_error_message);
                return rots::json::callback_failure(out_error_message);
            }
            return rots::json::json_ok();
        }

        if (key == "set") {
            if (!parse_set_object(property_reader, out_character, out_error_message)) {
                prefix_with_key(key, out_error_message);
                return rots::json::callback_failure(out_error_message);
            }
            return rots::json::json_ok();
        }
        out_error_message = "Unknown key '" + std::string(key) + "'.";
        return rots::json::callback_failure(out_error_message);
    };
    const JsonStatus status = reader.parse_object(parse_property);
    if (!status) {
        out_error_message = status.error()->message;
        return false;
    }

    for (const char *required_key : {"name", "race", "sex", "level", "load_room"}) {
        if (seen_keys.count(required_key) == 0) {
            out_error_message = "Missing key '" + std::string(required_key) + "'.";
            return false;
        }
    }
    const bool has_class = seen_keys.count("class") != 0;
    const bool has_points = seen_keys.count("points") != 0;
    if (has_class && has_points) {
        out_error_message = "Give 'class' or 'points', not both.";
        return false;
    }
    if (!has_class && !has_points) {
        out_error_message = "Missing key 'class' or 'points'.";
        return false;
    }

    if (!is_letters_only_name(out_character.name)) {
        out_error_message =
            "'name': '" + out_character.name + "' is not " +
            std::to_string(rots::character_creation::MIN_CHARACTER_NAME_LENGTH) + " to " +
            std::to_string(rots::character_creation::MAX_CHARACTER_NAME_LENGTH) + " letters.";
        return false;
    }
    return true;
}

// Reads up to buffer.size() - offset bytes from file into buffer at offset; returns the count read.
std::size_t read_into(std::ifstream &file, std::string &buffer, std::size_t offset) {
    file.read(buffer.data() + offset, static_cast<std::streamsize>(buffer.size() - offset));
    return static_cast<std::size_t>(file.gcount());
}

} // namespace

bool read_fixture_spec_file(const std::filesystem::path &path, std::string &out_contents,
                            std::string &out_error_message) {
    std::error_code status_error;
    const std::filesystem::file_status status = std::filesystem::status(path, status_error);
    if (std::filesystem::exists(status) && !std::filesystem::is_regular_file(status)) {
        out_error_message = "Fixture spec '" + path.string() + "' is not a file.";
        return false;
    }

    std::error_code size_error;
    const std::uintmax_t size_hint = std::filesystem::file_size(path, size_error);

    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        out_error_message = "Cannot open fixture spec '" + path.string() + "'.";
        return false;
    }

    std::uintmax_t initial_size = FIXTURE_SPEC_READ_LIMIT;
    if (!size_error && size_hint < FIXTURE_SPEC_READ_LIMIT) {
        initial_size = size_hint;
    }
    std::string contents(static_cast<std::size_t>(initial_size), '\0');
    std::size_t bytes_read = read_into(file, contents, 0);
    if (bytes_read == contents.size() && contents.size() < FIXTURE_SPEC_READ_LIMIT) {
        contents.resize(static_cast<std::size_t>(FIXTURE_SPEC_READ_LIMIT));
        bytes_read += read_into(file, contents, bytes_read);
    }
    if (file.bad()) {
        out_error_message = "Cannot read fixture spec '" + path.string() + "'.";
        return false;
    }
    if (bytes_read > FIXTURE_SPEC_BYTE_LIMIT) {
        out_error_message = "Fixture spec '" + path.string() + "' is larger than " +
                            std::to_string(FIXTURE_SPEC_BYTE_LIMIT) + " bytes.";
        return false;
    }

    contents.resize(bytes_read);
    out_contents = std::move(contents);
    return true;
}

bool parse_fixture_spec(const std::string &json, FixtureSpec &out_spec,
                        std::string &out_error_message) {
    FixtureSpec spec;
    std::set<std::string> seen_keys;
    std::set<std::string> lower_case_names;
    bool character_failed = false;

    const JsonReader::ArrayValueParser parse_character =
        [&spec, &lower_case_names, &character_failed,
            &out_error_message](JsonReader& character_reader) -> JsonStatus {
        const std::string index_prefix =
            "characters[" + std::to_string(spec.characters.size()) + "]: ";
        FixtureSpec::Character character;
        if (!parse_character_object(character_reader, character, out_error_message)) {
            out_error_message.insert(0, index_prefix);
            character_failed = true;
            return rots::json::callback_failure(out_error_message);
        }

        std::string lower_case_name = ascii::to_lower_copy(character.name);
        const bool is_new_name = lower_case_names.insert(std::move(lower_case_name)).second;
        if (!is_new_name) {
            out_error_message =
                index_prefix + "'name': '" + character.name +
                "' is already the name of another character in the spec, regardless of case.";
            character_failed = true;
            return rots::json::callback_failure(out_error_message);
        }
        spec.characters.push_back(std::move(character));
        return rots::json::json_ok();
    };

    const JsonReader::ObjectPropertyParser parse_property =
        [&seen_keys, &spec, &parse_character, &character_failed, &out_error_message](
            std::string_view key, JsonReader& property_reader) -> JsonStatus {
        if (!note_new_key(key, seen_keys, out_error_message)) {
            return rots::json::callback_failure(out_error_message);
        }

        if (key == "account") {
            if (!parse_account_object(property_reader, spec, out_error_message)) {
                prefix_with_key(key, out_error_message);
                return rots::json::callback_failure(out_error_message);
            }
            return rots::json::json_ok();
        }

        if (key == "characters") {
            const JsonStatus array_status = property_reader.parse_array(parse_character);
            if (!array_status) {
                out_error_message = array_status.error()->message;
                if (!character_failed) {
                    prefix_with_key(key, out_error_message);
                }
                return rots::json::callback_failure(out_error_message);
            }
            return rots::json::json_ok();
        }
        out_error_message = "Unknown key '" + std::string(key) + "'.";
        return rots::json::callback_failure(out_error_message);
    };

    JsonReader reader(json);
    const JsonStatus root_status = reader.parse_root_object(parse_property);
    if (!root_status) {
        out_error_message = root_status.error()->message;
        return false;
    }

    for (const char *required_key : {"account", "characters"}) {
        if (seen_keys.count(required_key) == 0) {
            out_error_message = "Missing key '" + std::string(required_key) + "'.";
            return false;
        }
    }
    if (spec.characters.empty()) {
        out_error_message = "'characters': the spec names no characters.";
        return false;
    }

    out_spec = std::move(spec);
    return true;
}
