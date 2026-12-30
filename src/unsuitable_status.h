/* Which statuses (AFF_ in structs.h) builders should not set on items or mobs, and the warning the
 * item editor (/19, APPLY_BITVECTOR) and the mob editor (/6) give when someone newly sets one. The
 * status is set all the same.
 *
 * KEEP THIS LIST UP TO DATE. When an AFF_ status is added, or starts or stops working on worn items
 * or on mobs, decide here whether it is suitable, and give the builder helps and guides
 * (lib/text/shap_tbl "OBJ BITVECTOR", docs/shape_object.md, and for mobs the /6 menu, "MOB2 6" and
 * docs/shape_mob.md) only the suitable ones: they do not mention the others at all, so that nobody
 * tries them. unsuitable_status_tests.cpp fails when the item help or guide disagrees with this
 * list.
 *
 * A status is unsuitable when the game sets and clears it itself, when it harms the one who has it
 * by mistake, or when it does nothing without the spell affect that normally comes with it. */
#ifndef UNSUITABLE_STATUS_H
#define UNSUITABLE_STATUS_H

#include "structs.h"

#include <array>
#include <string>

extern char* affected_bits[];

namespace unsuitable_status {

/* How many statuses affected_by holds. */
constexpr int STATUS_COUNT = 32;

/* One status builders should not set. */
struct entry {
    // The AFF_ status.
    unsigned int status;
    // Whether the item editor warns about it.
    bool on_items;
    // Whether the mob editor warns about it. A status that merely does nothing on a mob is left
    // out: many live mobs have one.
    bool on_mobs;
    // What to use instead on an item and on a mob; null for no advice.
    const char* instead_on_item;
    const char* instead_on_mob;
};

constexpr std::array<entry, 20> LIST = { {
    { AFF_HIDE, true, false, nullptr, nullptr },
    { AFF_CHARM, true, true, nullptr, nullptr },
    { AFF_CURSE, true, false, nullptr, nullptr },
    { AFF_SANCTUARY, true, false, nullptr, nullptr }, // glows, but protects from nothing
    { AFF_TWOHANDED, true, false, nullptr, nullptr },
    { AFF_POISON, true, true, "For poison use 27, the spell.", nullptr },
    { AFF_SHIELD, true, false, nullptr, nullptr },
    { AFF_UNUSED, true, false, nullptr, nullptr },
    { AFF_CONFUSE, true, false, nullptr, nullptr }, // no strength without the spell's affect
    { AFF_SLEEP, true, false, nullptr, nullptr },
    { AFF_BASH, true, true, nullptr, nullptr },
    { AFF_FEAR, true, false, nullptr, nullptr },
    { AFF_BLIND, false, true, nullptr, nullptr },
    { AFF_FOLLOW, true, false, nullptr, nullptr },
    { AFF_HUNT, true, true, nullptr, "To chase, use CHASE: 22 in the /5 menu." },
    { AFF_WAITING, true, true, nullptr, nullptr },
    { AFF_WAITWHEEL, true, true, nullptr, nullptr },
    { 1u << 28, true, false, nullptr, nullptr }, // no status has this number
    { AFF_HAZE, false, true, nullptr, nullptr },
    { static_cast<unsigned int>(AFF_HALLUCINATE), true, false, nullptr, nullptr }, // nothing without the affect
} };

/* The list's entry for status number <number>, or null when it has none. */
inline const entry* find(int number)
{
    if (number < 0 || number >= STATUS_COUNT) {
        return nullptr;
    }
    for (const entry& listed : LIST) {
        if (listed.status == 1u << number) {
            return &listed;
        }
    }
    return nullptr;
}

/* The status's name as stat shows it, or its number when it has none. */
inline std::string name_of(int number)
{
    std::string name = affected_bits[number];
    // The table's last name runs into its end mark.
    name = name.substr(0, name.find('\n'));
    return name.empty() ? "Status " + std::to_string(number) : name;
}

inline std::string warning_text(int number, const char* kind, const char* instead)
{
    std::string text = "Warning: " + name_of(number) + " is not meant for " + kind + ".";
    if (instead != nullptr) {
        text += " ";
        text += instead;
    }
    return text + "\n\rIt is set anyway.\n\r";
}

/* What to tell the builder who changed one of an item's affects from <old_affect> to
 * <new_affect>; empty when there is nothing to say. */
inline std::string item_warning(const obj_affected_type& old_affect, const obj_affected_type& new_affect)
{
    if (new_affect.location != APPLY_BITVECTOR
        || (old_affect.location == new_affect.location && old_affect.modifier == new_affect.modifier)) {
        return "";
    }
    const entry* const listed = find(new_affect.modifier);
    if (listed == nullptr || !listed->on_items) {
        return "";
    }
    return warning_text(new_affect.modifier, "items", listed->instead_on_item);
}

/* What to tell the builder who changed a mob's statuses from <old_statuses> to <new_statuses>: one
 * warning for each unsuitable status that was not there before. */
inline std::string mob_warning(long old_statuses, long new_statuses)
{
    const unsigned int added = static_cast<unsigned int>(new_statuses) & ~static_cast<unsigned int>(old_statuses);
    std::string text;
    for (int number = 0; number < STATUS_COUNT; ++number) {
        const entry* const listed = (added >> number & 1u) ? find(number) : nullptr;
        if (listed != nullptr && listed->on_mobs) {
            text += warning_text(number, "mobs", listed->instead_on_mob);
        }
    }
    return text;
}

} // namespace unsuitable_status

#endif /* UNSUITABLE_STATUS_H */
