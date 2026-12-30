#ifndef CLASS_MENU_H
#define CLASS_MENU_H

#include <string>

// Returns the creation menu's list of the standard classes: four to a row, each name with its menu
// letter in brackets, such as "Mys[T]ic", and each row ending in "\r\n".
[[nodiscard]] std::string standard_class_menu();

#endif /* CLASS_MENU_H */
