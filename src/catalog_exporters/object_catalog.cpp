#include "rots/catalog_exporters/object_catalog.h"
#include "rots/class_catalog/profession_coefficient.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace rots::catalog_exporters {
namespace {

    using domain_ids::ObjVnum;
    using persistence_dto::WorldObjDef;

    // Item types matching src/structs.h.
    constexpr std::int32_t ITEM_LIGHT = 1;
    constexpr std::int32_t ITEM_SCROLL = 2;
    constexpr std::int32_t ITEM_WAND = 3;
    constexpr std::int32_t ITEM_STAFF = 4;
    constexpr std::int32_t ITEM_WEAPON = 5;
    constexpr std::int32_t ITEM_FIREWEAPON = 6;
    constexpr std::int32_t ITEM_MISSILE = 7;
    constexpr std::int32_t ITEM_TREASURE = 8;
    constexpr std::int32_t ITEM_ARMOR = 9;
    constexpr std::int32_t ITEM_POTION = 10;
    constexpr std::int32_t ITEM_WORN = 11;
    constexpr std::int32_t ITEM_OTHER = 12;
    constexpr std::int32_t ITEM_TRASH = 13;
    constexpr std::int32_t ITEM_TRAP = 14;
    constexpr std::int32_t ITEM_CONTAINER = 15;
    constexpr std::int32_t ITEM_NOTE = 16;
    constexpr std::int32_t ITEM_DRINKCON = 17;
    constexpr std::int32_t ITEM_KEY = 18;
    constexpr std::int32_t ITEM_FOOD = 19;
    constexpr std::int32_t ITEM_MONEY = 20;
    constexpr std::int32_t ITEM_PEN = 21;
    constexpr std::int32_t ITEM_BOAT = 22;
    constexpr std::int32_t ITEM_FOUNTAIN = 23;
    constexpr std::int32_t ITEM_SHIELD = 24;
    constexpr std::int32_t ITEM_LEVER = 25;
    constexpr std::int32_t ITEM_KEYRING = 26;

    // Item flags and wear slots matching src/structs.h.
    constexpr std::int32_t ITEM_MAGIC = 1 << 6;
    constexpr std::uint32_t ITEM_WEAR_FINGER = 2;
    constexpr std::uint32_t ITEM_WEAR_NECK = 4;
    constexpr std::uint32_t ITEM_WEAR_BODY = 8;
    constexpr std::uint32_t ITEM_WEAR_HEAD = 16;
    constexpr std::uint32_t ITEM_WEAR_LEGS = 32;
    constexpr std::uint32_t ITEM_WEAR_FEET = 64;
    constexpr std::uint32_t ITEM_WEAR_HANDS = 128;
    constexpr std::uint32_t ITEM_WEAR_ARMS = 256;
    constexpr std::uint32_t ITEM_WEAR_ABOUT = 1024;
    constexpr std::uint32_t ITEM_WEAR_WAISTE = 2048;
    constexpr std::uint32_t ITEM_WEAR_WRIST = 4096;

    // Weapon attack type codes matching src/spells.h.
    constexpr std::int32_t TYPE_HIT = 130;
    constexpr std::int32_t TYPE_BLUDGEON = 131;
    constexpr std::int32_t TYPE_PIERCE = 132;
    constexpr std::int32_t TYPE_SLASH = 133;
    constexpr std::int32_t TYPE_WHIP = 135;
    constexpr std::int32_t TYPE_SPEARS = 136;
    constexpr std::int32_t TYPE_CLEAVE = 140;
    constexpr std::int32_t TYPE_FLAIL = 141;
    constexpr std::int32_t TYPE_SMITE = 142;
    constexpr std::int32_t TYPE_CRUSH = 143;

    constexpr std::int32_t WT_BOW = 13;
    constexpr std::int32_t WT_CROSSBOW = 14;

    // Singular combat verbs matching attack_hit_text[] in src/fight.cpp.
    constexpr std::array<std::string_view, 15> ATTACK_HIT_SINGULAR = {
        "hit", "pound", "pierce", "slash", "stab",
        "whip", "stab", "claw", "bite", "sting",
        "cleave", "flail", "smite", "crush", "crush3"
    };

    // Material names matching object_materials[] in src/consts.cpp.
    constexpr std::array<std::string_view, 14> OBJECT_MATERIALS = {
        "Usual stuff", "cloth", "leather", "chain", "metal", "wood", "stone",
        "crystal", "gold", "silver", "mithril", "fur", "glass", "plant"
    };

    // Direction names matching dirs[] in src/consts.cpp.
    constexpr std::array<std::string_view, 6> DIRECTIONS = {
        "north", "east", "south", "west", "up", "down"
    };

    // Affect names matching apply_types[] in src/consts.cpp (excluding sentinel).
    constexpr std::array<std::string_view, 40> APPLY_TYPES = {
        "NONE", "STR", "DEX", "INT", "WIS", "CON",
        "SEX", "CLASS", "LEVEL", "AGE", "CHAR_WEIGHT", "CHAR_HEIGHT",
        "MANA", "HIT", "MOVE", "GOLD", "EXP", "DODGE",
        "OB", "DAMROLL", "SAVING_SPELL", "WILLPOWER", "REGEN", "VISION",
        "SPEED", "PERCEPTION", "ARMOR", "SPELL", "BITVECTOR", "MANA_REGEN",
        "RESISTANCE", "VULNERAB", "MAUL", "BEND", "PKMAGE", "PKMYSTIC",
        "PKRANGER", "PKWARRIOR", "SPELLPEN", "SPELLPOWER"
    };

    constexpr std::string_view SKIN_INDENT = "&nbsp;&nbsp;- ";

    constexpr std::uint32_t HANDED_TWO_MASK = (1u << 5) | (1u << 6) | (1u << 7) | (1u << 8)
        | (1u << 9) | (1u << 10);
    constexpr std::uint32_t HANDED_ONE_MASK = (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3)
        | (1u << 4);

    constexpr std::size_t WEAPON_KIND_COUNT = 6;
    constexpr std::size_t HANDED_COUNT = 2;
    constexpr std::size_t ARMOR_SLOT_COUNT = 11;
    constexpr std::size_t TOP_TYPE_COUNT = 26;

    // One weapon kind category and its matching bitmask over (weapon_hit_type - TYPE_HIT).
    struct WeaponKindDef {
        std::uint32_t mask; // Bitmask of weapon hit types relative to TYPE_HIT.
        std::array<std::string_view, 3> keywords; // Selection keywords, empty unused slots.
        std::array<std::string_view, HANDED_COUNT> titles; // Two-handed then one-handed titles.
    };

    // One armor wear-slot table definition.
    struct ArmorSlotDef {
        std::string_view title; // Display title.
        std::string_view keyword; // Selection keyword.
        std::uint32_t wear_mask; // ITEM_WEAR_* bit.
    };

