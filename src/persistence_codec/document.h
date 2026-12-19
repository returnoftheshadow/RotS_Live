#ifndef ROTS_PERSISTENCE_CODEC_DOCUMENT_H
#define ROTS_PERSISTENCE_CODEC_DOCUMENT_H
#include "rots/domain_ids/domain_ids.h"
#include "rots/persistence_codec/player_codec.h"
#include "rots/persistence_dto/player_reference.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <typeindex>
#include <typeinfo>
#include <utility>
#include <variant>
#include <vector>

namespace rots::persistence_codec::detail {

struct Value;
struct FieldEntry;

// Result of renaming an object member key in place.
enum class RenameResult {
    MISSING,
    RENAMED,
    COLLISION
};

// Compact flat map of object members keyed by std::string with zero tree-node allocations.
// Entries stay in insertion order so parsing and schema writes never memmove Value objects.
class FieldMap {
public:
    using value_type = FieldEntry;
    using iterator = std::vector<FieldEntry>::iterator;
    using const_iterator = std::vector<FieldEntry>::const_iterator;

    [[nodiscard]] iterator begin() noexcept;
    [[nodiscard]] iterator end() noexcept;
    [[nodiscard]] const_iterator begin() const noexcept;
    [[nodiscard]] const_iterator end() const noexcept;
    [[nodiscard]] bool empty() const noexcept;
    [[nodiscard]] std::size_t size() const noexcept;
    void reserve(std::size_t count);

    [[nodiscard]] iterator find(std::string_view key) noexcept;
    [[nodiscard]] const_iterator find(std::string_view key) const noexcept;
    [[nodiscard]] std::size_t count(std::string_view key) const noexcept;
    // Precondition: key must already exist (verified via find() or count()).
    [[nodiscard]] Value& at(std::string_view key);
    [[nodiscard]] const Value& at(std::string_view key) const;

    // Inserts key if absent (appends at end; zero memmoves).
    std::pair<iterator, bool> try_emplace(std::string_view key);

    // Appends an unvalidated entry during parsing; call check_unique() before lookup.
    Value& push_unsorted(std::string&& key);

    // Returns false if any two entries share the same key.
    [[nodiscard]] bool check_unique() const;

    // Renames old_key to new_key in place, preserving token offsets.
    [[nodiscard]] RenameResult rename_key(std::string_view old_key, std::string_view new_key);

private:
    std::vector<FieldEntry> entries;
};

// One parsed or projected JSON value. It borrows from the source text or the projected record,
// which must outlive it.
struct Value {
    char kind = 0; // Opening delimiter, quote, b for boolean or n for integer.
    std::string text; // Decoded scalar.
    FieldMap fields; // Object members, unique after unescaping, insertion-ordered (sorted on emit).
    std::vector<Value> elements; // Array entries in source order.
    std::string_view source_element; // This value's token in the input or the projected record.
    std::type_index element_type = typeid(void); // Scope token matches to the same record schema.
    bool unclaimed_unsigned = false; // An integer above INT64_MAX no typed field has read.

    // Write this field even when the source omitted it, because an edit changed its default.
    bool materialize = false;
    bool partial_set = false; // Only names represented in the projection can be removed.
    std::size_t begin = 0; // Offset of the token's first byte in the source.
    std::size_t end = 0; // Offset just past the token.
};

// One member of a JSON object stored in a compact flat vector instead of a tree node.
struct FieldEntry {
    std::string first;
    Value second;
};

inline FieldMap::iterator FieldMap::begin() noexcept
{
    return entries.begin();
}

inline FieldMap::iterator FieldMap::end() noexcept
{
    return entries.end();
}

inline FieldMap::const_iterator FieldMap::begin() const noexcept
{
    return entries.begin();
}

inline FieldMap::const_iterator FieldMap::end() const noexcept
{
    return entries.end();
}

inline bool FieldMap::empty() const noexcept
{
    return entries.empty();
}

inline std::size_t FieldMap::size() const noexcept
{
    return entries.size();
}

inline void FieldMap::reserve(std::size_t count)
{
    entries.reserve(count);
}

inline FieldMap::iterator FieldMap::find(std::string_view key) noexcept
{
    const std::size_t key_len = key.size();
    const char* const key_data = key.data();
    for (std::size_t i = 0, n = entries.size(); i < n; ++i) {
        const auto& k = entries[i].first;
        if (k.size() == key_len
            && (key_len == 0
                || std::char_traits<char>::compare(k.data(), key_data, key_len) == 0)) {
            return entries.begin() + static_cast<std::ptrdiff_t>(i);
        }
    }
    return entries.end();
}

inline FieldMap::const_iterator FieldMap::find(std::string_view key) const noexcept
{
    const std::size_t key_len = key.size();
    const char* const key_data = key.data();
    for (std::size_t i = 0, n = entries.size(); i < n; ++i) {
        const auto& k = entries[i].first;
        if (k.size() == key_len
            && (key_len == 0
                || std::char_traits<char>::compare(k.data(), key_data, key_len) == 0)) {
            return entries.begin() + static_cast<std::ptrdiff_t>(i);
        }
    }
    return entries.end();
}

inline std::size_t FieldMap::count(std::string_view key) const noexcept
{
    return find(key) != entries.end() ? 1u : 0u;
}

inline Value& FieldMap::at(std::string_view key)
{
    const auto found = find(key);
    return found->second;
}

inline const Value& FieldMap::at(std::string_view key) const
{
    const auto found = find(key);
    return found->second;
}

inline std::pair<FieldMap::iterator, bool> FieldMap::try_emplace(std::string_view key)
{
    const auto found = find(key);
    if (found != entries.end()) {
        return { found, false };
    }
    entries.emplace_back(FieldEntry { std::string(key), Value { } });
    return { entries.end() - 1, true };
}

inline Value& FieldMap::push_unsorted(std::string&& key)
{
    entries.emplace_back(FieldEntry { std::move(key), Value { } });
    return entries.back().second;
}

inline bool FieldMap::check_unique() const
{
    const std::size_t n = entries.size();
    if (n <= 1) {
        return true;
    }
    if (n <= 24) {
        for (std::size_t i = 0; i < n; ++i) {
            const auto& left = entries[i].first;
            for (std::size_t j = i + 1; j < n; ++j) {
                if (left == entries[j].first) {
                    return false;
                }
            }
        }
        return true;
    }
    std::vector<std::string_view> keys;
    keys.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        keys.push_back(entries[i].first);
    }
    std::sort(keys.begin(), keys.end());
    for (std::size_t i = 1; i < n; ++i) {
        if (keys[i - 1] == keys[i]) {
            return false;
        }
    }
    return true;
}

