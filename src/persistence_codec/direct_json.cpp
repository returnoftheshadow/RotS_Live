#include "direct_json.h"
#include "character_names.h"
#include "rots/persistence_codec/identity.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace rots::persistence_codec::detail {
using namespace persistence_dto;
namespace {
    constexpr std::int32_t END_RECORD = -17;

    inline bool byte_range(std::int32_t number) noexcept
    {
        return number >= 0 && number <= 255;
    }

    inline bool signed_byte(std::int32_t number) noexcept
    {
        return number >= -128 && number <= 127;
    }

    inline bool short_range(std::int32_t number) noexcept
    {
        return number >= -32768 && number <= 32767;
    }

    inline bool int32_range(std::int64_t number) noexcept
    {
        return number >= INT32_MIN && number <= INT32_MAX;
    }

    inline bool valid_wire_string(std::string_view text) noexcept
    {
        return text.find('\0') == std::string_view::npos;
    }

    inline bool is_ws(char ch) noexcept
    {
        return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r';
    }

    inline bool is_digit(char ch) noexcept
    {
        return ch >= '0' && ch <= '9';
    }

    inline char hex_digit(unsigned int value) noexcept
    {
        return static_cast<char>(value < 10 ? ('0' + value) : ('a' + (value - 10)));
    }

    inline bool parse_hex_digit(char ch, unsigned int& out_nibble) noexcept
    {
        if (ch >= '0' && ch <= '9') {
            out_nibble = static_cast<unsigned int>(ch - '0');
            return true;
        }
        if (ch >= 'a' && ch <= 'f') {
            out_nibble = 10u + static_cast<unsigned int>(ch - 'a');
            return true;
        }
        if (ch >= 'A' && ch <= 'F') {
            out_nibble = 10u + static_cast<unsigned int>(ch - 'A');
            return true;
        }
        return false;
    }

    inline std::int64_t to_signed_mask(bit_flags::BitFlags bits) noexcept
    {
        std::int64_t value = bits;
        if (value > INT32_MAX) {
            value -= 4294967296LL;
        }
        return value;
    }

    template <std::size_t Count>
    inline bool find_flag_mask(
        std::string_view name, const Flag (&table)[Count], std::uint32_t& out_mask) noexcept
    {
        for (const auto& entry : table) {
            if (entry.name == name) {
                out_mask = entry.mask;
                return true;
            }
        }
        return false;
    }

    template <std::size_t Count>
    inline bool valid_flags(
        const std::vector<std::string>& names, const Flag (&table)[Count], std::uint32_t& out_mask)
    {
        std::uint32_t mask = 0;
        for (const auto& name : names) {
            std::uint32_t bit = 0;
            if (!find_flag_mask(name, table, bit)) {
                return false;
            }
            mask |= bit;
        }
        out_mask = mask;
        return true;
    }

    inline bool known_color_key(std::string_view key) noexcept
    {
        for (const auto entry : COLOR_KEYS) {
            if (entry == key) {
                return true;
            }
        }
        return false;
    }

    const std::vector<std::size_t>& sorted_skill_slots()
    {
        static const std::vector<std::size_t> slots = []() {
            std::vector<std::size_t> list;
            list.reserve(std::size(SKILLS));
            for (std::size_t slot = 0; slot < std::size(SKILLS); ++slot) {
                if (slot != UNNAMED_SKILL_SLOT) {
                    list.push_back(slot);
                }
            }
            std::sort(list.begin(), list.end(), [](std::size_t left, std::size_t right) {
                return SKILLS[left] < SKILLS[right];
            });
            return list;
        }();
        return slots;
    }

    inline bool lookup_skill_slot(std::string_view name, std::size_t& out_slot) noexcept
    {
        const auto& slots = sorted_skill_slots();
        const auto pos = std::lower_bound(slots.begin(), slots.end(), name,
            [](std::size_t slot, std::string_view target) { return SKILLS[slot] < target; });
        if (pos != slots.end() && SKILLS[*pos] == name) {
            out_slot = *pos;
            return true;
        }
        constexpr std::string_view prefix = "skill_";
        if (name.size() > prefix.size() && name.substr(0, prefix.size()) == prefix) {
            std::size_t parsed = 0;
            const auto tail = name.substr(prefix.size());
            const auto res = std::from_chars(tail.data(), tail.data() + tail.size(), parsed);
            if (res.ec == std::errc() && res.ptr == tail.data() + tail.size()
                && parsed >= std::size(SKILLS) && parsed < 256) {
                out_slot = parsed;
                return true;
            }
        }
        return false;
    }

    // Minimal zero-DOM streaming JSON writer using std::to_chars and pre-reserved output.
    struct JsonWriter {
        std::string& out;

        void raw(char ch) { out.push_back(ch); }

        void raw(std::string_view text) { out.append(text.data(), text.size()); }

        void key(std::string_view name)
        {
            raw('"');
            raw(name);
            lit("\":");
        }

        template <std::size_t N>
        void lit(const char (&text)[N]) { out.append(text, N - 1); }

        void quoted(std::string_view text)
        {
            out.push_back('"');
            const char* const data = text.data();
            const std::size_t size = text.size();
            std::size_t clean_start = 0;
            for (std::size_t i = 0; i < size; ++i) {
                const char ch = data[i];
                if (ch != '"' && ch != '\\' && static_cast<unsigned char>(ch) >= 0x20) {
                    continue;
                }
                if (i > clean_start) {
                    out.append(data + clean_start, i - clean_start);
                }
                switch (ch) {
                case '\\':
                    out.append("\\\\", 2);
                    break;
                case '"':
                    out.append("\\\"", 2);
                    break;
                case '\b':
                    out.append("\\b", 2);
                    break;
                case '\f':
                    out.append("\\f", 2);
                    break;
                case '\n':
                    out.append("\\n", 2);
                    break;
                case '\r':
                    out.append("\\r", 2);
                    break;
                case '\t':
                    out.append("\\t", 2);
                    break;
                default: {
                    const auto byte = static_cast<unsigned char>(ch);
                    const char esc[6] = { '\\', 'u', '0', '0', hex_digit((byte >> 4) & 0x0fu),
                        hex_digit(byte & 0x0fu) };
                    out.append(esc, 6);
                    break;
                }
                }
                clean_start = i + 1;
            }
            if (size > clean_start) {
                out.append(data + clean_start, size - clean_start);
            }
            out.push_back('"');
        }

        template <class Integer>
        void integer(Integer value)
        {
            static constexpr char digit_pairs[] = "00010203040506070809"
                                                  "10111213141516171819"
                                                  "20212223242526272829"
                                                  "30313233343536373839"
                                                  "40414243444546474849"
                                                  "50515253545556575859"
                                                  "60616263646566676869"
                                                  "70717273747576777879"
                                                  "80818283848586878889"
                                                  "90919293949596979899";
            std::uint64_t magnitude = 0;
            bool negative = false;
            if constexpr (std::is_signed_v<Integer>) {
                if (value < 0) {
                    negative = true;
                    magnitude = static_cast<std::uint64_t>(0)
                        - static_cast<std::uint64_t>(value);
                } else {
                    magnitude = static_cast<std::uint64_t>(value);
                }
            } else {
                magnitude = static_cast<std::uint64_t>(value);
            }
            if (magnitude < 10u) {
                if (negative) {
                    out.push_back('-');
                }
                out.push_back(static_cast<char>('0' + magnitude));
                return;
            }
            char buffer[24];
            char* ptr = buffer + sizeof(buffer);
            while (magnitude >= 100u) {
                const auto index = static_cast<std::size_t>((magnitude % 100u) * 2u);
                magnitude /= 100u;
                ptr -= 2;
                ptr[0] = digit_pairs[index];
                ptr[1] = digit_pairs[index + 1];
            }
            if (magnitude >= 10u) {
                const auto index = static_cast<std::size_t>(magnitude * 2u);
                ptr -= 2;
                ptr[0] = digit_pairs[index];
                ptr[1] = digit_pairs[index + 1];
            } else {
                *--ptr = static_cast<char>('0' + magnitude);
            }
            if (negative) {
                *--ptr = '-';
            }
            out.append(ptr, static_cast<std::size_t>((buffer + sizeof(buffer)) - ptr));
        }

        void boolean(bool value)
        {
            if (value) {
                out.append("true", 4);
            } else {
                out.append("false", 5);
            }
        }

        [[nodiscard]] bool player_ref(const PlayerReference& ref)
        {
            if (const auto* historical = std::get_if<std::int64_t>(&ref)) {
                if (*historical >= 0 || !int32_range(*historical)) {
                    return false;
                }
                integer(*historical);
                return true;
            }
            integer(std::get<domain_ids::PersistentId>(ref).value());
            return true;
        }

        void string_list(const std::vector<std::string>& values)
        {
            raw('[');
            for (std::size_t i = 0; i < values.size(); ++i) {
                if (i != 0) {
                    raw(',');
                }
                quoted(values[i]);
            }
            raw(']');
        }
    };