    // One top-level item category definition.
    struct TopTypeDef {
        std::int32_t item_type; // ITEM_* value.
        std::string_view title; // Display title (empty for parent categories with subtypes).
        std::string_view keyword; // Selection keyword.
    };

    // Flat immutable description of one output leaf table in display order.
    struct LeafTableDef {
        std::string_view title; // HTML heading and progress title.
        std::int32_t item_type; // ITEM_* type code.
        std::uint32_t weapon_mask; // Nonzero for weapon subtype leaves.
        std::uint32_t handed_mask; // Nonzero for weapon handedness leaves.
        std::uint32_t armor_mask; // Nonzero for armor wear-slot leaves.
        std::int8_t weapon_kind; // 0..WEAPON_KIND_COUNT-1 for weapon leaves, else -1.
    };

    constexpr std::array<std::array<std::string_view, 2>, HANDED_COUNT> HANDED_KEYWORDS = { { { "2h", "two-handed" },
        { "1h", "one-handed" } } };

    constexpr std::array<WeaponKindDef, WEAPON_KIND_COUNT> WEAPON_KINDS = { { { (1u << (TYPE_WHIP - TYPE_HIT)) | (1u << (TYPE_FLAIL - TYPE_HIT)),
                                                                                  { "whip", "flail", "" },
                                                                                  { "Two-handed Whips and Flails", "One-handed Whips and Flails" } },
        { 1u << (TYPE_SLASH - TYPE_HIT),
            { "slash", "", "" },
            { "Two-handed Slashing Weapons", "One-handed Slashing Weapons" } },
        { 1u << (TYPE_PIERCE - TYPE_HIT),
            { "pierce", "", "" },
            { "Two-handed Piercing Weapons", "One-handed Piercing Weapons" } },
        { (1u << (TYPE_CRUSH - TYPE_HIT)) | (1u << (TYPE_BLUDGEON - TYPE_HIT))
                | (1u << (TYPE_SMITE - TYPE_HIT)),
            { "crush", "pound", "smite" },
            { "Two-handed Concussion Weapons", "One-handed Concussion Weapons" } },
        { 1u << (TYPE_CLEAVE - TYPE_HIT),
            { "cleave", "", "" },
            { "Two-handed Axes", "One-handed Axes" } },
        { 1u << (TYPE_SPEARS - TYPE_HIT),
            { "stab", "", "" },
            { "Two-handed Spears", "One-handed Spears" } } } };

    constexpr std::array<ArmorSlotDef, ARMOR_SLOT_COUNT> ARMOR_SLOTS = { { { "Worn on Head", "head", ITEM_WEAR_HEAD },
        { "Worn on Neck", "neck", ITEM_WEAR_NECK },
        { "Cloaks", "about", ITEM_WEAR_ABOUT },
        { "Worn on Body", "body", ITEM_WEAR_BODY },
        { "Belts", "waist", ITEM_WEAR_WAISTE },
        { "Worn on Arms", "arms", ITEM_WEAR_ARMS },
        { "Worn on Wrist (Armor)", "wrist", ITEM_WEAR_WRIST },
        { "Worn on Hands", "hands", ITEM_WEAR_HANDS },
        { "Rings (Armor)", "finger", ITEM_WEAR_FINGER },
        { "Worn on Legs", "legs", ITEM_WEAR_LEGS },
        { "Worn on Feet", "feet", ITEM_WEAR_FEET } } };

    constexpr std::array<TopTypeDef, TOP_TYPE_COUNT> TOP_TYPES = { { { ITEM_LIGHT, "Light Sources", "light" },
        { ITEM_SCROLL, "Scrolls", "scroll" },
        { ITEM_WAND, "Wands", "wand" },
        { ITEM_STAFF, "Staves", "staff" },
        { ITEM_WEAPON, "Weapons", "weapon" },
        { ITEM_FIREWEAPON, "Fire Weapons", "fireweapon" },
        { ITEM_MISSILE, "Missile Weapons", "missile" },
        { ITEM_TREASURE, "Treasure", "treasure" },
        { ITEM_ARMOR, "Armor", "armor" },
        { ITEM_POTION, "Potions", "potion" },
        { ITEM_WORN, "Worn", "worn" },
        { ITEM_OTHER, "Other", "other" },
        { ITEM_TRASH, "Trash", "trash" },
        { ITEM_TRAP, "Traps", "trap" },
        { ITEM_CONTAINER, "Containers", "container" },
        { ITEM_NOTE, "Notes", "note" },
        { ITEM_DRINKCON, "Drink Containers", "drinkcon" },
        { ITEM_KEY, "Keys", "key" },
        { ITEM_FOOD, "Food Sources", "food" },
        { ITEM_MONEY, "Money Objects", "money" },
        { ITEM_PEN, "Writing Instruments", "pen" },
        { ITEM_BOAT, "Boats", "boat" },
        { ITEM_FOUNTAIN, "Fountains", "fountain" },
        { ITEM_SHIELD, "Shields", "shield" },
        { ITEM_LEVER, "Lever Objects", "lever" },
        { ITEM_KEYRING, "Keyrings", "keyring" } } };

    constexpr std::size_t LEAF_TABLE_COUNT = 4 + (WEAPON_KIND_COUNT * HANDED_COUNT) + 3
        + ARMOR_SLOT_COUNT + 17;

    constexpr std::array<LeafTableDef, LEAF_TABLE_COUNT> build_leaf_tables()
    {
        std::array<LeafTableDef, LEAF_TABLE_COUNT> leaves { };
        std::size_t out = 0;
        for (const auto& top : TOP_TYPES) {
            if (top.item_type == ITEM_WEAPON) {
                for (std::size_t kind = 0; kind < WEAPON_KIND_COUNT; ++kind) {
                    const auto& def = WEAPON_KINDS[kind];
                    leaves[out++] = { def.titles[0], ITEM_WEAPON, def.mask, HANDED_TWO_MASK, 0,
                        static_cast<std::int8_t>(kind) };
                    leaves[out++] = { def.titles[1], ITEM_WEAPON, def.mask, HANDED_ONE_MASK, 0,
                        static_cast<std::int8_t>(kind) };
                }
            } else if (top.item_type == ITEM_ARMOR) {
                for (const auto& slot : ARMOR_SLOTS) {
                    leaves[out++] = { slot.title, ITEM_ARMOR, 0, 0, slot.wear_mask, -1 };
                }
            } else {
                leaves[out++] = { top.title, top.item_type, 0, 0, 0, -1 };
            }
        }
        return leaves;
    }

    constexpr std::array<LeafTableDef, LEAF_TABLE_COUNT> LEAF_TABLES = build_leaf_tables();

