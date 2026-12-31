#ifndef ROTS_PERSISTENCE_CODEC_DOCUMENT_H
#define ROTS_PERSISTENCE_CODEC_DOCUMENT_H
#include "rots/domain_ids/domain_ids.h"
#include "rots/persistence_codec/player_codec.h"
#include "rots/persistence_dto/player_reference.h"
#include "value_rules.h"
#include <algorithm>
#include <array>
#include <cassert>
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
class FieldEntry;

// Result of renaming an object member key in place.
enum class RenameResult {
    MISSING, // Old key was absent.
    RENAMED, // Old key was renamed to the new key in place.
    COLLISION // New key already existed in the object.
};

// Stores a JSON object's insertion-ordered members in a contiguous vector.
// Uniqueness is enforced by try_emplace(), rename_key(), and check_unique(); keys are exposed
// read-only so callers cannot introduce duplicates. Insertions may reallocate the vector and
// invalidate iterators, pointers, and references to existing members.
class FieldMap {
public:
    using iterator = std::vector<FieldEntry>::iterator;
    using const_iterator = std::vector<FieldEntry>::const_iterator;

    // Beginning iterator over members in insertion order.
    [[nodiscard]] iterator begin() noexcept;
    // End iterator past the last member.
    [[nodiscard]] iterator end() noexcept;
    // Const beginning iterator over members in insertion order.
    [[nodiscard]] const_iterator begin() const noexcept;
    // Const end iterator past the last member.
    [[nodiscard]] const_iterator end() const noexcept;
    // True when no members are stored.
    [[nodiscard]] bool empty() const noexcept;
    // Number of stored members.
    [[nodiscard]] std::size_t size() const noexcept;

    // Finds the member with key, or end() if absent.
    [[nodiscard]] iterator find(std::string_view key) noexcept;
    // Finds the member with key, or end() if absent.
    [[nodiscard]] const_iterator find(std::string_view key) const noexcept;
    // Returns 1 if key is present, or 0 otherwise.
    [[nodiscard]] std::size_t count(std::string_view key) const noexcept;
    // Returns the value stored under key. Precondition: key exists in this map.
    [[nodiscard]] Value& at(std::string_view key);
    // Returns the value stored under key. Precondition: key exists in this map.
    [[nodiscard]] const Value& at(std::string_view key) const;

    // Inserts key with a default Value if absent, returning its iterator and whether it inserted.
    std::pair<iterator, bool> try_emplace(std::string_view key);

    // Appends an unvalidated entry during parsing. Precondition: caller calls check_unique()
    // before performing any key lookup.
    Value& push_unchecked(std::string&& member_key);

    // Returns false if any two stored entries share the same key. Clears the unchecked state.
    [[nodiscard]] bool check_unique();

    // Renames old_key to new_key in place, preserving member position and token offsets.
    [[nodiscard]] RenameResult rename_key(std::string_view old_key, std::string_view new_key);

private:
    // Threshold below which pairwise key comparison beats sorting a temporary view vector.
    static constexpr std::size_t UNIQUE_LINEAR_THRESHOLD = 24;

    // Room made for the first member. Growing an object one member at a time moves every Value
    // several times.
    static constexpr std::size_t INITIAL_CAPACITY = 8;

    // Returns the index of key in entries, or entries.size() if absent.
    [[nodiscard]] std::size_t find_index(std::string_view key) const noexcept;

    // Appends a member named key with a default Value. Precondition: caller keeps keys unique.
    void append(std::string key);

    std::vector<FieldEntry> entries; // Contiguous insertion-ordered object members.
    bool needs_unique_check = false; // Set by push_unchecked(), cleared by check_unique().
};

