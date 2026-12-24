#ifndef ROTS_CLASS_CATALOG_STANDARD_CLASSES_H
#define ROTS_CLASS_CATALOG_STANDARD_CLASSES_H

#include "rots/class_catalog/profession_points.h"

#include <string_view>
#include <vector>

namespace rots::class_catalog {

// A preset character class offered during character creation.
struct StandardClass {
    // Lower-case menu key that picks this class during character creation.
    char letter;
    // Canonical class display name, such as "Barbarian".
    std::string_view name;
    // Validated profession-point allocation for this preset class.
    ProfessionPoints points;
};

// Ordered collection of all preset standard classes.
using StandardClassList = std::vector<StandardClass>;

// Returns every standard class, in the order the creation menu lists them. The list and all it
// refers to stay valid for the whole run.
[[nodiscard]] const StandardClassList& standard_classes();

// Returns the standard class with this lower-case menu letter, or nullptr if none matches.
[[nodiscard]] const StandardClass* find_standard_class(char letter);

// Returns the standard class with this name, ignoring ASCII case, or nullptr if none matches.
[[nodiscard]] const StandardClass* find_standard_class_named(std::string_view name);

// Returns the standard class with exactly these points, or nullptr for a custom split.
[[nodiscard]] const StandardClass* find_standard_class_with_points(const ProfessionPoints& points);

} // namespace rots::class_catalog

#endif