    constexpr std::string_view HTML_HEADER = "<HTML>\n"
                                             "<HEAD>\n"
                                             "<STYLE>\n"
                                             "     body {background-color: black}\n"
                                             "     body {color: white}\n"
                                             "     td {font-size: small}\n"
                                             "     th {font-size: x-small}\n"
                                             "</STYLE>\n"
                                             "</HEAD>\n"
                                             "\n"
                                             "<BODY>\n";

    constexpr std::string_view HTML_FOOTER = "</BODY>\n"
                                             "</HTML>\n";

    char ascii_lower(char ch)
    {
        if (ch >= 'A' && ch <= 'Z') {
            return static_cast<char>(ch - 'A' + 'a');
        }
        return ch;
    }

    bool ascii_space(char ch)
    {
        return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\v' || ch == '\f';
    }

    bool is_fill_word(std::string_view word)
    {
        constexpr std::array<std::string_view, 7> FILL_WORDS = {
            "in", "from", "with", "the", "on", "at", "to"
        };
        return std::find(FILL_WORDS.begin(), FILL_WORDS.end(), word) != FILL_WORDS.end();
    }

    // Mirrors one_argument() tokenization: skips whitespace and fill words, lowercases ASCII,
    // and ends cleanly at '\'' or end of input.
    std::string next_keyword(std::string_view& in_out_rest)
    {
        std::string word;
        do {
            word.clear();
            while (!in_out_rest.empty() && ascii_space(in_out_rest.front())) {
                in_out_rest.remove_prefix(1);
            }
            if (in_out_rest.empty()) {
                return word;
            }
            if (in_out_rest.front() == '\'') {
                in_out_rest.remove_prefix(1);
                return word;
            }
            while (!in_out_rest.empty()
                && static_cast<unsigned char>(in_out_rest.front()) > ' ') {
                word.push_back(ascii_lower(in_out_rest.front()));
                in_out_rest.remove_prefix(1);
            }
        } while (is_fill_word(word));
        return word;
    }

    // Mirrors weapon_hit_type() in src/fight.cpp, including case 13 fallthrough.
    std::int32_t weapon_hit_type(std::int32_t weapon_type)
    {
        switch (weapon_type) {
        case 0:
        case 1:
        case 2:
            return TYPE_WHIP;
        case 3:
        case 4:
            return TYPE_SLASH;
        case 5:
            return TYPE_FLAIL;
        case 6:
            return TYPE_CRUSH;
        case 7:
            return TYPE_BLUDGEON;
        case 8:
        case 9:
            return TYPE_CLEAVE;
        case 10:
            return TYPE_SPEARS;
        case 11:
            return TYPE_PIERCE;
        case 12:
            return TYPE_SMITE;
        case 13:
        case 14:
            return TYPE_BLUDGEON;
        default:
            return TYPE_HIT;
        }
    }

    bool weapon_type_ok(std::int32_t weapon_type)
    {
        return weapon_type >= 0 && weapon_type <= 14;
    }

    std::uint32_t weapon_typemask(const WorldObjDef& item)
    {
        const std::int32_t offset = weapon_hit_type(item.values[3]) - TYPE_HIT;
        if (offset < 0 || offset >= 32) {
            return 0u;
        }
        return 1u << offset;
    }

    std::uint32_t handed_typemask(const WorldObjDef& item)
    {
        const std::int32_t bulk = item.values[2];
        if (bulk < 0 || bulk > 10) {
            return 0u;
        }
        return 1u << bulk;
    }

    bool is_gizmo(const WorldObjDef& item)
    {
        return item.short_description == "gizmo";
    }

    bool is_skin(const WorldObjDef& item)
    {
        return item.skin_base != 0;
    }

    // Matches WorldCatalog::object_index() and legacy real_object() midpoint search.
    int resolve_object_index(const std::vector<WorldObjDef>& objects, std::int32_t vnum)
    {
        int lower = 0;
        int upper = static_cast<int>(objects.size()) - 1;
        while (lower <= upper) {
            const int middle = lower + (upper - lower) / 2;
            const std::int32_t candidate = objects[static_cast<std::size_t>(middle)].number.value();
            if (candidate == vnum) {
                return middle;
            }
            if (candidate > vnum) {
                upper = middle - 1;
            } else {
                lower = middle + 1;
            }
        }
        return -1;
    }

    int weapon_kind_of(const WorldObjDef& item)
    {
        const std::uint32_t mask = weapon_typemask(item);
        for (std::size_t kind = 0; kind < WEAPON_KIND_COUNT; ++kind) {
            if ((WEAPON_KINDS[kind].mask & mask) != 0) {
                return static_cast<int>(kind);
            }
        }
        return -1;
    }

    bool matches_any_armor_slot(const WorldObjDef& item)
    {
        const std::uint32_t wear = static_cast<std::uint32_t>(item.wear);
        for (const auto& slot : ARMOR_SLOTS) {
            if ((slot.wear_mask & wear) != 0) {
                return true;
            }
        }
        return false;
    }

    bool matches_leaf(const LeafTableDef& leaf, const WorldObjDef& item)
    {
        if (item.type != leaf.item_type) {
            return false;
        }
        if (leaf.weapon_mask != 0) {
            return (leaf.weapon_mask & weapon_typemask(item)) != 0
                && (leaf.handed_mask & handed_typemask(item)) != 0;
        }
        if (leaf.armor_mask != 0) {
            return (leaf.armor_mask & static_cast<std::uint32_t>(item.wear)) != 0;
        }
        return true;
    }

    int type_cell_count(std::int32_t item_type)
    {
        switch (item_type) {
        case ITEM_LIGHT:
        case ITEM_NOTE:
        case ITEM_DRINKCON:
        case ITEM_KEYRING:
            return 1;
        case ITEM_CONTAINER:
        case ITEM_FOOD:
        case ITEM_FOUNTAIN:
        case ITEM_LEVER:
            return 2;
        case ITEM_ARMOR:
        case ITEM_SHIELD:
            return 4;
        case ITEM_WEAPON:
            return 5;
        default:
            return 0;
        }
    }

    // Locale-independent signed decimal formatting.
    std::string format_int(std::int64_t value)
    {
        if (value == 0) {
            return "0";
        }
        const bool negative = value < 0;
        std::uint64_t magnitude = 0;
        if (negative) {
            magnitude = static_cast<std::uint64_t>(-(value + 1)) + 1u;
        } else {
            magnitude = static_cast<std::uint64_t>(value);
        }
        std::string digits;
        while (magnitude > 0) {
            digits.push_back(static_cast<char>('0' + (magnitude % 10u)));
            magnitude /= 10u;
        }
        if (negative) {
            digits.push_back('-');
        }
        std::reverse(digits.begin(), digits.end());
        return digits;
    }