inline RenameResult FieldMap::rename_key(std::string_view old_key, std::string_view new_key)
{
    const auto found = find(old_key);
    if (found == entries.end()) {
        return RenameResult::MISSING;
    }
    if (find(new_key) != entries.end()) {
        return RenameResult::COLLISION;
    }
    found->first.assign(new_key);
    return RenameResult::RENAMED;
}

// Writes the decimal text of value into out using std::to_chars (no heap allocation).
template <class Integer>
inline void assign_integer_text(std::string& out, Integer value)
{
    char buffer[32];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    out.assign(buffer, static_cast<std::size_t>(result.ptr - buffer));
}

// Whether a wire field may be absent. An absent optional field keeps the record's value.
enum class Presence {
    REQUIRED, // Absence fails the read.
    OPTIONAL // Absence is accepted.
};

// Parses source as one JSON object into an empty out_document, which borrows from source. Returns
// false on invalid syntax, a repeated key, excess nesting or trailing text.
[[nodiscard]] bool parse_document(std::string_view source, Value& out_document);
// True when value holds an integer above INT64_MAX that no typed field has read.
[[nodiscard]] bool has_unclaimed_unsigned(const Value& value);
// True when the nesting depth of every value below the root object in source is <= 48.
[[nodiscard]] bool within_max_depth(std::string_view source) noexcept;
// Returns value as compact JSON, ignoring any source token.
[[nodiscard]] std::string render(const Value& value);
// Returns source with only the differences between before and after applied. original is source
// parsed, and before is original's typed projection. Fails with INVALID_RECORD when an edit would
// replace an object, unknown fields included, with a scalar.
[[nodiscard]] Result<std::string> edit(std::string_view source, const Value& original,
    const Value& before, const Value& after);

// A position in a document and the direction of travel, so one schema function both reads and
// writes. Visitors return false when a shape or value is invalid.
struct Fields {
    Value& node; // The value at this position.
    bool writing; // True to fill node from the record, false to fill the record from node.

    // True when node has the expected kind. Writing sets the kind first.
    [[nodiscard]] bool shape(char expected) const
    {
        if (writing) {
            node.kind = expected;
        }

        return node.kind == expected;
    }

    // Visits the member named key, creating it when writing. Returns the visitor's result, or
    // whether presence is OPTIONAL when the member is absent. Fails when node is not an object.
    template <class Visitor>
    [[nodiscard]] bool member(
        std::string_view key, Visitor visit, Presence presence = Presence::REQUIRED) const
    {
        if (!shape('{')) {
            return false;
        }

        if (writing) {
            const auto created = node.fields.try_emplace(key).first;
            return visit(Fields { created->second, true });
        }

        const auto found = node.fields.find(key);
        if (found == node.fields.end()) {
            return presence == Presence::OPTIONAL;
        }

        return visit(Fields { found->second, false });
    }

    // Maps a string. Returns false when it contains a NUL.
    [[nodiscard]] bool scalar(std::string& in_out_value) const
    {
        if (!shape('"')) {
            return false;
        }

        if (writing) {
            node.text = in_out_value;
        } else {
            in_out_value = node.text;
        }

        return in_out_value.find('\0') == std::string::npos;
    }

