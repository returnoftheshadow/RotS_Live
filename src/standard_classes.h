#ifndef STANDARD_CLASSES_H
#define STANDARD_CLASSES_H

#include "profession_points.h"

#include <string_view>
#include <vector>

struct char_data;

// The registry of standard classes: the preset classes the creation menu offers, each a menu
// letter and a name for one set of profession points. The registry never changes during the run,
// so the references, pointers and names it hands out stay valid for the whole run.

// A preset class.
struct StandardClass {
    // The lower-case letter that picks this class on the creation menu.
    char letter;
    // The class's name as the help files spell it, such as "Barbarian".
    std::string_view name;
    // The class's profession points.
    ProfessionPoints points;
};

// The registry's classes, in the order the creation menu lists them.
using StandardClassList = std::vector<StandardClass>;

// Returns every standard class.
[[nodiscard]] const StandardClassList& standard_classes();

// Returns the standard class with this lower-case creation-menu letter, or null if no class has
// it.
[[nodiscard]] const StandardClass* find_standard_class(char letter);

// Returns the standard class with this name, ignoring ASCII case, such as "barbarian"; null if no
// class has it.
[[nodiscard]] const StandardClass* find_standard_class_named(std::string_view name);

// Returns the standard class whose points equal character's profession points; null for any other
// split, which makes the character's class a custom one, or for a character without profession
// data.
[[nodiscard]] const StandardClass* find_standard_class_matching(const char_data& character);

#endif /* STANDARD_CLASSES_H */