    std::string format_signed_int(std::int64_t value)
    {
        std::string text = format_int(value);
        if (value >= 0) {
            text.insert(text.begin(), '+');
        }
        return text;
    }

    // Locale-independent formatting of damage tenths (exact match for %.1f on int/10.0).
    std::string format_tenths(std::int32_t tenths)
    {
        const bool negative = tenths < 0;
        const std::uint64_t magnitude = negative
            ? static_cast<std::uint64_t>(-(static_cast<std::int64_t>(tenths) + 1)) + 1u
            : static_cast<std::uint64_t>(tenths);
        std::string result;
        if (negative) {
            result.push_back('-');
        }
        result += format_int(static_cast<std::int64_t>(magnitude / 10u));
        result.push_back('.');
        result.push_back(static_cast<char>('0' + (magnitude % 10u)));
        return result;
    }

    // Returns false when a * b would overflow signed 64-bit integer range.
    bool checked_mul(std::int64_t a, std::int64_t b, std::int64_t& out_product)
    {
        if (a == 0 || b == 0) {
            out_product = 0;
            return true;
        }
        if (a > 0) {
            if (b > 0 && a > std::numeric_limits<std::int64_t>::max() / b) {
                return false;
            }
            if (b < 0 && b < std::numeric_limits<std::int64_t>::min() / a) {
                return false;
            }
        } else {
            if (b > 0 && a < std::numeric_limits<std::int64_t>::min() / b) {
                return false;
            }
            if (b < 0 && a < std::numeric_limits<std::int64_t>::max() / b) {
                return false;
            }
        }
        out_product = a * b;
        return true;
    }

    // Mirrors get_weapon_damage() in src/utility.cpp without mutating the object.
    // Returns false when a divisor is nonpositive or arithmetic would overflow.
    bool compute_weapon_damage_tenths(const WorldObjDef& item, std::int32_t& out_tenths)
    {
        if (item.values[3] == WT_BOW || item.values[3] == WT_CROSSBOW) {
            const std::int64_t total = static_cast<std::int64_t>(item.level / 3)
                + static_cast<std::int64_t>(item.values[0])
                + static_cast<std::int64_t>(item.values[2]);
            if (total < std::numeric_limits<std::int32_t>::min()
                || total > std::numeric_limits<std::int32_t>::max()) {
                return false;
            }
            out_tenths = static_cast<std::int32_t>(total);
            return true;
        }

        const std::int64_t bulk = item.values[2];
        const std::int64_t effective_weight = item.weight == 0 ? 1 : item.weight;
        const std::int64_t bulk_factor = bulk + 3;
        if (effective_weight <= 0 || bulk_factor <= 0) {
            return false;
        }
        if (bulk < std::numeric_limits<std::int32_t>::min() + 3) {
            return false;
        }

        std::int64_t ob_coef = item.values[0];
        std::int64_t parry_coef = item.values[1];
        const std::int64_t obj_level = item.level;

        switch (item.values[3]) {
        case 2:
            parry_coef += 8;
            ob_coef -= 5;
            break;
        case 3:
        case 4:
            parry_coef -= 2;
            break;
        case 6:
        case 7:
            parry_coef += 3;
            break;
        default:
            break;
        }

        if (parry_coef < -7) {
            parry_coef = parry_coef / 3 - 1;
        } else if (parry_coef < 0) {
            parry_coef = parry_coef / 2;
        }
        if (parry_coef > 5) {
            parry_coef = parry_coef * 2 - 5;
        }

        if (ob_coef < -7) {
            ob_coef = ob_coef / 2 - 1;
        } else if (ob_coef < 0) {
            ob_coef = ob_coef * 2 / 3;
        }
        if (ob_coef > 40) {
            ob_coef = 40;
        }

        const std::int64_t bulk_delta = bulk >= 3 ? (bulk - 3) : (3 - bulk);
        const std::int64_t term_a = 40 + obj_level - parry_coef;
        const std::int64_t term_b = 50 - ob_coef;
        std::int64_t dam_coef = 0;
        if (!checked_mul(term_a, term_b, dam_coef)
            || !checked_mul(dam_coef, 4, dam_coef)) {
            return false;
        }
        dam_coef /= 3;
        if (!checked_mul(dam_coef, 20 - bulk_delta, dam_coef)) {
            return false;
        }
        dam_coef /= 20;

        std::int64_t denom = 0;
        if (!checked_mul(effective_weight, bulk_factor, denom) || denom <= 0) {
            return false;
        }
        const std::int64_t str_speed = (2LL * 20LL * 2500000LL) / denom;
        if (str_speed <= 0) {
            return false;
        }
        constexpr std::int64_t NULL_SPEED_SQ_TERM = 1000000LL / (225LL * 225LL);
        const std::int64_t speed_denom = (1000000LL / str_speed) + NULL_SPEED_SQ_TERM;
        if (speed_denom <= 0) {
            return false;
        }
        const std::int64_t tmp = 1000000LL / speed_denom;
        if (tmp < 0) {
            return false;
        }
        // Matches utility.cpp do_squareroot() table interpolation (clamped safely before index 171).
        const std::int64_t scaled = tmp / 100;
        if (scaled >= 170 * 4) {
            return false;
        }
        const int index = static_cast<int>(scaled / 4);
        const int remainder = static_cast<int>(scaled % 4);
        const int sqrt_scaled = (4 - remainder) * class_catalog::square_root_coefficient(index)
            + remainder * class_catalog::square_root_coefficient(index + 1);
        const std::int64_t ene_regen = sqrt_scaled / 20;
        if (ene_regen <= 0) {
            return false;
        }

        if (!checked_mul(dam_coef / ene_regen, 3, dam_coef)) {
            return false;
        }
        if (dam_coef > 70) {
            std::int64_t bonus = 0;
            if (!checked_mul(dam_coef - 70, 3, bonus)) {
                return false;
            }
            dam_coef = 70 + bonus / 4;
        }
        if (dam_coef > 90) {
            std::int64_t bonus = 0;
            if (!checked_mul(dam_coef - 90, 3, bonus)) {
                return false;
            }
            dam_coef = 90 + bonus / 4;
        }
        if (dam_coef < std::numeric_limits<std::int32_t>::min()
            || dam_coef > std::numeric_limits<std::int32_t>::max()) {
            return false;
        }
        out_tenths = static_cast<std::int32_t>(dam_coef);
        return true;
    }

