#ifndef ROTS_CLASS_CATALOG_STANDARD_CLASSES_H
#define ROTS_CLASS_CATALOG_STANDARD_CLASSES_H

#include "rots/class_catalog/profession_points.h"

#include <string_view>
#include <vector>

namespace rots::class_catalog {

// The preset classes the creation menu offers. The list never changes during the run, so the
// references, pointers and names handed out stay valid for the whole run.

// A preset class.
struct StandardClass {
    // The lower-case letter that picks this class on the creation menu.
    char letter;
    // The class's name as the help files spell it, such as "Barbarian".
    std::string_view name;
    // The class's profession points.
    ProfessionPoints points;
};

// The standard classes, in the order the creation menu lists them.
using StandardClassList = std::vector<StandardClass>;

// Returns every standard class, in the order the creation menu lists them.
[[nodiscard]] const StandardClassList& standard_classes();

// Returns the standard class with this lower-case menu letter, or null if no class has it.
[[nodiscard]] const StandardClass* find_standard_class(char letter);

// Returns the standard class with this name, ignoring ASCII case, or null if no class has it.
[[nodiscard]] const StandardClass* find_standard_class_named(std::string_view name);

// Returns the standard class with exactly these points, or null for a custom split.
[[nodiscard]] const StandardClass* find_standard_class_with_points(const ProfessionPoints& points);

} // namespace rots::class_catalog

#endif