// One parsed or projected JSON value. It borrows from the source text or the projected record,
// which must outlive it.
struct Value {
    char kind = 0; // Opening delimiter, quote, b for boolean or n for integer.
    std::string text; // Decoded scalar.
    FieldMap fields; // Object members, unique after unescaping.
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

// One JSON object member with a caller-immutable key name and mutable child Value.
class FieldEntry {
public:
    // Constructs a member named member_key with a default Value.
    explicit FieldEntry(std::string member_key)
        : key_name(std::move(member_key))
    {
    }

    // Borrow this member's unescaped key name (read-only to preserve FieldMap uniqueness).
    [[nodiscard]] const std::string& key() const noexcept { return key_name; }
    // Borrow this member's mutable child Value.
    [[nodiscard]] Value& value() noexcept { return member_value; }
    // Borrow this member's read-only child Value.
    [[nodiscard]] const Value& value() const noexcept { return member_value; }

    // Prevent overwriting a member key in place through a FieldMap iterator.
    FieldEntry(const FieldEntry&) = default;
    FieldEntry(FieldEntry&&) noexcept = default;
    FieldEntry& operator=(const FieldEntry&) = delete;
    FieldEntry& operator=(FieldEntry&&) = delete;

private:
    friend class FieldMap;

    std::string key_name; // Unescaped JSON member name owned by this entry.
    Value member_value; // Parsed or projected JSON value bound to key_name.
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

inline std::size_t FieldMap::find_index(std::string_view key) const noexcept
{
    assert(!needs_unique_check && "FieldMap lookup called before check_unique()");
    const std::size_t key_size = key.size();
    const char* const key_data = key.data();
    const std::size_t entry_count = entries.size();
    for (std::size_t index = 0; index < entry_count; ++index) {
        const std::string& candidate = entries[index].key();
        // Guard key_size == 0 because std::string_view::data() may be null when empty.
        if (candidate.size() == key_size
            && (key_size == 0
                || std::char_traits<char>::compare(candidate.data(), key_data, key_size) == 0)) {
            return index;
        }
    }

    return entry_count;
}

inline FieldMap::iterator FieldMap::find(std::string_view key) noexcept
{
    const std::size_t index = find_index(key);
    return entries.begin() + static_cast<std::ptrdiff_t>(index);
}

inline FieldMap::const_iterator FieldMap::find(std::string_view key) const noexcept
{
    const std::size_t index = find_index(key);
    return entries.begin() + static_cast<std::ptrdiff_t>(index);
}

inline std::size_t FieldMap::count(std::string_view key) const noexcept
{
    const std::size_t index = find_index(key);
    if (index != entries.size()) {
        return 1u;
    }

    return 0u;
}

inline Value& FieldMap::at(std::string_view key)
{
    const auto found = find(key);
    assert(found != entries.end() && "FieldMap::at called with missing key");
    return found->value();
}

inline const Value& FieldMap::at(std::string_view key) const
{
    const auto found = find(key);
    assert(found != entries.end() && "FieldMap::at called with missing key");
    return found->value();
}

inline void FieldMap::append(std::string key)
{
    if (entries.empty()) {
        entries.reserve(INITIAL_CAPACITY);
    }

    entries.emplace_back(std::move(key));
}

inline std::pair<FieldMap::iterator, bool> FieldMap::try_emplace(std::string_view key)
{
    const auto found = find(key);
    if (found != entries.end()) {
        return { found, false };
    }

    append(std::string(key));
    return { entries.end() - 1, true };
}

inline Value& FieldMap::push_unchecked(std::string&& member_key)
{
    needs_unique_check = true;
    append(std::move(member_key));
    return entries.back().value();
}

inline bool FieldMap::check_unique()
{
    needs_unique_check = false;
    const std::size_t entry_count = entries.size();
    if (entry_count <= 1) {
        return true;
    }

    if (entry_count <= UNIQUE_LINEAR_THRESHOLD) {
        for (std::size_t outer = 0; outer < entry_count; ++outer) {
            const std::string& left = entries[outer].key();
            for (std::size_t inner = outer + 1; inner < entry_count; ++inner) {
                if (left == entries[inner].key()) {
                    return false;
                }
            }
        }

        return true;
    }

    std::vector<std::string_view> keys;
    keys.reserve(entry_count);
    for (std::size_t index = 0; index < entry_count; ++index) {
        keys.push_back(entries[index].key());
    }

    std::sort(keys.begin(), keys.end());
    for (std::size_t index = 1; index < entry_count; ++index) {
        if (keys[index - 1] == keys[index]) {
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

    const auto existing = find(new_key);
    if (existing != entries.end()) {
        return RenameResult::COLLISION;
    }

    found->key_name.assign(new_key);
    return RenameResult::RENAMED;
}

// Replaces out_text with the base-10 representation of a signed integer.
void assign_signed_integer_text(std::string& out_text, std::int64_t value);
// Replaces out_text with the base-10 representation of an unsigned integer.
void assign_unsigned_integer_text(std::string& out_text, std::uint64_t value);

// Replaces out_text with the base-10 representation of value.
template <class Integer>
inline void assign_integer_text(std::string& out_text, Integer value)
{
    if constexpr (std::is_signed_v<Integer>) {
        assign_signed_integer_text(out_text, static_cast<std::int64_t>(value));
    } else {
        assign_unsigned_integer_text(out_text, static_cast<std::uint64_t>(value));
    }
}

// Whether a wire field may be absent. An absent optional field keeps the record's value.
enum class Presence {
    REQUIRED, // Absence fails the read.
    OPTIONAL // Absence is accepted.
};

// Parses source as one JSON object into an empty out_document, which borrows from source. Returns
// false on invalid syntax, a repeated key, a leading zero, excess nesting, or trailing text.
[[nodiscard]] bool parse_document(std::string_view source, Value& out_document);
// True when value holds an integer above INT64_MAX that no typed field has read.
[[nodiscard]] bool has_unclaimed_unsigned(const Value& value);
// Returns value as compact JSON with object keys in sorted order, ignoring any source token.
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
            const auto [created, inserted] = node.fields.try_emplace(key);
            (void)inserted;
            Value& created_value = created->value();
            return visit(Fields { created_value, true });
        }

        const auto found = node.fields.find(key);
        if (found == node.fields.end()) {
            return presence == Presence::OPTIONAL;
        }

        Value& found_value = found->value();
        return visit(Fields { found_value, false });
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

        return has_no_null_byte(in_out_value);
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

        if (in_out_value) {
            node.text.assign("true");
        } else {
            node.text.assign("false");
        }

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

        const char* finish = node.text.data() + node.text.size();
        const std::from_chars_result result = std::from_chars(node.text.data(), finish, in_out_value);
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
        Representation number = in_out_identifier.value();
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
                std::int64_t& historical = in_out_reference.emplace<std::int64_t>();
                return scalar(historical);
            }

            domain_ids::PersistentId& identity = in_out_reference.emplace<domain_ids::PersistentId>(0u);
            return scalar(identity);
        }

        if (auto* historical = std::get_if<std::int64_t>(&in_out_reference)) {
            if (!valid_player_reference(in_out_reference)) {
                return false;
            }

            return scalar(*historical);
        }

        domain_ids::PersistentId& identity = std::get<domain_ids::PersistentId>(in_out_reference);
        return scalar(identity);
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
            return fits_int32(in_out_data);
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
                const std::size_t value_count = in_out_values.size();
                list.node.elements.resize(value_count);
            } else {
                const std::size_t element_count = list.node.elements.size();
                in_out_values.resize(element_count);
            }

            for (std::size_t index = 0; index < in_out_values.size(); ++index) {
                Value& item = list.node.elements[index];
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

    // Maps an array of scalars that must hold exactly Count elements on read.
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
                Fields element_fields { list.node.elements[index], writing };
                if (!element_fields.scalar(in_out_values[index])) {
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