    // Mirrors armor_absorb() in src/utility.cpp using checked 64-bit arithmetic.
    bool compute_armor_absorb(const WorldObjDef& item, std::int32_t& out_absorb)
    {
        if (item.values[0] == -1) {
            out_absorb = 0;
            return true;
        }
        const std::uint32_t wear = static_cast<std::uint32_t>(item.wear);
        std::int64_t weight_divisor = 1;
        if ((wear & ITEM_WEAR_BODY) != 0) {
            weight_divisor = 3;
        } else if ((wear & ITEM_WEAR_ARMS) != 0 || (wear & ITEM_WEAR_LEGS) != 0) {
            weight_divisor = 2;
        }
        std::int64_t encumb_term = 0;
        if (!checked_mul(item.values[2], 6, encumb_term)) {
            return false;
        }
        const std::int64_t weight_term = static_cast<std::int64_t>(item.weight) / weight_divisor / 20;
        if ((weight_term > 0 && encumb_term > std::numeric_limits<std::int64_t>::max() - weight_term)
            || (weight_term < 0 && encumb_term < std::numeric_limits<std::int64_t>::min() - weight_term)) {
            return false;
        }
        const std::int64_t encumb_points = encumb_term + weight_term;
        std::int64_t points = static_cast<std::int64_t>(item.level) + encumb_points;
        if (encumb_points < 30) {
            std::int64_t curve = 0;
            if (!checked_mul(encumb_points, 60 - encumb_points, curve)) {
                return false;
            }
            curve /= 90;
            if ((curve > 0 && points > std::numeric_limits<std::int64_t>::max() - curve)
                || (curve < 0 && points < std::numeric_limits<std::int64_t>::min() - curve)) {
                return false;
            }
            points += curve;
        }
        if (item.values[2] != 0) {
            points += 3;
        }
        const std::int64_t penalty = static_cast<std::int64_t>(item.values[1]) * 9;
        std::int64_t absorb = points - penalty;
        if (absorb < 0) {
            absorb = 0;
        }
        if (absorb > 50) {
            absorb = 100 - 2500 / absorb;
        }
        if (absorb < std::numeric_limits<std::int32_t>::min()
            || absorb > std::numeric_limits<std::int32_t>::max()) {
            return false;
        }
        out_absorb = static_cast<std::int32_t>(absorb);
        return true;
    }

    void write_material_cell(std::ostream& out, std::int32_t material)
    {
        if (material >= 0 && static_cast<std::size_t>(material) < OBJECT_MATERIALS.size()) {
            out << "         <TD> " << OBJECT_MATERIALS[static_cast<std::size_t>(material)]
                << " </TD>\n";
        } else {
            out << "         <TD> <FONT COLOR=RED> " << format_int(material)
                << " </FONT> </TD>\n";
        }
    }

    void write_table_header(std::ostream& out, std::string_view title, std::int32_t item_type)
    {
        out << "\n"
               "<BR> <BR>\n"
               "<CENTER>\n"
               "<H2> "
            << title
            << " </H2>\n"
               "<TABLE BORDER=0 CELLPADDING=4 CELLSPACING=1>\n"
               "     <TR ALIGN=RIGHT>\n"
               "          <TH> Vnum </TH>\n"
               "          <TH ALIGN=LEFT> Item Name </TH>\n";

        switch (item_type) {
        case ITEM_LIGHT:
            out << "          <TH> Hours </TH>\n";
            break;
        case ITEM_WEAPON:
            out << "          <TH> OB </TH>\n"
                   "          <TH> PB </TH>\n"
                   "          <TH> Bulk </TH>\n"
                   "          <TH> Type </TH>\n"
                   "          <TH> Damage </TH>\n";
            break;
        case ITEM_ARMOR:
            out << "          <TH> Absorb % </TH>\n"
                   "          <TH> Min Abs. </TH>\n"
                   "          <TH> Skill Enc. </TH>\n"
                   "          <TH> DB </TH>\n";
            break;
        case ITEM_CONTAINER:
            out << "          <TH> Can Carry </TH>\n"
                   "          <TH> Key to Open</TH>\n";
            break;
        case ITEM_NOTE:
            out << "          <TH> Language </TH>\n";
            break;
        case ITEM_DRINKCON:
            out << "          <TH> Drink Units </TH>\n";
            break;
        case ITEM_FOOD:
            out << "          <TH> Hours Filled </TH>\n"
                   "          <TH ALIGN=LEFT> Notes </TH>\n";
            break;
        case ITEM_FOUNTAIN:
            out << "          <TH> Drink Units </TH>\n"
                   "          <TH ALIGN=LEFT> Notes </TH>\n";
            break;
        case ITEM_SHIELD:
            out << "          <TH> DB </TH>\n"
                   "          <TH> PB </TH>\n"
                   "          <TH> Skill Enc. </TH>\n"
                   "          <TH> Block % </TH>\n";
            break;
        case ITEM_LEVER:
            out << "          <TH> Room </TH>\n"
                   "          <TH> Direction </TH>\n";
            break;
        case ITEM_KEYRING:
            out << "          <TH> Can Carry </TH>\n";
            break;
        default:
            break;
        }

        out << "          <TH> Weight </TH>\n"
               "          <TH> Value </TH>\n"
               "          <TH> Level </TH>\n"
               "          <TH> Material </TH>\n"
               "          <TH ALIGN=LEFT> Affections </TH>\n"
               "     </TR>\n";
    }

    // Pre-validated display values computed once during classification and reused when writing
    // normal table rows.
    struct ValidatedRowData {
        std::size_t weapon_hit_index = 0; // Index into ATTACK_HIT_SINGULAR for ITEM_WEAPON.
        std::int32_t weapon_damage_tenths = 0; // Rounded tenths damage for ITEM_WEAPON.
        std::int32_t armor_absorb = 0; // Computed armor absorb value for ITEM_ARMOR.
    };

    // Validates that item can be rendered into a normal table row, filling out_data on success or
    // setting out_problem on failure. Single source of truth shared by classification and output.
    bool validate_for_row(
        const WorldObjDef& item, ValidatedRowData& out_data, std::string& out_problem)
    {
        if (item.type == ITEM_WEAPON) {
            const std::int32_t hit_index = weapon_hit_type(item.values[3]) - TYPE_HIT;
            if (hit_index < 0
                || static_cast<std::size_t>(hit_index) >= ATTACK_HIT_SINGULAR.size()) {
                out_problem = "weapon type " + format_int(item.values[3]) + " is not a weapon type";
                return false;
            }
            out_data.weapon_hit_index = static_cast<std::size_t>(hit_index);
            if (!compute_weapon_damage_tenths(item, out_data.weapon_damage_tenths)) {
                if (item.weight < 0) {
                    out_problem = "weapon weight " + format_int(item.weight) + " is not positive";
                } else {
                    out_problem = "weapon damage cannot be calculated";
                }
                return false;
            }
        } else if (item.type == ITEM_ARMOR) {
            if (!compute_armor_absorb(item, out_data.armor_absorb)) {
                out_problem = "armor absorb cannot be calculated";
                return false;
            }
        }
        for (const auto& affect : item.affects) {
            if (affect.modifier == 0
                || static_cast<std::size_t>(affect.location) == APPLY_TYPES.size()) {
                continue;
            }
            if (affect.location < 0
                || static_cast<std::size_t>(affect.location) > APPLY_TYPES.size()) {
                out_problem = "affect location " + format_int(affect.location) + " is not supported";
                return false;
            }
        }
        out_problem.clear();
        return true;
    }

