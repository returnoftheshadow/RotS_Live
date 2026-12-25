#include "rots/class_catalog/standard_classes.h"

#include "rots/text_formatting/ascii.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <optional>
#include <string>

namespace rots::class_catalog {

namespace {

    // A standard class as written in the table below, before its points are checked.
    struct StandardClassDefinition {
        // Becomes StandardClass::letter.
        char letter;
        // Becomes StandardClass::name.
        std::string_view name;
        // The class's points, unchecked.
        ProfessionPoints::Split points;
    };

    // The standard classes in menu order.
    constexpr std::array<StandardClassDefinition, 10> STANDARD_CLASS_DEFINITIONS = { {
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
    } };

    // Returns the definitions with their points checked.
    StandardClassList build_standard_classes()
    {
        StandardClassList classes;
        classes.reserve(STANDARD_CLASS_DEFINITIONS.size());
        for (const StandardClassDefinition& definition : STANDARD_CLASS_DEFINITIONS) {
            std::string error_message;
            const std::optional<ProfessionPoints> points
                = ProfessionPoints::create(definition.points, error_message);
            assert(points.has_value() && "A standard class must be one a player could create.");
            if (points.has_value()) {
                classes.push_back(StandardClass { definition.letter, definition.name, *points });
            }
        }
        return classes;
    }

    // Returns the first standard class that matches, or null.
    template <typename Predicate>
    const StandardClass* find_standard_class_where(Predicate matches)
    {
        const StandardClassList& classes = standard_classes();
        const auto found = std::find_if(classes.begin(), classes.end(), matches);
        if (found == classes.end()) {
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
    return find_standard_class_where([letter](const StandardClass& standard_class) -> bool {
        return standard_class.letter == letter;
    });
}

const StandardClass* find_standard_class_named(std::string_view name)
{
    return find_standard_class_where([name](const StandardClass& standard_class) -> bool {
        return ascii::equals_ignoring_case(standard_class.name, name);
    });
}

const StandardClass* find_standard_class_with_points(const ProfessionPoints& points)
{
    return find_standard_class_where([&points](const StandardClass& standard_class) -> bool {
        return standard_class.points.split() == points.split();
    });
}

} // namespace rots::class_catalog