    // Maps a boolean.
    [[nodiscard]] bool scalar(bool& in_out_value) const
    {
        if (!shape('b')) {
            return false;
        }

        if (!writing) {
            in_out_value = node.text == "true";
            return true;
        }

        node.text.assign(in_out_value ? "true" : "false");
        return true;
    }

    // Maps an integer. Returns false when the number does not fit Integer.
    template <class Integer>
    [[nodiscard]] bool scalar(Integer& in_out_value) const
    {
        if (!shape('n')) {
            return false;
        }

        if (writing) {
            assign_integer_text(node.text, in_out_value);
            return true;
        }

        const auto* finish = node.text.data() + node.text.size();
        const auto result = std::from_chars(node.text.data(), finish, in_out_value);
        if (result.ec != std::errc() || result.ptr != finish) {
            return false;
        }

        node.unclaimed_unsigned = false;
        return true;
    }

    // Maps an ID through its underlying integer.
    template <class Kind, class Representation>
    [[nodiscard]] bool scalar(domain_ids::Id<Kind, Representation>& in_out_identifier) const
    {
        auto number = in_out_identifier.value();
        if (!scalar(number)) {
            return false;
        }

        in_out_identifier = domain_ids::Id<Kind, Representation> { number };
        return true;
    }

    // Maps a player ID, or a negative historical code.
    [[nodiscard]] bool scalar(persistence_dto::PlayerReference& in_out_reference) const
    {
        if (!writing) {
            if (node.kind != 'n') {
                return false;
            }

            if (node.text.front() == '-') {
                auto& historical = in_out_reference.emplace<std::int64_t>();
                return scalar(historical);
            }

            auto& identity = in_out_reference.emplace<domain_ids::PersistentId>(0u);
            return scalar(identity);
        }

        if (auto* historical = std::get_if<std::int64_t>(&in_out_reference)) {
            return *historical < 0 && scalar(*historical);
        }

        return scalar(std::get<domain_ids::PersistentId>(in_out_reference));
    }

    // Maps the scalar member called name. A plain std::int64_t must fit 32 bits.
    template <class Data>
    [[nodiscard]] bool field(
        std::string_view name, Data& in_out_data, Presence presence = Presence::REQUIRED) const
    {
        const auto visit = [&](Fields child) -> bool { return child.scalar(in_out_data); };
        if (!member(name, visit, presence)) {
            return false;
        }

        // The server holds these fields in 32-bit int and long variables.
        if constexpr (std::is_same_v<Data, std::int64_t>) {
            return in_out_data >= INT32_MIN && in_out_data <= INT32_MAX;
        }

        return true;
    }

    // Maps an array member, calling visit(entry, element) for each element in order.
    template <class Data, class Visitor>
    [[nodiscard]] bool array(std::string_view key, std::vector<Data>& in_out_values, Visitor visit,
        Presence presence = Presence::REQUIRED) const
    {
        const auto elements = [&](Fields list) -> bool {
            if (!list.shape('[')) {
                return false;
            }

            if (writing) {
                list.node.elements.resize(in_out_values.size());
            } else {
                in_out_values.resize(list.node.elements.size());
            }

            for (std::size_t index = 0; index < in_out_values.size(); ++index) {
                auto& item = list.node.elements[index];
                if constexpr (std::is_class_v<Data> && !std::is_same_v<Data, std::string>) {
                    if (!writing) {
                        in_out_values[index].source_element.assign(item.source_element);
                    } else {
                        item.element_type = typeid(Data);
                        item.source_element = in_out_values[index].source_element;
                    }
                }

                if (!visit(Fields { item, writing }, in_out_values[index])) {
                    return false;
                }
            }

            return true;
        };
        return member(key, elements, presence);
    }

    // Maps a fixed-size array of scalars without heap-allocating a temporary vector.
    template <class Data, std::size_t Count>
    [[nodiscard]] bool fixed_sequence(std::string_view key,
        std::array<Data, Count>& in_out_values, Presence presence = Presence::REQUIRED) const
    {
        const auto elements = [&](Fields list) -> bool {
            if (!list.shape('[')) {
                return false;
            }

            if (writing) {
                list.node.elements.resize(Count);
            } else if (list.node.elements.size() != Count) {
                return false;
            }

            for (std::size_t index = 0; index < Count; ++index) {
                if (!Fields { list.node.elements[index], writing }.scalar(in_out_values[index])) {
                    return false;
                }
            }

            return true;
        };
        return member(key, elements, presence);
    }

    // Maps an array of scalars.
    template <class Data>
    [[nodiscard]] bool sequence(std::string_view name, std::vector<Data>& in_out_values,
        Presence presence = Presence::REQUIRED) const
    {
        const auto visit = [](Fields entry, Data& in_out_value) -> bool {
            return entry.scalar(in_out_value);
        };
        return array(name, in_out_values, visit, presence);
    }
};

} // namespace rots::persistence_codec::detail

#endif