    bool write_object_row(
        std::ostream& out, const WorldObjDef& item, const ValidatedRowData& row_data)
    {
        out << "     <TR ALIGN=RIGHT" << ((item.flags & ITEM_MAGIC) != 0 ? " BGCOLOR=33033" : "")
            << ">\n";
        out << "         <TD> " << format_int(item.number.value()) << " </TD>\n";
        out << "         <TD ALIGN=LEFT> " << item.short_description << " </TD>\n";

        switch (item.type) {
        case ITEM_LIGHT:
            if (item.values[2] == -1) {
                // Preserves legacy missing newline after Infinite light cell.
                out << "         <TD> Infinite </TD>";
            } else {
                out << "         <TD> " << format_int(item.values[2]) << " </TD>\n";
            }
            break;
        case ITEM_WEAPON: {
            assert(row_data.weapon_hit_index < ATTACK_HIT_SINGULAR.size()); // Validated by validate_for_row().
            out << "          <TD> " << format_int(item.values[0]) << " </TD>\n";
            out << "          <TD> " << format_int(item.values[1]) << " </TD>\n";
            out << "          <TD> " << format_int(item.values[2]) << " </TD>\n";
            out << "          <TD> " << ATTACK_HIT_SINGULAR[row_data.weapon_hit_index]
                << " </TD>\n";
            out << "          <TD> " << format_tenths(row_data.weapon_damage_tenths) << " </TD>\n";
            break;
        }
        case ITEM_ARMOR: {
            out << "         <TD> " << format_int(row_data.armor_absorb) << " </TD>\n";
            out << "         <TD> " << format_int(item.values[1]) << " </TD>\n";
            out << "         <TD> " << format_int(item.values[2]) << " </TD>\n";
            out << "         <TD> " << format_int(item.values[3]) << " </TD>\n";
            break;
        }
        case ITEM_CONTAINER:
            out << "         <TD> " << format_int(item.values[0]) << " </TD>\n";
            if (item.values[2] == -1 || item.values[2] == 0) {
                out << "         <TD> None </TD>\n";
            } else {
                out << "         <TD> " << format_int(item.values[2]) << " </TD>\n";
            }
            break;
        case ITEM_NOTE:
        case ITEM_DRINKCON:
        case ITEM_KEYRING:
            out << "         <TD> " << format_int(item.values[0]) << " </TD>\n";
            break;
        case ITEM_FOOD:
        case ITEM_FOUNTAIN:
            out << "         <TD> " << format_int(item.values[0]) << " </TD>\n";
            if (item.values[3] != 0) {
                out << "         <TD> Poisoned </TD>\n";
            } else {
                out << "         <TD> </TD>\n";
            }
            break;
        case ITEM_SHIELD:
            out << "         <TD> " << format_int(item.values[0]) << " </TD>\n";
            out << "         <TD> " << format_int(item.values[1]) << " </TD>\n";
            out << "         <TD> " << format_int(item.values[2]) << " </TD>\n";
            out << "         <TD> " << format_int(item.values[3]) << " </TD>\n";
            break;
        case ITEM_LEVER:
            out << "         <TD> " << format_int(item.values[0]) << " </TD>\n";
            if (item.values[1] >= 0
                && static_cast<std::size_t>(item.values[1]) < DIRECTIONS.size()) {
                out << "         <TD> " << DIRECTIONS[static_cast<std::size_t>(item.values[1])]
                    << " </TD>\n";
            } else {
                out << "         <TD> <FONT COLOR=RED> " << format_int(item.values[1])
                    << " </FONT> </TD>\n";
            }
            break;
        default:
            break;
        }

        out << "         <TD> " << format_int(item.weight) << " </TD>\n";
        out << "         <TD> " << format_int(item.cost) << " </TD>\n";
        out << "         <TD> " << format_int(item.level) << " </TD>\n";
        write_material_cell(out, item.material);

        out << "          <TD ALIGN=LEFT>";
        std::size_t found = 0;
        for (const auto& affect : item.affects) {
            if (affect.modifier == 0) {
                continue;
            }
            if (static_cast<std::size_t>(affect.location) == APPLY_TYPES.size()) {
                // Legacy apply_types[40] is the "\n" sentinel and is skipped silently.
                continue;
            }
            assert(affect.location >= 0
                && static_cast<std::size_t>(affect.location) < APPLY_TYPES.size()); // Validated by validate_for_row().
            out << (found > 0 ? "," : "") << ' ' << format_signed_int(affect.modifier) << ' '
                << APPLY_TYPES[static_cast<std::size_t>(affect.location)];
            ++found;
        }
        out << " </TD>\n";
        out << "     </TR>\n";
        return static_cast<bool>(out);
    }

    bool write_skin_row(std::ostream& out, const WorldObjDef& skin, const WorldObjDef& parent)
    {
        out << "     <TR ALIGN=RIGHT" << ((skin.flags & ITEM_MAGIC) != 0 ? " BGCOLOR=33033" : "")
            << ">\n";
        out << "         <TD> " << format_int(skin.number.value()) << " </TD>\n";
        out << "         <TD ALIGN=LEFT> " << SKIN_INDENT << skin.short_description << " <I>(#"
            << format_int(parent.number.value()) << ")</I> </TD>\n";
        for (int cell = type_cell_count(skin.type); cell > 0; --cell) {
            out << "         <TD> </TD>\n";
        }
        out << "         <TD> </TD>\n";
        out << "         <TD> " << format_int(skin.cost) << " </TD>\n";
        out << "         <TD> </TD>\n";
        write_material_cell(out, skin.material);
        out << "          <TD ALIGN=LEFT> </TD>\n";
        out << "     </TR>\n";
        return static_cast<bool>(out);
    }

    struct ProblemRow {
        std::size_t parent_index; // Index of the problem parent in objects.
        int is_skin; // 0 for parent, 1 for skin.
        std::size_t object_index; // Index of the row's object in objects.
        std::string text; // Human-readable reason.

        bool operator<(const ProblemRow& other) const
        {
            return std::tie(parent_index, is_skin, object_index)
                < std::tie(other.parent_index, other.is_skin, other.object_index);
        }
    };

} // namespace

