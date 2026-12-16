#include "rots/character_repository/old_enchantments.h"

#include <algorithm>

namespace rots::character_repository {

namespace {

    // Saved codes from the server's structs.h.
    constexpr std::int32_t ITEM_WEAPON = 5;
    constexpr bit_flags::BitFlags ITEM_MAGIC = 1U << 6;
    constexpr bit_flags::BitFlags ITEM_ANTI_GOOD = 1U << 9;
    constexpr bit_flags::BitFlags ITEM_ANTI_EVIL = 1U << 10;
    constexpr std::int32_t APPLY_NONE = 0;
    constexpr std::int32_t APPLY_OB = 18;
    constexpr std::int32_t ENCHANT_OB = 1;
    constexpr std::int32_t ENCHANT_ALIGN_NEUTRAL = 0;
    constexpr std::int32_t ENCHANT_ALIGN_GOOD = 1;
    constexpr std::int32_t ENCHANT_ALIGN_EVIL = 2;

    // Offensive bonus the spell gives.
    constexpr std::int32_t ENCHANT_WEAPON_BONUS = 6;

    // Weapons built with that bonus and magic. A saved copy of one looks exactly like an enchanted
    // plain weapon, so they are told apart by number.
    constexpr std::array<std::int32_t, 3> WEAPONS_BUILT_WITH_BONUS { 5039, 5410, 5614 };

    // True when the saved object has everything the spell leaves and nothing else.
    bool looks_enchanted(const SavedObjectTraits& object)
    {
        const bool spell_affect = object.affects[0].location == APPLY_OB
            && object.affects[0].modifier == ENCHANT_WEAPON_BONUS
            && object.affects[1].location == APPLY_NONE;
        const bool built_that_way = std::find(WEAPONS_BUILT_WITH_BONUS.begin(),
                                        WEAPONS_BUILT_WITH_BONUS.end(), object.item_number)
            != WEAPONS_BUILT_WITH_BONUS.end();
        return object.recorded_enchantments == 0 && (object.extra_flags & ITEM_MAGIC) != 0
            && spell_affect && !built_that_way;
    }

    // The spell leaves ITEM_ANTI_EVIL for a good caster and ITEM_ANTI_GOOD for an evil one. A copy
    // with both got one of them from its prototype; that one is not the caster's.
    std::int32_t caster_alignment(
        bit_flags::BitFlags object_flags, bit_flags::BitFlags prototype_flags)
    {
        constexpr bit_flags::BitFlags both_flags = ITEM_ANTI_GOOD | ITEM_ANTI_EVIL;
        bit_flags::BitFlags caster_flags = object_flags & both_flags;
        if (caster_flags == both_flags) {
            caster_flags &= ~prototype_flags;
        }

        if (caster_flags == ITEM_ANTI_EVIL) {
            return ENCHANT_ALIGN_GOOD;
        }

        if (caster_flags == ITEM_ANTI_GOOD) {
            return ENCHANT_ALIGN_EVIL;
        }
        return ENCHANT_ALIGN_NEUTRAL;
    }

} // namespace

std::optional<persistence_dto::ObjectRecord::Enchantment> find_old_enchantment(
    const SavedObjectTraits& object, const PrototypeLookup& find_prototype)
{
    if (!looks_enchanted(object)) {
        return std::nullopt;
    }

    const auto prototype = find_prototype(object.item_number);
    if (!prototype || prototype->type != ITEM_WEAPON) {
        return std::nullopt;
    }

    persistence_dto::ObjectRecord::Enchantment enchantment;
    enchantment.type = ENCHANT_OB;
    enchantment.alignment = caster_alignment(object.extra_flags, prototype->extra_flags);
    enchantment.amount = ENCHANT_WEAPON_BONUS;
    return enchantment;
}

} // namespace rots::character_repository
