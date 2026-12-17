#ifndef ROTS_CLASS_CATALOG_STANDARD_CLASSES_H
#define ROTS_CLASS_CATALOG_STANDARD_CLASSES_H

#include "rots/class_catalog/profession_points.h"

#include <string_view>
#include <vector>

namespace rots::class_catalog {

// A preset class.
struct StandardClass {
    // The lower-case letter that picks this class on the creation menu.
    char letter;
    // The class's name as the help files spell it, such as "Barbarian".
    std::string_view name;
    // The class's profession points.
    ProfessionPoints points;
};

// Every preset class.
using StandardClassList = std::vector<StandardClass>;

// Returns every standard class, in the order the creation menu lists them. The list and all it
// refers to stay valid for the whole run.
[[nodiscard]] const StandardClassList& standard_classes();

// Returns the standard class with this lower-case menu letter, or null if no class has it.
[[nodiscard]] const StandardClass* find_standard_class(char letter);

// Returns the standard class with this name, ignoring ASCII case, or null if no class has it.
[[nodiscard]] const StandardClass* find_standard_class_named(std::string_view name);

// Returns the standard class with exactly these points, or null for a custom split.
[[nodiscard]] const StandardClass* find_standard_class_with_points(const ProfessionPoints& points);

} // namespace rots::class_catalog

#endif