    [[nodiscard]] bool write_object(JsonWriter& w, const ObjectRecord& item, bool inventory_limits)
    {
        if (item.affects.size() != 2 || item.enchants.size() > 4) {
            return false;
        }
        if (inventory_limits) {
            if (item.prototype.value() == END_RECORD || !short_range(item.wear_position)) {
                return false;
            }
            for (std::int32_t v : item.values) {
                if (!short_range(v)) {
                    return false;
                }
            }
        }
        // Key order: affects, bitvector, enchants, extra_flags, item_number, loaded_by, timer,
        // values, version, wear_pos, weight.
        w.lit("{\"affects\":[");
        for (std::size_t i = 0; i < 2; ++i) {
            const auto& aff = item.affects[i];
            if (!byte_range(aff.location)) {
                return false;
            }
            if (i != 0) {
                w.raw(',');
            }
            w.lit("{\"location\":");
            w.integer(aff.location);
            w.lit(",\"modifier\":");
            w.integer(aff.modifier);
            w.raw('}');
        }
        w.lit("],\"bitvector\":");
        w.integer(to_signed_mask(item.bitvector));
        w.lit(",\"enchants\":[");
        constexpr std::string_view alignments[] = { "neutral", "good", "evil" };
        for (std::size_t i = 0; i < item.enchants.size(); ++i) {
            const auto& ench = item.enchants[i];
            if (!short_range(ench.amount) || ench.type != 1 || ench.alignment < 0
                || ench.alignment > 2) {
                return false;
            }
            if (i != 0) {
                w.raw(',');
            }
            w.lit("{\"align\":\"");
            w.raw(alignments[ench.alignment]);
            w.lit("\",\"amount\":");
            w.integer(ench.amount);
            w.lit(",\"type\":\"ob\"}");
        }
        w.lit("],\"extra_flags\":");
        w.integer(to_signed_mask(item.extra_flags));
        w.lit(",\"item_number\":");
        w.integer(item.prototype.value());
        w.lit(",\"loaded_by\":");
        if (!w.player_ref(item.loaded_by)) {
            return false;
        }
        w.lit(",\"timer\":");
        w.integer(item.timer);
        w.lit(",\"values\":[");
        for (std::size_t i = 0; i < item.values.size(); ++i) {
            if (i != 0) {
                w.raw(',');
            }
            w.integer(item.values[i]);
        }
        w.lit("],\"version\":");
        w.integer(item.version);
        w.lit(",\"wear_pos\":");
        w.integer(item.wear_position);
        w.lit(",\"weight\":");
        w.integer(item.weight);
        w.raw('}');
        return true;
    }

    [[nodiscard]] bool write_abilities(JsonWriter& w, const CharacterRecord::Abilities& ab)
    {
        if (!signed_byte(ab.strength) || !signed_byte(ab.learning) || !signed_byte(ab.intelligence)
            || !signed_byte(ab.will) || !signed_byte(ab.dexterity) || !signed_byte(ab.constitution)
            || !short_range(ab.mana) || !short_range(ab.move)) {
            return false;
        }
        // Key order: con, dex, hit, intel, lea, mana, move, str, wil.
        w.lit("{\"con\":");
        w.integer(ab.constitution);
        w.lit(",\"dex\":");
        w.integer(ab.dexterity);
        w.lit(",\"hit\":");
        w.integer(ab.hit);
        w.lit(",\"intel\":");
        w.integer(ab.intelligence);
        w.lit(",\"lea\":");
        w.integer(ab.learning);
        w.lit(",\"mana\":");
        w.integer(ab.mana);
        w.lit(",\"move\":");
        w.integer(ab.move);
        w.lit(",\"str\":");
        w.integer(ab.strength);
        w.lit(",\"wil\":");
        w.integer(ab.will);
        w.raw('}');
        return true;
    }

    [[nodiscard]] bool write_color_value(JsonWriter& w, const ColorValue& color)
    {
        if (color.mode == "default") {
            w.lit("{\"mode\":\"default\"}");
            return true;
        }
        if (color.mode == "ansi16") {
            if (color.value < 0 || color.value > 14) {
                return false;
            }
            w.lit("{\"mode\":\"ansi16\",\"value\":");
            w.integer(color.value);
            w.raw('}');
            return true;
        }
        if (color.mode == "truecolor") {
            if (color.red < 0 || color.red > 255 || color.green < 0 || color.green > 255
                || color.blue < 0 || color.blue > 255 || color.value < 0 || color.value > 14) {
                return false;
            }
            // Key order: b, g, mode, r, value.
            w.lit("{\"b\":");
            w.integer(color.blue);
            w.lit(",\"g\":");
            w.integer(color.green);
            w.lit(",\"mode\":\"truecolor\",\"r\":");
            w.integer(color.red);
            w.lit(",\"value\":");
            w.integer(color.value);
            w.raw('}');
            return true;
        }
        return false;
    }

    // Minimal zero-DOM streaming JSON reader for canonical/known-schema documents.
    struct DirectReader {
        const char* data;
        std::size_t size;
        std::size_t pos;

        void skip_ws() noexcept
        {
            while (pos < size && is_ws(data[pos])) {
                ++pos;
            }
        }

        [[nodiscard]] bool consume(char expected) noexcept
        {
            if (pos >= size || data[pos] != expected) {
                return false;
            }
            ++pos;
            return true;
        }

        [[nodiscard]] bool parse_string_view_fast(std::string_view& out_view) noexcept
        {
            if (pos >= size || data[pos] != '"') {
                return false;
            }
            const std::size_t start = pos + 1;
            std::size_t scan = start;
            while (scan < size) {
                const char ch = data[scan];
                if (ch == '"') {
                    out_view = std::string_view(data + start, scan - start);
                    pos = scan + 1;
                    return true;
                }
                if (ch == '\\' || static_cast<unsigned char>(ch) < 0x20) {
                    return false;
                }
                ++scan;
            }
            return false;
        }

        [[nodiscard]] bool parse_string(std::string& out)
        {
            if (pos >= size || data[pos] != '"') {
                return false;
            }
            ++pos;
            const std::size_t start = pos;
            std::size_t scan = pos;
            while (scan < size) {
                const char ch = data[scan];
                if (ch == '"') {
                    out.assign(data + start, scan - start);
                    pos = scan + 1;
                    return true;
                }
                if (ch == '\\' || static_cast<unsigned char>(ch) < 0x20) {
                    break;
                }
                ++scan;
            }
            if (scan >= size) {
                return false;
            }
            out.clear();
            out.reserve((scan - start) + 16);
            out.assign(data + start, scan - start);
            pos = scan;
            while (pos < size) {
                const char ch = data[pos++];
                if (ch == '"') {
                    return out.find('\0') == std::string::npos;
                }
                if (ch == '\\') {
                    if (pos >= size) {
                        return false;
                    }
                    const char esc = data[pos++];
                    switch (esc) {
                    case '"':
                    case '\\':
                    case '/':
                        out.push_back(esc);
                        break;
                    case 'b':
                        out.push_back('\b');
                        break;
                    case 'f':
                        out.push_back('\f');
                        break;
                    case 'n':
                        out.push_back('\n');
                        break;
                    case 'r':
                        out.push_back('\r');
                        break;
                    case 't':
                        out.push_back('\t');
                        break;
                    case 'u': {
                        if (pos + 4 > size) {
                            return false;
                        }
                        unsigned int code = 0;
                        for (int k = 0; k < 4; ++k) {
                            unsigned int nibble = 0;
                            if (!parse_hex_digit(data[pos + k], nibble)) {
                                return false;
                            }
                            code = (code << 4) | nibble;
                        }
                        pos += 4;
                        if (code == 0 || code > 0x7fu) {
                            return false;
                        }
                        out.push_back(static_cast<char>(code));
                        break;
                    }
                    default:
                        return false;
                    }
                } else {
                    if (static_cast<unsigned char>(ch) < 0x20) {
                        return false;
                    }
                    out.push_back(ch);
                }
            }
            return false;
        }

        [[nodiscard]] bool parse_bool(bool& out_value) noexcept
        {
            if (pos + 4 <= size && std::string_view(data + pos, 4) == "true") {
                pos += 4;
                out_value = true;
                return true;
            }
            if (pos + 5 <= size && std::string_view(data + pos, 5) == "false") {
                pos += 5;
                out_value = false;
                return true;
            }
            return false;
        }

        template <class Integer>
        [[nodiscard]] bool parse_integer(Integer& out_value) noexcept
        {
            static_assert(sizeof(Integer) >= 4, "fast decimal parser assumes >= 32-bit integer");
            if (pos >= size) {
                return false;
            }
            const std::size_t start = pos;
            const bool negative = (data[pos] == '-');
            if (negative) {
                if constexpr (std::is_unsigned_v<Integer>) {
                    return false;
                }
                ++pos;
            }
            const std::size_t digit_start = pos;
            if (pos >= size || !is_digit(data[pos])) {
                return false;
            }
            std::uint64_t acc = 0;
            while (pos < size && is_digit(data[pos])) {
                acc = acc * 10u + static_cast<std::uint64_t>(data[pos] - '0');
                ++pos;
            }
            const std::size_t digits = pos - digit_start;
            if (digits > 1 && data[digit_start] == '0') {
                return false;
            }
            if (digits <= 9) {
                if constexpr (std::is_signed_v<Integer>) {
                    out_value = negative ? static_cast<Integer>(-static_cast<std::int64_t>(acc))
                                         : static_cast<Integer>(acc);
                } else {
                    out_value = static_cast<Integer>(acc);
                }
                return true;
            }
            Integer parsed = 0;
            const auto res = std::from_chars(data + start, data + pos, parsed);
            if (res.ec != std::errc() || res.ptr != data + pos) {
                return false;
            }
            out_value = parsed;
            return true;
        }

        [[nodiscard]] bool parse_int32_from_int64(std::int64_t& out_value) noexcept
        {
            return parse_integer(out_value) && int32_range(out_value);
        }

        [[nodiscard]] bool parse_mask(bit_flags::BitFlags& out_bits) noexcept
        {
            std::int64_t value = 0;
            if (!parse_int32_from_int64(value)) {
                return false;
            }
            out_bits = static_cast<std::uint32_t>(value);
            return true;
        }

