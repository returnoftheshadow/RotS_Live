#ifndef STANDARD_CLASSES_H
#define STANDARD_CLASSES_H

#include "profession_points.h"
#include "rots/class_catalog/standard_classes.h"

struct char_data;

using rots::class_catalog::find_standard_class;
using rots::class_catalog::find_standard_class_named;
using rots::class_catalog::standard_classes;
using rots::class_catalog::StandardClass;
using rots::class_catalog::StandardClassList;

// Returns the standard class whose points equal character's profession points; null for any other
// split, which makes the character's class a custom one, or for a character without profession
// data.
[[nodiscard]] const StandardClass* find_standard_class_matching(const char_data& character);

#endif /* STANDARD_CLASSES_H */
