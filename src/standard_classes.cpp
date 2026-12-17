#include "standard_classes.h"

#include "char_utils.h"
#include "structs.h"
#include "utils.h"

#include <optional>
#include <string>

const StandardClass* find_standard_class_matching(const char_data& character)
{
    if (character.profs == nullptr) {
        std::string message = "find_standard_class_matching: ";
        message += utils::get_name_or_someone(character);
        message += " has no profession data.";
        log(message.c_str());
        return nullptr;
    }

    // Points over budget have no valid split and so no standard class.
    std::string error_message;
    const std::optional<ProfessionPoints> points = allotted_points(character, error_message);
    if (!points) {
        return nullptr;
    }
    return rots::class_catalog::find_standard_class_with_points(*points);
}