        [[nodiscard]] bool parse_player_ref(PlayerReference& out_ref) noexcept
        {
            if (pos >= size) {
                return false;
            }
            if (data[pos] == '-') {
                std::int64_t historical = 0;
                if (!parse_int32_from_int64(historical)) {
                    return false;
                }
                out_ref.emplace<std::int64_t>(historical);
                return true;
            }
            std::uint64_t identity = 0;
            if (!parse_integer(identity)) {
                return false;
            }
            out_ref.emplace<domain_ids::PersistentId>(identity);
            return true;
        }

        template <class MemberFn>
        [[nodiscard]] bool parse_object(MemberFn&& on_member)
        {
            skip_ws();
            if (!consume('{')) {
                return false;
            }
            bool first = true;
            while (true) {
                skip_ws();
                if (consume('}')) {
                    return true;
                }
                if (!first) {
                    if (!consume(',')) {
                        return false;
                    }
                    skip_ws();
                }
                std::string_view key_view;
                if (!parse_string_view_fast(key_view)) {
                    return false;
                }
                skip_ws();
                if (!consume(':')) {
                    return false;
                }
                skip_ws();
                if (!on_member(key_view)) {
                    return false;
                }
                first = false;
            }
        }

        template <class ElementFn>
        [[nodiscard]] bool parse_array(ElementFn&& on_element)
        {
            skip_ws();
            if (!consume('[')) {
                return false;
            }
            bool first = true;
            while (true) {
                skip_ws();
                if (consume(']')) {
                    return true;
                }
                if (!first) {
                    if (!consume(',')) {
                        return false;
                    }
                    skip_ws();
                }
                if (!on_element()) {
                    return false;
                }
                first = false;
            }
        }
    };

    inline bool mark_seen(std::uint32_t& seen, std::uint32_t bit) noexcept
    {
        if ((seen & bit) != 0) {
            return false;
        }
        seen |= bit;
        return true;
    }

