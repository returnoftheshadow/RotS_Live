#include "standard_classes.h"

#include "rots/text_formatting/ascii.h"
#include "char_utils.h"
#include "structs.h"
#include "utils.h"

#include <algorithm>
#include <iterator>
#include <optional>
#include <string>

namespace {

// A standard class as written in the table below, before its points are checked.
struct StandardClassDefinition {
    // The class's creation-menu letter.
    char letter;
    // The class's name as the help files spell it; becomes StandardClass::name.
    std::string_view name;
    // The class's points, unchecked.
    ProfessionPoints::Split points;
};

// The standard classes in menu order.
constexpr StandardClassDefinition STANDARD_CLASS_DEFINITIONS[] = {
    { 't', "Mystic", { 0, 25, 100, 9, 16 } },
    { 'r', "Ranger", { 0, 16, 9, 100, 25 } },
    { 'w', "Warrior", { 0, 9, 16, 25, 100 } },
    { 'm', "Mage", { 0, 100, 25, 16, 9 } },
    { 'n', "Conjurer", { 0, 64, 64, 9, 13 } },
    { 'i', "Wizard", { 0, 121, 16, 9, 4 } },
    { 'h', "Healer", { 0, 25, 121, 0, 4 } },
    { 's', "Swashbuckler", { 0, 9, 13, 64, 64 } },
    { 'b', "Barbarian", { 0, 0, 4, 25, 121 } },
    { 'a', "Adventurer", { 0, 36, 36, 36, 42 } },
};

// Logs that definition was left out of the registry because its points are not valid.
void log_invalid_definition(const StandardClassDefinition& definition, std::string_view error_message)
{
    std::string message = "standard class ";
    message.append(definition.name);
    message += " left out: ";
    message.append(error_message);
    log(message.c_str());
}

// Returns the registry built from the definitions; a definition ProfessionPoints::create refuses
// is logged and left out.
StandardClassList build_standard_classes()
{
    StandardClassList classes;
    classes.reserve(std::size(STANDARD_CLASS_DEFINITIONS));
    for (const StandardClassDefinition& definition : STANDARD_CLASS_DEFINITIONS) {
        std::string error_message;
        const std::optional<ProfessionPoints> points = ProfessionPoints::create(definition.points, error_message);
        if (!points) {
            log_invalid_definition(definition, error_message);
            continue;
        }
        classes.push_back(StandardClass { definition.letter, definition.name, *points });
    }
    return classes;
}

// Returns the first standard class that matches, or null.
template <typename Predicate>
const StandardClass* find_standard_class_where(Predicate matches)
{
    const StandardClassList& classes = standard_classes();
    const auto classes_begin = classes.begin();
    const auto classes_end = classes.end();
    const auto found = std::find_if(classes_begin, classes_end, matches);
    if (found == classes_end) {
        return nullptr;
    }
    return &*found;
}

} // namespace

const StandardClassList& standard_classes()
{
    static const StandardClassList classes = build_standard_classes();
    return classes;
}

const StandardClass* find_standard_class(char letter)
{
    return find_standard_class_where(
        [letter](const StandardClass& standard_class) -> bool { return standard_class.letter == letter; });
}

const StandardClass* find_standard_class_named(std::string_view name)
{
    return find_standard_class_where([name](const StandardClass& standard_class) -> bool {
        return ascii::equals_ignoring_case(standard_class.name, name);
    });
}

const StandardClass* find_standard_class_matching(const char_data& character)
{
    if (character.profs == nullptr) {
        std::string message = "find_standard_class_matching: ";
        message += utils::get_name_or_someone(character);
        message += " has no profession data.";
        log(message.c_str());
        return nullptr;
    }

    const char_prof_data& profession_data = *character.profs;
    return find_standard_class_where([&profession_data](const StandardClass& standard_class) -> bool {
        return standard_class.points.matches(profession_data);
    });
}