outcome::Outcome<CatalogSelection, CatalogFailure> select_tables(std::string_view keywords)
{
    using Result = outcome::Outcome<CatalogSelection, CatalogFailure>;

    std::array<bool, TOP_TYPE_COUNT> top_named { };
    std::array<bool, WEAPON_KIND_COUNT> kind_named { };
    std::array<bool, HANDED_COUNT> handed_named { };
    std::array<bool, ARMOR_SLOT_COUNT> armor_named { };

    std::size_t matches = 0;
    bool select_all = false;
    std::string_view rest = keywords;
    for (;;) {
        const std::string word = next_keyword(rest);
        if (word.empty()) {
            break;
        }
        if (word == "all") {
            select_all = true;
            break;
        }
        for (std::size_t top = 0; top < TOP_TYPE_COUNT; ++top) {
            if (TOP_TYPES[top].keyword == word) {
                top_named[top] = true;
                ++matches;
            }
            if (TOP_TYPES[top].item_type == ITEM_WEAPON) {
                for (std::size_t kind = 0; kind < WEAPON_KIND_COUNT; ++kind) {
                    for (const auto candidate : WEAPON_KINDS[kind].keywords) {
                        if (!candidate.empty() && candidate == word) {
                            kind_named[kind] = true;
                            ++matches;
                        }
                    }
                    for (std::size_t hand = 0; hand < HANDED_COUNT; ++hand) {
                        for (const auto candidate : HANDED_KEYWORDS[hand]) {
                            if (candidate == word) {
                                handed_named[hand] = true;
                                ++matches;
                            }
                        }
                    }
                }
            } else if (TOP_TYPES[top].item_type == ITEM_ARMOR) {
                for (std::size_t slot = 0; slot < ARMOR_SLOT_COUNT; ++slot) {
                    if (ARMOR_SLOTS[slot].keyword == word) {
                        armor_named[slot] = true;
                        ++matches;
                    }
                }
            }
        }
    }

    if (matches == 0 && !select_all) {
        return Result::failure({ CatalogError::INVALID_SELECTION, std::nullopt });
    }

    CatalogSelection selection;
    selection.matches = matches;
    if (select_all) {
        selection.keys.reserve(LEAF_TABLE_COUNT);
        for (std::size_t key = 0; key < LEAF_TABLE_COUNT; ++key) {
            selection.keys.push_back(key);
        }
        return Result::success(std::move(selection));
    }

    const bool any_top_named = std::any_of(top_named.begin(), top_named.end(),
        [](bool flag) { return flag; });
    const bool any_kind_named = std::any_of(kind_named.begin(), kind_named.end(),
        [](bool flag) { return flag; });
    const bool any_handed_named = std::any_of(handed_named.begin(), handed_named.end(),
        [](bool flag) { return flag; });
    const bool any_armor_named = std::any_of(armor_named.begin(), armor_named.end(),
        [](bool flag) { return flag; });

    const bool weapon_below = any_kind_named || any_handed_named;
    const bool armor_below = any_armor_named;
    const bool any_top_below = weapon_below || armor_below;

    auto top_taken = [&](std::size_t index) -> bool {
        if (any_top_named) {
            return top_named[index];
        }
        if (any_top_below) {
            if (TOP_TYPES[index].item_type == ITEM_WEAPON) {
                return weapon_below;
            }
            if (TOP_TYPES[index].item_type == ITEM_ARMOR) {
                return armor_below;
            }
            return false;
        }
        return true;
    };

    auto kind_taken = [&](std::size_t kind) -> bool {
        if (any_kind_named) {
            return kind_named[kind];
        }
        if (any_handed_named) {
            return true;
        }
        return true;
    };

    auto hand_taken = [&](std::size_t hand) -> bool {
        if (any_handed_named) {
            return handed_named[hand];
        }
        return true;
    };

    auto armor_taken = [&](std::size_t slot) -> bool {
        if (any_armor_named) {
            return armor_named[slot];
        }
        return true;
    };

    std::size_t leaf_index = 0;
    for (std::size_t top = 0; top < TOP_TYPE_COUNT; ++top) {
        const bool include_top = top_taken(top);
        if (TOP_TYPES[top].item_type == ITEM_WEAPON) {
            for (std::size_t kind = 0; kind < WEAPON_KIND_COUNT; ++kind) {
                const bool include_kind = include_top && kind_taken(kind);
                for (std::size_t hand = 0; hand < HANDED_COUNT; ++hand) {
                    if (include_kind && hand_taken(hand)) {
                        selection.keys.push_back(leaf_index);
                    }
                    ++leaf_index;
                }
            }
        } else if (TOP_TYPES[top].item_type == ITEM_ARMOR) {
            for (std::size_t slot = 0; slot < ARMOR_SLOT_COUNT; ++slot) {
                if (include_top && armor_taken(slot)) {
                    selection.keys.push_back(leaf_index);
                }
                ++leaf_index;
            }
        } else {
            if (include_top) {
                selection.keys.push_back(leaf_index);
            }
            ++leaf_index;
        }
    }

    return Result::success(std::move(selection));
}