    [[nodiscard]] bool read_string_flag_array(
        DirectReader& r, std::vector<std::string>& out_values, const Flag* table, std::size_t count,
        std::uint32_t& out_mask)
    {
        out_values.clear();
        std::uint32_t mask = 0;
        if (!r.parse_array([&]() -> bool {
                std::string_view name;
                if (!r.parse_string_view_fast(name)) {
                    return false;
                }
                std::uint32_t bit = 0;
                bool found = false;
                for (std::size_t i = 0; i < count; ++i) {
                    if (table[i].name == name) {
                        bit = table[i].mask;
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    return false;
                }
                mask |= bit;
                out_values.emplace_back(name);
                return true;
            })) {
            return false;
        }
        out_mask = mask;
        return true;
    }

    [[nodiscard]] bool read_object(DirectReader& r, ObjectRecord& out_item, bool inventory_limits)
    {
        r.skip_ws();
        const std::size_t elem_start = r.pos;
        std::uint32_t seen = 0;
        out_item.enchants.clear();
        out_item.version = 0;
        const bool ok = r.parse_object([&](std::string_view key) -> bool {
            if (key == "values") {
                if (!mark_seen(seen, 1u << 0)) {
                    return false;
                }
                std::size_t idx = 0;
                return r.parse_array([&]() -> bool {
                    if (idx >= out_item.values.size()) {
                        return false;
                    }
                    return r.parse_integer(out_item.values[idx++]);
                }) && idx == out_item.values.size();
            }
            if (key == "item_number") {
                std::int32_t v = 0;
                if (!mark_seen(seen, 1u << 1) || !r.parse_integer(v)) {
                    return false;
                }
                out_item.prototype = domain_ids::ObjVnum { v };
                return true;
            }
            if (key == "weight") {
                return mark_seen(seen, 1u << 2) && r.parse_integer(out_item.weight);
            }
            if (key == "timer") {
                return mark_seen(seen, 1u << 3) && r.parse_integer(out_item.timer);
            }
            if (key == "wear_pos") {
                return mark_seen(seen, 1u << 4) && r.parse_integer(out_item.wear_position);
            }
            if (key == "loaded_by") {
                return mark_seen(seen, 1u << 5) && r.parse_player_ref(out_item.loaded_by);
            }
            if (key == "version") {
                return mark_seen(seen, 1u << 6) && r.parse_integer(out_item.version);
            }
            if (key == "extra_flags") {
                return mark_seen(seen, 1u << 7) && r.parse_mask(out_item.extra_flags);
            }
            if (key == "bitvector") {
                return mark_seen(seen, 1u << 8) && r.parse_mask(out_item.bitvector);
            }
            if (key == "enchants") {
                if (!mark_seen(seen, 1u << 9)) {
                    return false;
                }
                return r.parse_array([&]() -> bool {
                    r.skip_ws();
                    const std::size_t es = r.pos;
                    std::uint32_t eseen = 0;
                    ObjectRecord::Enchantment ench;
                    std::string_view type_val;
                    std::string_view align_val;
                    const bool eok = r.parse_object([&](std::string_view ek) -> bool {
                        if (ek == "type") {
                            return mark_seen(eseen, 1u << 0) && r.parse_string_view_fast(type_val)
                                && type_val == "ob";
                        }
                        if (ek == "align") {
                            return mark_seen(eseen, 1u << 1)
                                && r.parse_string_view_fast(align_val);
                        }
                        if (ek == "amount") {
                            return mark_seen(eseen, 1u << 2) && r.parse_integer(ench.amount);
                        }
                        return false;
                    });
                    if (!eok || eseen != 0x7u || !short_range(ench.amount)) {
                        return false;
                    }
                    if (align_val == "neutral") {
                        ench.alignment = 0;
                    } else if (align_val == "good") {
                        ench.alignment = 1;
                    } else if (align_val == "evil") {
                        ench.alignment = 2;
                    } else {
                        return false;
                    }
                    ench.type = 1;
                    ench.source_element.assign(r.data + es, r.pos - es);
                    out_item.enchants.push_back(std::move(ench));
                    return out_item.enchants.size() <= 4;
                });
            }
            if (key == "affects") {
                if (!mark_seen(seen, 1u << 10)) {
                    return false;
                }
                out_item.affects.resize(2);
                std::size_t idx = 0;
                return r.parse_array([&]() -> bool {
                    if (idx >= 2) {
                        return false;
                    }
                    r.skip_ws();
                    const std::size_t as = r.pos;
                    auto& aff = out_item.affects[idx++];
                    std::uint32_t aseen = 0;
                    const bool aok = r.parse_object([&](std::string_view ak) -> bool {
                        if (ak == "location") {
                            return mark_seen(aseen, 1u << 0) && r.parse_integer(aff.location)
                                && byte_range(aff.location);
                        }
                        if (ak == "modifier") {
                            return mark_seen(aseen, 1u << 1) && r.parse_integer(aff.modifier);
                        }
                        return false;
                    });
                    if (!aok || aseen != 0x3u) {
                        return false;
                    }
                    aff.source_element.assign(r.data + as, r.pos - as);
                    return true;
                }) && idx == 2;
            }
            return false;
        });
        constexpr std::uint32_t required = (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4)
            | (1u << 5) | (1u << 7) | (1u << 8) | (1u << 10);
        if (!ok || (seen & required) != required) {
            return false;
        }
        if (inventory_limits) {
            if (out_item.prototype.value() == END_RECORD || !short_range(out_item.wear_position)) {
                return false;
            }
            for (std::int32_t v : out_item.values) {
                if (!short_range(v)) {
                    return false;
                }
            }
        }
        out_item.source_element.assign(r.data + elem_start, r.pos - elem_start);
        return true;
    }

    [[nodiscard]] bool read_abilities(DirectReader& r, CharacterRecord::Abilities& ab) noexcept
    {
        std::uint32_t seen = 0;
        const bool ok = r.parse_object([&](std::string_view key) -> bool {
            if (key == "str") {
                return mark_seen(seen, 1u << 0) && r.parse_integer(ab.strength)
                    && signed_byte(ab.strength);
            }
            if (key == "lea") {
                return mark_seen(seen, 1u << 1) && r.parse_integer(ab.learning)
                    && signed_byte(ab.learning);
            }
            if (key == "intel") {
                return mark_seen(seen, 1u << 2) && r.parse_integer(ab.intelligence)
                    && signed_byte(ab.intelligence);
            }
            if (key == "wil") {
                return mark_seen(seen, 1u << 3) && r.parse_integer(ab.will)
                    && signed_byte(ab.will);
            }
            if (key == "dex") {
                return mark_seen(seen, 1u << 4) && r.parse_integer(ab.dexterity)
                    && signed_byte(ab.dexterity);
            }
            if (key == "con") {
                return mark_seen(seen, 1u << 5) && r.parse_integer(ab.constitution)
                    && signed_byte(ab.constitution);
            }
            if (key == "hit") {
                return mark_seen(seen, 1u << 6) && r.parse_integer(ab.hit);
            }
            if (key == "mana") {
                return mark_seen(seen, 1u << 7) && r.parse_integer(ab.mana)
                    && short_range(ab.mana);
            }
            if (key == "move") {
                return mark_seen(seen, 1u << 8) && r.parse_integer(ab.move)
                    && short_range(ab.move);
            }
            return false;
        });
        return ok && seen == 0x1ffu;
    }

    [[nodiscard]] bool read_color_value(DirectReader& r, ColorValue& out)
    {
        std::uint32_t seen = 0;
        std::string_view mode;
        const bool ok = r.parse_object([&](std::string_view key) -> bool {
            if (key == "mode") {
                return mark_seen(seen, 1u << 0) && r.parse_string_view_fast(mode);
            }
            if (key == "value") {
                return mark_seen(seen, 1u << 1) && r.parse_integer(out.value);
            }
            if (key == "r") {
                return mark_seen(seen, 1u << 2) && r.parse_integer(out.red);
            }
            if (key == "g") {
                return mark_seen(seen, 1u << 3) && r.parse_integer(out.green);
            }
            if (key == "b") {
                return mark_seen(seen, 1u << 4) && r.parse_integer(out.blue);
            }
            return false;
        });
        if (!ok || (seen & 1u) == 0) {
            return false;
        }
        out.mode.assign(mode);
        if (mode == "default") {
            return seen == 1u;
        }
        if (mode == "ansi16") {
            return seen == 0x3u && out.value >= 0 && out.value <= 14;
        }
        if (mode == "truecolor") {
            return seen == 0x1fu && byte_range(out.red) && byte_range(out.green)
                && byte_range(out.blue) && out.value >= 0 && out.value <= 14;
        }
        return false;
    }
} // namespace

bool direct_encode(const CharacterRecord& record, std::string& out)
{
    if (record.schema_version != 1 || !valid_character_name(record.name)
        || record.name.size() > 12 || record.title.size() >= 80 || record.description.size() >= 512
        || !valid_wire_string(record.name) || !valid_wire_string(record.title)
        || !valid_wire_string(record.description)) {
        return false;
    }
    if (!byte_range(record.race) || !byte_range(record.sex) || !byte_range(record.bodytype)
        || !byte_range(record.language) || !byte_range(record.level) || !byte_range(record.rerolls)
        || !byte_range(record.freeze_level) || !short_range(record.hometown)
        || !int32_range(record.birth) || !int32_range(record.last_logon)
        || !int32_range(record.will_teach) || !int32_range(record.color_mask)
        || record.tactics < 1 || record.tactics > 5 || record.shooting < 1 || record.shooting > 3
        || record.casting < 1 || record.casting > 3 || record.specialization < 0
        || record.specialization >= 20 || record.points.bodypart_hit.size() != 11
        || record.professions.size() != 4 || record.talks.size() != 3 || record.skills.size() != 256
        || record.skills[UNNAMED_SKILL_SLOT] != 0 || record.affects.size() > 32) {
        return false;
    }
    for (std::int32_t hp : record.points.bodypart_hit) {
        if (!byte_range(hp)) {
            return false;
        }
    }
    const auto& pts = record.points;
    if (!short_range(pts.offense) || !short_range(pts.damage) || !short_range(pts.energy_regen)
        || !short_range(pts.parry) || !short_range(pts.dodge) || !short_range(pts.encumbrance)
        || !short_range(pts.willpower) || !short_range(pts.spell_pen)
        || !short_range(pts.spell_power)) {
        return false;
    }

    std::uint32_t unused_mask = 0;
    std::uint32_t saved_affected_mask = 0;
    if (!valid_flags(record.player_flags, PLAYER_FLAGS, unused_mask)
        || !valid_flags(record.preference_flags, PREFERENCE_FLAGS, unused_mask)
        || !valid_flags(record.affected_flags, AFFECTED_FLAGS, saved_affected_mask)
        || !valid_flags(record.hide_flags, HIDE_FLAGS, unused_mask)) {
        return false;
    }

    std::uint32_t combined_affected_mask = 0;
    for (const auto& aff : record.affects) {
        std::uint32_t aff_mask = 0;
        if (!byte_range(aff.time_phase) || !byte_range(aff.type) || !short_range(aff.modifier)
            || !short_range(aff.location) || !short_range(aff.counter)
            || !valid_flags(aff.flags, AFFECTED_FLAGS, aff_mask)) {
            return false;
        }
        combined_affected_mask |= aff_mask;
    }
    if (combined_affected_mask != saved_affected_mask) {
        return false;
    }

    out.clear();
    out.reserve(record.source_json.empty() ? 4096u : (record.source_json.size() + 64u));
    JsonWriter w { out };

    // Root keys (sorted): abilities, affects, character_name, color_mask, [colors], conditions,
    // description, flags, identity, perception, points, professions, progression, schema_version,
    // skills, state, talks, timers, title.
    w.lit("{\"abilities\":{\"rolled\":");
    if (!write_abilities(w, record.rolled_abilities)) {
        return false;
    }
    w.lit(",\"temporary\":");
    if (!write_abilities(w, record.temporary_abilities)) {
        return false;
    }
    w.lit("},\"affects\":[");
    for (std::size_t i = 0; i < record.affects.size(); ++i) {
        const auto& aff = record.affects[i];
        if (i != 0) {
            w.raw(',');
        }
        w.lit("{\"counter\":");
        w.integer(aff.counter);
        w.lit(",\"duration\":");
        w.integer(aff.duration);
        w.lit(",\"effect_modifier\":");
        w.integer(aff.effect_modifier);
        w.lit(",\"flags\":");
        w.string_list(aff.flags);
        w.lit(",\"location\":");
        w.integer(aff.location);
        w.lit(",\"modifier\":");
        w.integer(aff.modifier);
        w.lit(",\"time_phase\":");
        w.integer(aff.time_phase);
        w.lit(",\"type\":");
        w.integer(aff.type);
        w.raw('}');
    }
    w.lit("],\"character_name\":");
    w.quoted(record.name);
    w.lit(",\"color_mask\":");
    w.integer(record.color_mask);

    if (!record.colors.empty()) {
        w.lit(",\"colors\":{");
        bool first_color = true;
        for (const auto& [slot_key, color_setting] : record.colors) {
            if (!known_color_key(slot_key)) {
                return false;
            }
            if (!first_color) {
                w.raw(',');
            }
            first_color = false;
            w.key(slot_key);
            w.lit("{\"background\":");
            if (!write_color_value(w, color_setting.background)) {
                return false;
            }
            w.lit(",\"foreground\":");
            if (!write_color_value(w, color_setting.foreground)) {
                return false;
            }
            w.raw('}');
        }
        w.raw('}');
    }

    w.lit(",\"conditions\":{\"drunk\":");
    w.integer(record.drunk);
    w.lit(",\"full\":");
    w.integer(record.full);
    w.lit(",\"thirst\":");
    w.integer(record.thirst);
    w.lit("},\"description\":");
    w.quoted(record.description);
    w.lit(",\"flags\":{\"affected\":");
    w.string_list(record.affected_flags);
    w.lit(",\"hide\":");
    w.string_list(record.hide_flags);
    w.lit(",\"player\":");
    w.string_list(record.player_flags);
    w.lit(",\"preferences\":");
    w.string_list(record.preference_flags);
    w.lit("},\"identity\":{\"bodytype\":");
    w.integer(record.bodytype);
    w.lit(",\"height\":");
    w.integer(record.height);
    w.lit(",\"hometown\":");
    w.integer(record.hometown);
    w.lit(",\"idnum\":");
    w.integer(record.persistent_id.value());
    w.lit(",\"language\":");
    w.integer(record.language);
    w.lit(",\"race\":");
    w.integer(record.race);
    w.lit(",\"sex\":");
    w.integer(record.sex);
    w.lit(",\"weight\":");
    w.integer(record.weight);
    w.lit("},\"perception\":{\"current\":");
    w.integer(record.perception);
    w.lit(",\"raw\":");
    w.integer(record.raw_perception);
    w.lit("},\"points\":{\"bodypart_hit\":[");
    for (std::size_t i = 0; i < 11; ++i) {
        if (i != 0) {
            w.raw(',');
        }
        w.integer(record.points.bodypart_hit[i]);
    }
    w.lit("],\"damage\":");
    w.integer(pts.damage);
    w.lit(",\"dodge\":");
    w.integer(pts.dodge);
    w.lit(",\"encumbrance\":");
    w.integer(pts.encumbrance);
    w.lit(",\"energy_regen\":");
    w.integer(pts.energy_regen);
    w.lit(",\"experience\":");
    w.integer(pts.experience);
    w.lit(",\"gold\":");
    w.integer(pts.gold);
    w.lit(",\"health_regen\":");
    w.integer(pts.health_regen);
    w.lit(",\"mana_regen\":");
    w.integer(pts.mana_regen);
    w.lit(",\"move_regen\":");
    w.integer(pts.move_regen);
    w.lit(",\"ob\":");
    w.integer(pts.offense);
    w.lit(",\"parry\":");
    w.integer(pts.parry);
    w.lit(",\"spell_pen\":");
    w.integer(pts.spell_pen);
    w.lit(",\"spell_power\":");
    w.integer(pts.spell_power);
    w.lit(",\"spirit\":");
    w.integer(pts.spirit);
    w.lit(",\"willpower\":");
    w.integer(pts.willpower);

    w.lit("},\"professions\":{");
    constexpr std::string_view prof_keys[4] = { "mage", "mystic", "ranger", "warrior" };
    for (std::size_t i = 0; i < 4; ++i) {
        const auto& prof = record.professions[i];
        if (!int32_range(prof.experience)
            || (prof.points != 0 && prof.coeff != 0 && prof.points != prof.coeff)) {
            return false;
        }
        if (i != 0) {
            w.raw(',');
        }
        w.key(prof_keys[i]);
        w.lit("{\"coeff\":");
        w.integer(prof.coeff);
        w.lit(",\"experience\":");
        w.integer(prof.experience);
        w.lit(",\"level\":");
        w.integer(prof.level);
        w.lit(",\"points\":");
        w.integer(prof.points);
        w.raw('}');
    }

    w.lit("},\"progression\":{\"alignment\":");
    w.integer(record.alignment);
    w.lit(",\"level\":");
    w.integer(record.level);
    w.lit(",\"max_mini_level\":");
    w.integer(record.max_mini_level);
    w.lit(",\"mini_level\":");
    w.integer(record.mini_level);
    w.lit(",\"rerolls\":");
    w.integer(record.rerolls);
    w.lit(",\"spells_to_learn\":");
    w.integer(record.spells_to_learn);
    w.lit("},\"schema_version\":1,\"skills\":{");

    // Emit nonzero skills in strict ASCII sorted key order.
    bool first_skill = true;
    for (std::size_t slot : sorted_skill_slots()) {
        const std::int32_t val = record.skills[slot];
        if (val == 0) {
            continue;
        }
        if (!byte_range(val)) {
            return false;
        }
        if (!first_skill) {
            w.raw(',');
        }
        first_skill = false;
        w.key(SKILLS[slot]);
        w.integer(val);
    }
    // High slots (>= std::size(SKILLS)) are named "skill_167".."skill_255".
    // Verify none are out of range and collect them sorted (note: "skill_167".."skill_255" may
    // interleave with "skill_130".."skill_155", so fall back if any slot >= std::size(SKILLS) is set).
    for (std::size_t slot = std::size(SKILLS); slot < 256; ++slot) {
        if (record.skills[slot] != 0) {
            return false;
        }
    }

    w.lit("},\"state\":{\"casting\":");
    w.integer(record.casting);
    w.lit(",\"freeze_level\":");
    w.integer(record.freeze_level);
    w.lit(",\"leg_encumbrance\":");
    w.integer(record.leg_encumbrance);
    w.lit(",\"load_room\":");
    w.integer(record.load_room.value());
    w.lit(",\"morale\":");
    w.integer(record.morale);
    w.lit(",\"owner\":");
    if (!w.player_ref(record.owner)) {
        return false;
    }
    w.lit(",\"rp_flag\":");
    w.integer(record.rp_flag);
    w.lit(",\"shooting\":");
    w.integer(record.shooting);
    w.lit(",\"specialization\":");
    w.integer(record.specialization);
    w.lit(",\"tactics\":");
    w.integer(record.tactics);
    w.lit(",\"two_handed\":");
    w.boolean(record.two_handed);
    w.lit(",\"will_teach\":");
    w.integer(record.will_teach);
    w.lit(",\"wimp_level\":");
    w.integer(record.wimp_level);

    w.lit("},\"talks\":{");
    bool first_talk = true;
    for (std::size_t i = 0; i < 3; ++i) {
        const std::int32_t val = record.talks[i];
        if (val == 0) {
            continue;
        }
        if (!byte_range(val)) {
            return false;
        }
        if (!first_talk) {
            w.raw(',');
        }
        first_talk = false;
        w.key(SKILLS[FIRST_LANGUAGE_SLOT + i]);
        w.integer(val);
    }

    w.lit("},\"timers\":{\"birth\":");
    w.integer(record.birth);
    w.lit(",\"last_logon\":");
    w.integer(record.last_logon);
    w.lit(",\"played_seconds\":");
    w.integer(record.played_seconds);
    w.lit(",\"retired_on\":");
    w.integer(record.retired_on);
    w.lit("},\"title\":");
    w.quoted(record.title);
    w.lit("}\n");
    return true;
}

bool direct_encode(const InventoryBundleRecord& record, std::string& out)
{
    if ((record.schema_version != 1 && record.schema_version != 2)
        || record.board_points.size() != 22 || !int32_range(record.saved_at)) {
        return false;
    }
    for (std::int32_t pt : record.board_points) {
        if (!short_range(pt)) {
            return false;
        }
    }
    for (std::size_t i = 0; i < 3; ++i) {
        if (!short_range(record.spare[i])) {
            return false;
        }
    }

    out.clear();
    out.reserve(record.source_json.empty()
            ? (512u + record.objects.size() * 240u + record.aliases.size() * 64u
                  + record.followers.size() * 512u)
            : (record.source_json.size() + 64u));
    JsonWriter w { out };

    // Root keys (sorted): aliases, board_points, followers, objects, rent, version.
    w.lit("{\"aliases\":[");
    for (std::size_t i = 0; i < record.aliases.size(); ++i) {
        const auto& alias = record.aliases[i];
        if (alias.keyword.empty() || alias.keyword.size() > 19 || alias.command.empty()
            || alias.command.size() >= static_cast<std::size_t>(INT32_MAX)
            || !valid_wire_string(alias.keyword) || !valid_wire_string(alias.command)) {
            return false;
        }
        if (i != 0) {
            w.raw(',');
        }
        w.lit("{\"command\":");
        w.quoted(alias.command);
        w.lit(",\"keyword\":");
        w.quoted(alias.keyword);
        w.raw('}');
    }

    w.lit("],\"board_points\":[");
    for (std::size_t i = 0; i < 22; ++i) {
        if (i != 0) {
            w.raw(',');
        }
        w.integer(record.board_points[i]);
    }

    w.lit("],\"followers\":[");
    for (std::size_t i = 0; i < record.followers.size(); ++i) {
        const auto& fol = record.followers[i];
        if (fol.prototype.value() == END_RECORD) {
            return false;
        }
        if (i != 0) {
            w.raw(',');
        }
        // Key order: exp, flag_config, fol_vnum, mount_vnum, objects, spare1, spare2, wimpy.
        w.lit("{\"exp\":");
        w.integer(fol.experience);
        w.lit(",\"flag_config\":");
        w.integer(fol.flag_config);
        w.lit(",\"fol_vnum\":");
        w.integer(fol.prototype.value());
        w.lit(",\"mount_vnum\":");
        w.integer(fol.mount.value());
        w.lit(",\"objects\":[");
        for (std::size_t j = 0; j < fol.objects.size(); ++j) {
            if (j != 0) {
                w.raw(',');
            }
            if (!write_object(w, fol.objects[j], true)) {
                return false;
            }
        }
        w.lit("],\"spare1\":");
        w.integer(fol.spare1);
        w.lit(",\"spare2\":");
        w.integer(fol.spare2);
        w.lit(",\"wimpy\":");
        w.integer(fol.wimpy);
        w.raw('}');
    }

    w.lit("],\"objects\":[");
    for (std::size_t i = 0; i < record.objects.size(); ++i) {
        if (i != 0) {
            w.raw(',');
        }
        if (!write_object(w, record.objects[i], true)) {
            return false;
        }
    }

    // Rent keys (sorted): gold, net_cost_per_hour, nitems, rentcode, spare0..7, time.
    w.lit("],\"rent\":{\"gold\":");
    w.integer(record.gold);
    w.lit(",\"net_cost_per_hour\":");
    w.integer(record.net_cost_per_hour);
    w.lit(",\"nitems\":");
    w.integer(record.item_count);
    w.lit(",\"rentcode\":");
    w.integer(record.rent_code);
    constexpr std::string_view spare_keys[] = { ",\"spare0\":", ",\"spare1\":", ",\"spare2\":",
        ",\"spare3\":", ",\"spare4\":", ",\"spare5\":", ",\"spare6\":", ",\"spare7\":" };
    for (std::size_t i = 0; i < 8; ++i) {
        w.raw(spare_keys[i]);
        w.integer(record.spare[i]);
    }
    w.lit(",\"time\":");
    w.integer(record.saved_at);
    w.lit("},\"version\":");
    w.integer(record.schema_version);
    w.lit("}\n");
    return true;
}

bool direct_encode(const BankVaultRecord& record, std::string& out)
{
    if (record.schema_version != 1 || record.coins < 0 || !int32_range(record.coins)) {
        return false;
    }
    out.clear();
    out.reserve(record.source_json.empty() ? (128u + record.slots.size() * 320u)
                                           : (record.source_json.size() + 64u));
    JsonWriter w { out };
    w.lit("{\"coins\":");
    w.integer(record.coins);
    w.lit(",\"slots\":[");
    for (std::size_t i = 0; i < record.slots.size(); ++i) {
        const auto& slot = record.slots[i];
        if (slot.deposited < 0 || !int32_range(slot.deposited) || slot.objects.empty()
            || slot.objects.front().wear_position != 0) {
            return false;
        }
        for (std::size_t j = 1; j < slot.objects.size(); ++j) {
            const auto depth = slot.objects[j].wear_position;
            if (depth < 1 || depth - 1 > slot.objects[j - 1].wear_position) {
                return false;
            }
        }
        if (i != 0) {
            w.raw(',');
        }
        w.lit("{\"deposited\":");
        w.integer(slot.deposited);
        w.lit(",\"objects\":[");
        for (std::size_t j = 0; j < slot.objects.size(); ++j) {
            if (j != 0) {
                w.raw(',');
            }
            if (!write_object(w, slot.objects[j], false)) {
                return false;
            }
        }
        w.lit("]}");
    }
    w.lit("],\"version\":1}\n");
    return true;
}

bool direct_encode(const ExploitHistory& record, std::string& out)
{
    if (record.schema_version != 1) {
        return false;
    }
    out.clear();
    out.reserve(record.source_json.empty() ? (64u + record.entries.size() * 140u)
                                           : (record.source_json.size() + 64u));
    JsonWriter w { out };
    w.lit("{\"records\":[");
    for (std::size_t i = 0; i < record.entries.size(); ++i) {
        const auto& entry = record.entries[i];
        if (entry.time_text.size() > 29 || entry.victim_name.size() > 29
            || !valid_wire_string(entry.time_text) || !valid_wire_string(entry.victim_name)) {
            return false;
        }
        if (i != 0) {
            w.raw(',');
        }
        w.lit("{\"chtime\":");
        w.quoted(entry.time_text);
        w.lit(",\"int_param\":");
        w.integer(entry.detail);
        w.lit(",\"killer_level\":");
        w.integer(entry.killer_level);
        w.lit(",\"type\":");
        w.integer(entry.type);
        w.lit(",\"victim_id\":");
        if (!w.player_ref(entry.victim)) {
            return false;
        }
        w.lit(",\"victim_level\":");
        w.integer(entry.victim_level);
        w.lit(",\"victim_name\":");
        w.quoted(entry.victim_name);
        w.raw('}');
    }
    w.lit("],\"version\":1}\n");
    return true;
}

bool same_canonical_with_int_edits(std::string_view source, std::string_view canonical) noexcept
{
    const auto parse_canonical_int32
        = [](const char* data, std::size_t size, std::size_t& io_pos) noexcept -> bool {
        if (io_pos >= size) {
            return false;
        }
        const std::size_t start = io_pos;
        if (data[io_pos] == '-') {
            ++io_pos;
        }
        const std::size_t digit_start = io_pos;
        if (io_pos >= size || !is_digit(data[io_pos])) {
            return false;
        }
        while (io_pos < size && is_digit(data[io_pos])) {
            ++io_pos;
        }
        const std::size_t digits = io_pos - digit_start;
        if (digits > 1 && data[digit_start] == '0') {
            return false;
        }
        if (io_pos >= size || (data[io_pos] != ',' && data[io_pos] != '}')) {
            return false;
        }
        std::int32_t parsed = 0;
        const auto res = std::from_chars(data + start, data + io_pos, parsed);
        return res.ec == std::errc() && res.ptr == data + io_pos;
    };

    // Every key listed below accepts the full signed int32_t range in character.cpp/objects.cpp
    // (never add a key with tighter schema bounds such as tactics/shooting/casting/align/coins).
    const auto is_mutable_int32_key = [](std::string_view key) noexcept -> bool {
        return key == "gold" || key == "experience" || key == "played_seconds"
            || key == "last_logon" || key == "time" || key == "duration" || key == "hit"
            || key == "weight" || key == "timer" || key == "net_cost_per_hour" || key == "nitems"
            || key == "mini_level" || key == "max_mini_level" || key == "spirit"
            || key == "mana_regen" || key == "health_regen" || key == "move_regen"
            || key == "drunk" || key == "full" || key == "thirst" || key == "wimp_level"
            || key == "spells_to_learn" || key == "alignment" || key == "retired_on";
    };

    const char* const s = source.data();
    const char* const c = canonical.data();
    const std::size_t sn = source.size();
    const std::size_t cn = canonical.size();
    std::size_t si = 0;
    std::size_t ci = 0;

    bool in_string = false;
    while (si < sn && ci < cn) {
        if (s[si] == c[ci]) {
            if (c[ci] == '"') {
                in_string = !in_string;
            } else if (in_string && c[ci] == '\\' && si + 1 < sn && ci + 1 < cn
                && s[si + 1] == c[ci + 1]) {
                si += 2;
                ci += 2;
                continue;
            }
            ++si;
            ++ci;
            continue;
        }
        if (in_string) {
            return false;
        }
        // Walk back inside the matching prefix to confirm we are at the value right after `":`.
        std::size_t back = ci;
        while (back > 0 && (is_digit(c[back - 1]) || c[back - 1] == '-')) {
            --back;
        }
        const std::size_t matched_digits = ci - back;
        if (matched_digits > si || back < 3 || c[back - 1] != ':' || c[back - 2] != '"') {
            return false;
        }
        const std::size_t key_end = back - 2;
        std::size_t key_start = key_end;
        while (key_start > 0 && c[key_start - 1] != '"') {
            --key_start;
        }
        if (key_start == 0) {
            return false;
        }
        const std::string_view key(c + key_start, key_end - key_start);
        if (!is_mutable_int32_key(key)) {
            return false;
        }
        std::size_t ns = si - matched_digits;
        std::size_t nc = back;
        if (!parse_canonical_int32(s, sn, ns) || !parse_canonical_int32(c, cn, nc)) {
            return false;
        }
        si = ns;
        ci = nc;
    }
    return si == sn && ci == cn;
}

bool try_direct_decode(std::string_view input, CharacterRecord& out_record)
{
    DirectReader r { input.data(), input.size(), 0 };
    std::uint32_t root_seen = 0;
    std::uint32_t saved_aff_mask = 0;
    std::uint32_t unused_mask = 0;
    std::uint32_t combined_aff_mask = 0;
    out_record = CharacterRecord { };

    const bool ok = r.parse_object([&](std::string_view key) -> bool {
        if (key == "schema_version") {
            return mark_seen(root_seen, 1u << 0) && r.parse_integer(out_record.schema_version)
                && out_record.schema_version == 1;
        }
        if (key == "character_name") {
            return mark_seen(root_seen, 1u << 1) && r.parse_string(out_record.name)
                && valid_character_name(out_record.name) && out_record.name.size() <= 12;
        }
        if (key == "title") {
            return mark_seen(root_seen, 1u << 2) && r.parse_string(out_record.title)
                && out_record.title.size() < 80;
        }
        if (key == "description") {
            return mark_seen(root_seen, 1u << 3) && r.parse_string(out_record.description)
                && out_record.description.size() < 512;
        }
        if (key == "identity") {
            std::uint32_t seen = 0;
            return mark_seen(root_seen, 1u << 4)
                && r.parse_object([&](std::string_view k) -> bool {
                       if (k == "idnum") {
                           std::uint64_t id = 0;
                           if (!mark_seen(seen, 1u << 0) || !r.parse_integer(id)) {
                               return false;
                           }
                           out_record.persistent_id = domain_ids::PersistentId { id };
                           return true;
                       }
                       if (k == "race") {
                           return mark_seen(seen, 1u << 1) && r.parse_integer(out_record.race)
                               && byte_range(out_record.race);
                       }
                       if (k == "sex") {
                           return mark_seen(seen, 1u << 2) && r.parse_integer(out_record.sex)
                               && byte_range(out_record.sex);
                       }
                       if (k == "bodytype") {
                           return mark_seen(seen, 1u << 3) && r.parse_integer(out_record.bodytype)
                               && byte_range(out_record.bodytype);
                       }
                       if (k == "language") {
                           return mark_seen(seen, 1u << 4) && r.parse_integer(out_record.language)
                               && byte_range(out_record.language);
                       }
                       if (k == "hometown") {
                           return mark_seen(seen, 1u << 5) && r.parse_integer(out_record.hometown)
                               && short_range(out_record.hometown);
                       }
                       if (k == "weight") {
                           return mark_seen(seen, 1u << 6) && r.parse_integer(out_record.weight);
                       }
                       if (k == "height") {
                           return mark_seen(seen, 1u << 7) && r.parse_integer(out_record.height);
                       }
                       return false;
                   })
                && seen == 0xffu;
        }
        if (key == "progression") {
            std::uint32_t seen = 0;
            return mark_seen(root_seen, 1u << 5)
                && r.parse_object([&](std::string_view k) -> bool {
                       if (k == "level") {
                           return mark_seen(seen, 1u << 0) && r.parse_integer(out_record.level)
                               && byte_range(out_record.level);
                       }
                       if (k == "alignment") {
                           return mark_seen(seen, 1u << 1)
                               && r.parse_integer(out_record.alignment);
                       }
                       if (k == "mini_level") {
                           return mark_seen(seen, 1u << 2)
                               && r.parse_integer(out_record.mini_level);
                       }
                       if (k == "max_mini_level") {
                           return mark_seen(seen, 1u << 3)
                               && r.parse_integer(out_record.max_mini_level);
                       }
                       if (k == "spells_to_learn") {
                           return mark_seen(seen, 1u << 4)
                               && r.parse_integer(out_record.spells_to_learn);
                       }
                       if (k == "rerolls") {
                           return mark_seen(seen, 1u << 5) && r.parse_integer(out_record.rerolls)
                               && byte_range(out_record.rerolls);
                       }
                       return false;
                   })
                && seen == 0x3fu;
        }
        if (key == "conditions") {
            std::uint32_t seen = 0;
            return mark_seen(root_seen, 1u << 6)
                && r.parse_object([&](std::string_view k) -> bool {
                       if (k == "drunk") {
                           return mark_seen(seen, 1u << 0) && r.parse_integer(out_record.drunk);
                       }
                       if (k == "full") {
                           return mark_seen(seen, 1u << 1) && r.parse_integer(out_record.full);
                       }
                       if (k == "thirst") {
                           return mark_seen(seen, 1u << 2) && r.parse_integer(out_record.thirst);
                       }
                       return false;
                   })
                && seen == 0x7u;
        }
        if (key == "timers") {
            std::uint32_t seen = 0;
            return mark_seen(root_seen, 1u << 7)
                && r.parse_object([&](std::string_view k) -> bool {
                       if (k == "birth") {
                           return mark_seen(seen, 1u << 0)
                               && r.parse_int32_from_int64(out_record.birth);
                       }
                       if (k == "last_logon") {
                           return mark_seen(seen, 1u << 1)
                               && r.parse_int32_from_int64(out_record.last_logon);
                       }
                       if (k == "played_seconds") {
                           return mark_seen(seen, 1u << 2)
                               && r.parse_integer(out_record.played_seconds);
                       }
                       if (k == "retired_on") {
                           return mark_seen(seen, 1u << 3)
                               && r.parse_integer(out_record.retired_on);
                       }
                       return false;
                   })
                && seen == 0xfu;
        }
        if (key == "perception") {
            std::uint32_t seen = 0;
            return mark_seen(root_seen, 1u << 8)
                && r.parse_object([&](std::string_view k) -> bool {
                       if (k == "raw") {
                           return mark_seen(seen, 1u << 0)
                               && r.parse_integer(out_record.raw_perception);
                       }
                       if (k == "current") {
                           return mark_seen(seen, 1u << 1)
                               && r.parse_integer(out_record.perception);
                       }
                       return false;
                   })
                && seen == 0x3u;
        }
        if (key == "state") {
            std::uint32_t seen = 0;
            constexpr std::uint32_t required = 0xffu;
            return mark_seen(root_seen, 1u << 9)
                && r.parse_object([&](std::string_view k) -> bool {
                       if (k == "load_room") {
                           std::int32_t room = 0;
                           if (!mark_seen(seen, 1u << 0) || !r.parse_integer(room)) {
                               return false;
                           }
                           out_record.load_room = domain_ids::RoomVnum { room };
                           return true;
                       }
                       if (k == "wimp_level") {
                           return mark_seen(seen, 1u << 1)
                               && r.parse_integer(out_record.wimp_level);
                       }
                       if (k == "freeze_level") {
                           return mark_seen(seen, 1u << 2)
                               && r.parse_integer(out_record.freeze_level)
                               && byte_range(out_record.freeze_level);
                       }
                       if (k == "morale") {
                           return mark_seen(seen, 1u << 3) && r.parse_integer(out_record.morale);
                       }
                       if (k == "owner") {
                           return mark_seen(seen, 1u << 4) && r.parse_player_ref(out_record.owner);
                       }
                       if (k == "leg_encumbrance") {
                           return mark_seen(seen, 1u << 5)
                               && r.parse_integer(out_record.leg_encumbrance);
                       }
                       if (k == "rp_flag") {
                           return mark_seen(seen, 1u << 6) && r.parse_integer(out_record.rp_flag);
                       }
                       if (k == "will_teach") {
                           return mark_seen(seen, 1u << 7)
                               && r.parse_int32_from_int64(out_record.will_teach);
                       }
                       if (k == "tactics") {
                           return mark_seen(seen, 1u << 8) && r.parse_integer(out_record.tactics)
                               && out_record.tactics >= 1 && out_record.tactics <= 5;
                       }
                       if (k == "shooting") {
                           return mark_seen(seen, 1u << 9) && r.parse_integer(out_record.shooting)
                               && out_record.shooting >= 1 && out_record.shooting <= 3;
                       }
                       if (k == "casting") {
                           return mark_seen(seen, 1u << 10) && r.parse_integer(out_record.casting)
                               && out_record.casting >= 1 && out_record.casting <= 3;
                       }
                       if (k == "two_handed") {
                           return mark_seen(seen, 1u << 11) && r.parse_bool(out_record.two_handed);
                       }
                       if (k == "specialization") {
                           return mark_seen(seen, 1u << 12)
                               && r.parse_integer(out_record.specialization)
                               && out_record.specialization >= 0
                               && out_record.specialization < 20;
                       }
                       return false;
                   })
                && (seen & required) == required;
        }
        if (key == "abilities") {
            std::uint32_t seen = 0;
            return mark_seen(root_seen, 1u << 10)
                && r.parse_object([&](std::string_view k) -> bool {
                       if (k == "temporary") {
                           return mark_seen(seen, 1u << 0)
                               && read_abilities(r, out_record.temporary_abilities);
                       }
                       if (k == "rolled") {
                           return mark_seen(seen, 1u << 1)
                               && read_abilities(r, out_record.rolled_abilities);
                       }
                       return false;
                   })
                && seen == 0x3u;
        }
        if (key == "points") {
            std::uint32_t seen = 0;
            auto& pts = out_record.points;
            return mark_seen(root_seen, 1u << 11)
                && r.parse_object([&](std::string_view k) -> bool {
                       if (k == "bodypart_hit") {
                           if (!mark_seen(seen, 1u << 0)) {
                               return false;
                           }
                           std::size_t idx = 0;
                           return r.parse_array([&]() -> bool {
                               if (idx >= 11) {
                                   return false;
                               }
                               const bool vok = r.parse_integer(pts.bodypart_hit[idx])
                                   && byte_range(pts.bodypart_hit[idx]);
                               ++idx;
                               return vok;
                           }) && idx == 11;
                       }
                       if (k == "gold") {
                           return mark_seen(seen, 1u << 1) && r.parse_integer(pts.gold);
                       }
                       if (k == "experience") {
                           return mark_seen(seen, 1u << 2) && r.parse_integer(pts.experience);
                       }
                       if (k == "spirit") {
                           return mark_seen(seen, 1u << 3) && r.parse_integer(pts.spirit);
                       }
                       if (k == "mana_regen") {
                           return mark_seen(seen, 1u << 4) && r.parse_integer(pts.mana_regen);
                       }
                       if (k == "health_regen") {
                           return mark_seen(seen, 1u << 5) && r.parse_integer(pts.health_regen);
                       }
                       if (k == "move_regen") {
                           return mark_seen(seen, 1u << 6) && r.parse_integer(pts.move_regen);
                       }
                       if (k == "ob") {
                           return mark_seen(seen, 1u << 7) && r.parse_integer(pts.offense)
                               && short_range(pts.offense);
                       }
                       if (k == "damage") {
                           return mark_seen(seen, 1u << 8) && r.parse_integer(pts.damage)
                               && short_range(pts.damage);
                       }
                       if (k == "energy_regen") {
                           return mark_seen(seen, 1u << 9) && r.parse_integer(pts.energy_regen)
                               && short_range(pts.energy_regen);
                       }
                       if (k == "parry") {
                           return mark_seen(seen, 1u << 10) && r.parse_integer(pts.parry)
                               && short_range(pts.parry);
                       }
                       if (k == "dodge") {
                           return mark_seen(seen, 1u << 11) && r.parse_integer(pts.dodge)
                               && short_range(pts.dodge);
                       }
                       if (k == "encumbrance") {
                           return mark_seen(seen, 1u << 12) && r.parse_integer(pts.encumbrance)
                               && short_range(pts.encumbrance);
                       }
                       if (k == "willpower") {
                           return mark_seen(seen, 1u << 13) && r.parse_integer(pts.willpower)
                               && short_range(pts.willpower);
                       }
                       if (k == "spell_pen") {
                           return mark_seen(seen, 1u << 14) && r.parse_integer(pts.spell_pen)
                               && short_range(pts.spell_pen);
                       }
                       if (k == "spell_power") {
                           return mark_seen(seen, 1u << 15) && r.parse_integer(pts.spell_power)
                               && short_range(pts.spell_power);
                       }
                       return false;
                   })
                && seen == 0xffffu;
        }
        if (key == "professions") {
            std::uint32_t seen = 0;
            return mark_seen(root_seen, 1u << 12)
                && r.parse_object([&](std::string_view k) -> bool {
                       std::size_t idx = 0;
                       if (k == "mage") {
                           idx = 0;
                       } else if (k == "mystic") {
                           idx = 1;
                       } else if (k == "ranger") {
                           idx = 2;
                       } else if (k == "warrior") {
                           idx = 3;
                       } else {
                           return false;
                       }
                       if (!mark_seen(seen, 1u << idx)) {
                           return false;
                       }
                       auto& prof = out_record.professions[idx];
                       std::uint32_t pseen = 0;
                       const bool pok = r.parse_object([&](std::string_view pk) -> bool {
                           if (pk == "level") {
                               return mark_seen(pseen, 1u << 0) && r.parse_integer(prof.level);
                           }
                           if (pk == "points") {
                               return mark_seen(pseen, 1u << 1) && r.parse_integer(prof.points);
                           }
                           if (pk == "coeff") {
                               return mark_seen(pseen, 1u << 2) && r.parse_integer(prof.coeff);
                           }
                           if (pk == "experience") {
                               return mark_seen(pseen, 1u << 3)
                                   && r.parse_int32_from_int64(prof.experience);
                           }
                           return false;
                       });
                       return pok
                           && (!prof.points || !prof.coeff || prof.points == prof.coeff);
                   })
                && seen == 0xfu;
        }
        if (key == "flags") {
            std::uint32_t seen = 0;
            return mark_seen(root_seen, 1u << 13)
                && r.parse_object([&](std::string_view k) -> bool {
                       if (k == "player") {
                           return mark_seen(seen, 1u << 0)
                               && read_string_flag_array(r, out_record.player_flags, PLAYER_FLAGS,
                                   std::size(PLAYER_FLAGS), unused_mask);
                       }
                       if (k == "preferences") {
                           return mark_seen(seen, 1u << 1)
                               && read_string_flag_array(r, out_record.preference_flags,
                                   PREFERENCE_FLAGS, std::size(PREFERENCE_FLAGS), unused_mask);
                       }
                       if (k == "affected") {
                           return mark_seen(seen, 1u << 2)
                               && read_string_flag_array(r, out_record.affected_flags,
                                   AFFECTED_FLAGS, std::size(AFFECTED_FLAGS), saved_aff_mask);
                       }
                       if (k == "hide") {
                           return mark_seen(seen, 1u << 3)
                               && read_string_flag_array(r, out_record.hide_flags, HIDE_FLAGS,
                                   std::size(HIDE_FLAGS), unused_mask);
                       }
                       return false;
                   })
                && seen == 0xfu;
        }
        if (key == "color_mask") {
            return mark_seen(root_seen, 1u << 14)
                && r.parse_int32_from_int64(out_record.color_mask);
        }
        if (key == "colors") {
            if (!mark_seen(root_seen, 1u << 15)) {
                return false;
            }
            return r.parse_object([&](std::string_view ck) -> bool {
                if (!known_color_key(ck)) {
                    return false;
                }
                const auto [it, inserted] = out_record.colors.try_emplace(std::string(ck));
                if (!inserted) {
                    return false;
                }
                std::uint32_t cseen = 0;
                return r.parse_object([&](std::string_view sk) -> bool {
                    if (sk == "foreground") {
                        return mark_seen(cseen, 1u << 0)
                            && read_color_value(r, it->second.foreground);
                    }
                    if (sk == "background") {
                        return mark_seen(cseen, 1u << 1)
                            && read_color_value(r, it->second.background);
                    }
                    return false;
                });
            });
        }
        if (key == "talks") {
            std::uint32_t seen = 0;
            return mark_seen(root_seen, 1u << 16)
                && r.parse_object([&](std::string_view tk) -> bool {
                       std::size_t idx = 0;
                       if (tk == "animal_language") {
                           idx = 0;
                       } else if (tk == "human_language") {
                           idx = 1;
                       } else if (tk == "orcish_language") {
                           idx = 2;
                       } else {
                           return false;
                       }
                       return mark_seen(seen, 1u << idx) && r.parse_integer(out_record.talks[idx])
                           && byte_range(out_record.talks[idx]);
                   });
        }
        if (key == "skills") {
            if (!mark_seen(root_seen, 1u << 17)) {
                return false;
            }
            std::array<bool, 256> seen_skill { };
            return r.parse_object([&](std::string_view sk) -> bool {
                std::size_t slot = 0;
                if (!lookup_skill_slot(sk, slot) || seen_skill[slot]) {
                    return false;
                }
                seen_skill[slot] = true;
                return r.parse_integer(out_record.skills[slot])
                    && byte_range(out_record.skills[slot]);
            });
        }
        if (key == "affects") {
            if (!mark_seen(root_seen, 1u << 18)) {
                return false;
            }
            return r.parse_array([&]() -> bool {
                if (out_record.affects.size() >= 32) {
                    return false;
                }
                r.skip_ws();
                const std::size_t as = r.pos;
                CharacterRecord::Affect aff;
                std::uint32_t aseen = 0;
                std::uint32_t aff_mask = 0;
                const bool aok = r.parse_object([&](std::string_view ak) -> bool {
                    if (ak == "type") {
                        return mark_seen(aseen, 1u << 0) && r.parse_integer(aff.type)
                            && byte_range(aff.type);
                    }
                    if (ak == "duration") {
                        return mark_seen(aseen, 1u << 1) && r.parse_integer(aff.duration);
                    }
                    if (ak == "time_phase") {
                        return mark_seen(aseen, 1u << 2) && r.parse_integer(aff.time_phase)
                            && byte_range(aff.time_phase);
                    }
                    if (ak == "modifier") {
                        return mark_seen(aseen, 1u << 3) && r.parse_integer(aff.modifier)
                            && short_range(aff.modifier);
                    }
                    if (ak == "location") {
                        return mark_seen(aseen, 1u << 4) && r.parse_integer(aff.location)
                            && short_range(aff.location);
                    }
                    if (ak == "counter") {
                        return mark_seen(aseen, 1u << 5) && r.parse_integer(aff.counter)
                            && short_range(aff.counter);
                    }
                    if (ak == "effect_modifier") {
                        return mark_seen(aseen, 1u << 6) && r.parse_integer(aff.effect_modifier);
                    }
                    if (ak == "flags") {
                        return mark_seen(aseen, 1u << 7)
                            && read_string_flag_array(r, aff.flags, AFFECTED_FLAGS,
                                std::size(AFFECTED_FLAGS), aff_mask);
                    }
                    return false;
                });
                constexpr std::uint32_t required = 0xffu & ~(1u << 6);
                if (!aok || (aseen & required) != required) {
                    return false;
                }
                combined_aff_mask |= aff_mask;
                aff.source_element.assign(r.data + as, r.pos - as);
                out_record.affects.push_back(std::move(aff));
                return true;
            });
        }
        return false;
    });

    r.skip_ws();
    constexpr std::uint32_t required_root = 0x7ffffu & ~((1u << 14) | (1u << 15));
    return ok && r.pos == r.size && (root_seen & required_root) == required_root
        && combined_aff_mask == saved_aff_mask;
}

bool try_direct_decode(std::string_view input, InventoryBundleRecord& out_record)
{
    DirectReader r { input.data(), input.size(), 0 };
    std::uint32_t root_seen = 0;
    out_record = InventoryBundleRecord { };

    const bool ok = r.parse_object([&](std::string_view key) -> bool {
        if (key == "version") {
            return mark_seen(root_seen, 1u << 0) && r.parse_integer(out_record.schema_version)
                && (out_record.schema_version == 1 || out_record.schema_version == 2);
        }
        if (key == "rent") {
            std::uint32_t rseen = 0;
            return mark_seen(root_seen, 1u << 1)
                && r.parse_object([&](std::string_view rk) -> bool {
                       if (rk.size() == 6 && rk.substr(0, 5) == "spare" && rk[5] >= '0'
                           && rk[5] <= '7') {
                           const auto idx = static_cast<std::size_t>(rk[5] - '0');
                           if (!mark_seen(rseen, 1u << idx)
                               || !r.parse_integer(out_record.spare[idx])) {
                               return false;
                           }
                           return idx >= 3 || short_range(out_record.spare[idx]);
                       }
                       if (rk == "time") {
                           return mark_seen(rseen, 1u << 8)
                               && r.parse_int32_from_int64(out_record.saved_at);
                       }
                       if (rk == "rentcode") {
                           return mark_seen(rseen, 1u << 9)
                               && r.parse_integer(out_record.rent_code);
                       }
                       if (rk == "net_cost_per_hour") {
                           return mark_seen(rseen, 1u << 10)
                               && r.parse_integer(out_record.net_cost_per_hour);
                       }
                       if (rk == "gold") {
                           return mark_seen(rseen, 1u << 11) && r.parse_integer(out_record.gold);
                       }
                       if (rk == "nitems") {
                           return mark_seen(rseen, 1u << 12)
                               && r.parse_integer(out_record.item_count);
                       }
                       return false;
                   });
        }
        if (key == "objects") {
            if (!mark_seen(root_seen, 1u << 2)) {
                return false;
            }
            return r.parse_array([&]() -> bool {
                auto& item = out_record.objects.emplace_back();
                return read_object(r, item, true);
            });
        }
        if (key == "board_points") {
            if (!mark_seen(root_seen, 1u << 3)) {
                return false;
            }
            std::size_t idx = 0;
            return r.parse_array([&]() -> bool {
                if (idx >= 22) {
                    return false;
                }
                const bool vok = r.parse_integer(out_record.board_points[idx])
                    && short_range(out_record.board_points[idx]);
                ++idx;
                return vok;
            }) && idx == 22;
        }
        if (key == "aliases") {
            if (!mark_seen(root_seen, 1u << 4)) {
                return false;
            }
            return r.parse_array([&]() -> bool {
                r.skip_ws();
                const std::size_t as = r.pos;
                auto& alias = out_record.aliases.emplace_back();
                std::uint32_t aseen = 0;
                const bool aok = r.parse_object([&](std::string_view ak) -> bool {
                    if (ak == "keyword") {
                        return mark_seen(aseen, 1u << 0) && r.parse_string(alias.keyword);
                    }
                    if (ak == "command") {
                        return mark_seen(aseen, 1u << 1) && r.parse_string(alias.command);
                    }
                    return false;
                });
                if (!aok || aseen != 0x3u || alias.keyword.empty() || alias.command.empty()
                    || alias.command.size() >= static_cast<std::size_t>(INT32_MAX)) {
                    return false;
                }
                if (alias.keyword.size() > 19) {
                    alias.keyword.resize(19);
                }
                alias.source_element.assign(r.data + as, r.pos - as);
                return true;
            });
        }
        if (key == "followers") {
            if (!mark_seen(root_seen, 1u << 5)) {
                return false;
            }
            return r.parse_array([&]() -> bool {
                r.skip_ws();
                const std::size_t fs = r.pos;
                auto& fol = out_record.followers.emplace_back();
                std::uint32_t fseen = 0;
                const bool fok = r.parse_object([&](std::string_view fk) -> bool {
                    if (fk == "fol_vnum") {
                        std::int32_t v = 0;
                        if (!mark_seen(fseen, 1u << 0) || !r.parse_integer(v)
                            || v == END_RECORD) {
                            return false;
                        }
                        fol.prototype = domain_ids::MobVnum { v };
                        return true;
                    }
                    if (fk == "mount_vnum") {
                        std::int32_t v = 0;
                        if (!mark_seen(fseen, 1u << 1) || !r.parse_integer(v)) {
                            return false;
                        }
                        fol.mount = domain_ids::MobVnum { v };
                        return true;
                    }
                    if (fk == "wimpy") {
                        return mark_seen(fseen, 1u << 2) && r.parse_integer(fol.wimpy);
                    }
                    if (fk == "exp") {
                        return mark_seen(fseen, 1u << 3) && r.parse_integer(fol.experience);
                    }
                    if (fk == "flag_config") {
                        return mark_seen(fseen, 1u << 4) && r.parse_integer(fol.flag_config);
                    }
                    if (fk == "spare1") {
                        return mark_seen(fseen, 1u << 5) && r.parse_integer(fol.spare1);
                    }
                    if (fk == "spare2") {
                        return mark_seen(fseen, 1u << 6) && r.parse_integer(fol.spare2);
                    }
                    if (fk == "objects") {
                        if (!mark_seen(fseen, 1u << 7)) {
                            return false;
                        }
                        return r.parse_array([&]() -> bool {
                            auto& item = fol.objects.emplace_back();
                            return read_object(r, item, true);
                        });
                    }
                    return false;
                });
                if (!fok || fseen != 0xffu) {
                    return false;
                }
                fol.source_element.assign(r.data + fs, r.pos - fs);
                return true;
            });
        }
        return false;
    });

    r.skip_ws();
    constexpr std::uint32_t required_root = 0x3fu & ~1u;
    return ok && r.pos == r.size && (root_seen & required_root) == required_root;
}

} // namespace rots::persistence_codec::detail