outcome::Outcome<CatalogReport, CatalogFailure> render_objects(
    const std::vector<persistence_dto::WorldObjDef>& objects,
    const CatalogSelection& selection, std::ostream& destination, CatalogProgress* progress)
{
    using Result = outcome::Outcome<CatalogReport, CatalogFailure>;

    for (std::size_t index = 0; index < selection.keys.size(); ++index) {
        const std::size_t key = selection.keys[index];
        if (key >= LEAF_TABLE_COUNT) {
            return Result::failure({ CatalogError::INVALID_SELECTION, std::nullopt });
        }
        if (index > 0 && key <= selection.keys[index - 1]) {
            return Result::failure({ CatalogError::INVALID_SELECTION, std::nullopt });
        }
    }
    if (!destination) {
        return Result::failure({ CatalogError::OUTPUT_FAILED, std::nullopt });
    }

    // Track which parent categories / weapon kinds are included by selection.keys.
    bool weapon_selected = false;
    bool armor_selected = false;
    std::array<bool, WEAPON_KIND_COUNT> weapon_kind_selected { };
    for (const std::size_t key : selection.keys) {
        const auto& leaf = LEAF_TABLES[key];
        if (leaf.item_type == ITEM_WEAPON) {
            weapon_selected = true;
            if (leaf.weapon_kind >= 0
                && static_cast<std::size_t>(leaf.weapon_kind) < WEAPON_KIND_COUNT) {
                weapon_kind_selected[static_cast<std::size_t>(leaf.weapon_kind)] = true;
            }
        } else if (leaf.item_type == ITEM_ARMOR) {
            armor_selected = true;
        }
    }

    // Group skins by resolved parent index in one pass.
    std::unordered_map<std::size_t, std::vector<std::size_t>> skins_by_parent;
    for (std::size_t index = 0; index < objects.size(); ++index) {
        const auto& item = objects[index];
        if (is_skin(item)) {
            const int base_index = resolve_object_index(objects, item.skin_base);
            if (base_index >= 0) {
                skins_by_parent[static_cast<std::size_t>(base_index)].push_back(index);
            }
        }
    }

    std::vector<std::vector<std::size_t>> tables(selection.keys.size());
    std::vector<ValidatedRowData> row_data(objects.size());
    std::vector<ProblemRow> problems;

    for (std::size_t index = 0; index < objects.size(); ++index) {
        const auto& item = objects[index];
        std::string problem;
        if (item.type == ITEM_WEAPON && !is_skin(item) && weapon_selected) {
            const int kind = weapon_kind_of(item);
            if (!weapon_type_ok(item.values[3])) {
                problem = "weapon type " + format_int(item.values[3]) + " is not a weapon type";
            } else if ((item.values[2] < 0 || item.values[2] > 10) && kind >= 0
                && weapon_kind_selected[static_cast<std::size_t>(kind)]) {
                problem = "bulk " + format_int(item.values[2])
                    + " fits no one- or two-handed table";
            }
        } else if (item.type == ITEM_ARMOR && !is_skin(item) && armor_selected
            && !matches_any_armor_slot(item)) {
            problem = "wear flags " + format_int(item.wear) + " fit no armor table";
        }

        if (!problem.empty() && !is_gizmo(item)) {
            problems.push_back({ index, 0, index, std::move(problem) });
            const auto skin_it = skins_by_parent.find(index);
            if (skin_it != skins_by_parent.end()) {
                for (const std::size_t skin_index : skin_it->second) {
                    if (!is_gizmo(objects[skin_index])) {
                        problems.push_back({ index, 1, skin_index,
                            "skin of " + format_int(item.number.value()) });
                    }
                }
            }
            continue;
        }

        if (is_gizmo(item) || is_skin(item)) {
            continue;
        }
        std::vector<std::size_t> matched_slots;
        for (std::size_t slot = 0; slot < selection.keys.size(); ++slot) {
            if (matches_leaf(LEAF_TABLES[selection.keys[slot]], item)) {
                matched_slots.push_back(slot);
            }
        }
        if (matched_slots.empty()) {
            continue;
        }
        // Route odd weapon weights/damage, armor overflow, and unsupported affect locations to
        // Problem Objects instead of aborting the whole catalogue.
        std::string render_problem;
        if (!validate_for_row(item, row_data[index], render_problem)) {
            problems.push_back({ index, 0, index, std::move(render_problem) });
            const auto skin_it = skins_by_parent.find(index);
            if (skin_it != skins_by_parent.end()) {
                for (const std::size_t skin_index : skin_it->second) {
                    if (!is_gizmo(objects[skin_index])) {
                        problems.push_back({ index, 1, skin_index,
                            "skin of " + format_int(item.number.value()) });
                    }
                }
            }
            continue;
        }
        for (const std::size_t slot : matched_slots) {
            tables[slot].push_back(index);
        }
    }

    // Sort each table stably by descending level, matching build_output() insertion order.
    for (auto& rows : tables) {
        std::stable_sort(rows.begin(), rows.end(), [&](std::size_t left, std::size_t right) {
            return objects[left].level > objects[right].level;
        });
    }

    destination << HTML_HEADER;
    if (!destination) {
        return Result::failure({ CatalogError::OUTPUT_FAILED, std::nullopt });
    }

    CatalogReport report;
    for (std::size_t slot = 0; slot < selection.keys.size(); ++slot) {
        const auto& rows = tables[slot];
        if (rows.empty()) {
            continue;
        }
        const auto& leaf = LEAF_TABLES[selection.keys[slot]];
        if (progress != nullptr) {
            progress->begin_table(leaf.title);
        }
        write_table_header(destination, leaf.title, leaf.item_type);
        if (!destination) {
            return Result::failure({ CatalogError::OUTPUT_FAILED, std::nullopt });
        }

        std::size_t position = 0;
        for (const std::size_t parent_index : rows) {
            const auto& parent = objects[parent_index];
            if (!write_object_row(destination, parent, row_data[parent_index])) {
                return Result::failure({ CatalogError::OUTPUT_FAILED, std::nullopt });
            }
            ++position;
            if (progress != nullptr) {
                progress->row(parent.number, position);
            }

            const auto skin_it = skins_by_parent.find(parent_index);
            if (skin_it == skins_by_parent.end()) {
                continue;
            }
            for (const std::size_t skin_index : skin_it->second) {
                const auto& skin = objects[skin_index];
                if (is_gizmo(skin)) {
                    continue;
                }
                if (!write_skin_row(destination, skin, parent)) {
                    return Result::failure({ CatalogError::OUTPUT_FAILED, std::nullopt });
                }
                ++position;
                if (progress != nullptr) {
                    progress->row(skin.number, position);
                }
            }
        }

        destination << "</TABLE>\n</CENTER>\n";
        if (!destination) {
            return Result::failure({ CatalogError::OUTPUT_FAILED, std::nullopt });
        }
        if (progress != nullptr) {
            progress->end_table(leaf.title, position);
        }
        ++report.tables;
        report.entries += position;
    }

    if (!problems.empty()) {
        std::sort(problems.begin(), problems.end());
        destination << "\n"
                       "<BR> <BR>\n"
                       "<CENTER>\n"
                       "<H2> Problem Objects </H2>\n"
                       "<TABLE BORDER=0 CELLPADDING=4 CELLSPACING=1>\n"
                       "     <TR ALIGN=RIGHT>\n"
                       "          <TH> Vnum </TH>\n"
                       "          <TH ALIGN=LEFT> Item Name </TH>\n"
                       "          <TH ALIGN=LEFT> Problem </TH>\n"
                       "     </TR>\n";
        for (const auto& problem : problems) {
            const auto& item = objects[problem.object_index];
            destination << "     <TR ALIGN=RIGHT>\n"
                           "         <TD> "
                        << format_int(item.number.value())
                        << " </TD>\n"
                           "         <TD ALIGN=LEFT> "
                        << (problem.is_skin != 0 ? SKIN_INDENT : "") << item.short_description
                        << " </TD>\n"
                           "         <TD ALIGN=LEFT> <FONT COLOR=RED> "
                        << problem.text
                        << " </FONT> </TD>\n"
                           "     </TR>\n";
            if (problem.is_skin == 0) {
                report.problems.push_back(item.number);
            }
        }
        destination << "</TABLE>\n"
                       "</CENTER>\n";
        if (!destination) {
            return Result::failure({ CatalogError::OUTPUT_FAILED, std::nullopt });
        }
    }

    destination << HTML_FOOTER;
    if (!destination) {
        return Result::failure({ CatalogError::OUTPUT_FAILED, std::nullopt });
    }
    return Result::success(std::move(report));
}

} // namespace rots::catalog_exporters
