#pragma once
#include "rots/persistence_codec/player_codec.h"
#include <charconv>
#include <map>
#include <type_traits>
#include <typeindex>
#include <utility>

namespace rots::persistence_codec::detail {

// Source spans refer to the input only during a single decode or edit.
struct Value {
    char kind = 0; // Opening delimiter, quote, b for boolean or n for integer.
    std::string text; // Decoded scalar.
    std::map<std::string, Value, std::less<>> fields; // Object members, unique after unescaping.
    std::vector<Value> elements; // Array entries in source order.
    std::string_view source_element; // Borrow an element token from the input or projected DTO.
    std::type_index element_type = typeid(void); // Scope token matches to the same record schema.
    bool unclaimed_unsigned = false; // Only typed unsigned fields can consume a value above INT64_MAX.
    bool materialize = false; // A sibling edit can change the default for this field.
    bool partial_set = false; // Only names represented in the projection can be removed.
    std::size_t begin = 0; // First token byte.
    std::size_t end = 0; // Byte following the token.
};

// Parse exactly one supported object with bounded nesting.
[[nodiscard]] bool parse_document(std::string_view source, Value& out_document);
// Unknown fields must fit the signed integer range used by JsonReader::skip_value.
[[nodiscard]] bool has_unclaimed_unsigned(const Value& value);
// Emit a fresh JSON value.
[[nodiscard]] std::string render(const Value& value);
// Apply only the differences between two typed projections to the complete original.
[[nodiscard]] Result<std::string> edit(std::string_view source, const Value& original, const Value& before, const Value& after);

// One schema traversal for both directions. Missing optional fields retain their DTO defaults.
struct Fields {
    Value& node; // Object or array member being visited.
    bool writing; // Build a new projection or validate an existing one.

    bool shape(char expected) const
    {
        if (writing) {
            node.kind = expected;
        }
        return node.kind == expected;
    }

    template <class Visitor>
    bool member(const std::string& key, Visitor visit, bool optional = false) const
    {
        if (!shape('{')) {
            return false;
        }
        if (writing) {
            return visit(Fields { node.fields[key], true });
        }
        const auto found = node.fields.find(key);
        return found == node.fields.end() ? optional : visit(Fields { found->second, false });
    }

    bool scalar(std::string& value) const
    {
        if (!shape('"')) {
            return false;
        }
        if (writing) {
            node.text = value;
        } else {
            value = node.text;
        }
        return value.find('\0') == std::string::npos;
    }

    bool scalar(bool& value) const
    {
        if (!shape('b')) {
            return false;
        }
        if (writing) {
            node.text = value ? "true" : "false";
        } else {
            value = node.text == "true";
        }
        return true;
    }

    template <class Integer>
    bool scalar(Integer& value) const
    {
        if (!shape('n')) {
            return false;
        }
        if (writing) {
            node.text = std::to_string(value);
            return true;
        }
        const auto* finish = node.text.data() + node.text.size();
        const auto result = std::from_chars(node.text.data(), finish, value);
        if (result.ec != std::errc() || result.ptr != finish) {
            return false;
        }
        node.unclaimed_unsigned = false;
        return true;
    }

    template <class Kind, class Representation>
    bool scalar(domain_ids::Id<Kind, Representation>& identifier) const
    {
        auto number = identifier.value();
        if (!scalar(number)) {
            return false;
        }
        identifier = domain_ids::Id<Kind, Representation> { number };
        return true;
    }

    bool scalar(persistence_dto::PlayerReference& reference) const
    {
        if (!writing) {
            if (node.kind != 'n') {
                return false;
            }
            if (node.text.front() == '-') {
                return scalar(reference.emplace<std::int64_t>());
            }
            return scalar(reference.emplace<domain_ids::PersistentId>(0u));
        }
        if (auto* historical = std::get_if<std::int64_t>(&reference)) {
            return *historical < 0 && scalar(*historical);
        }
        return scalar(std::get<domain_ids::PersistentId>(reference));
    }

    template <class Data>
    bool field(const std::string& name, Data& data, bool optional = false) const
    {
        if (!member(name, [&](Fields child) { return child.scalar(data); }, optional)) {
            return false;
        }
        // Plain signed fields use the original ILP32 int/long wire range.
        // Typed player IDs and references have their own full-width overloads.
        if constexpr (std::is_same_v<Data, std::int64_t>) {
            return data >= INT32_MIN && data <= INT32_MAX;
        }
        return true;
    }

    template <class Data, class Visitor>
    bool array(const std::string& key, std::vector<Data>& values, Visitor visit, bool optional = false) const
    {
        const auto elements = [&](Fields list) {
            if (!list.shape('[')) {
                return false;
            }
            if (writing) {
                list.node.elements.resize(values.size());
            } else {
                values.resize(list.node.elements.size());
            }
            for (std::size_t index = 0; index < values.size(); ++index) {
                auto& item = list.node.elements[index];
                if constexpr (std::is_class_v<Data> && !std::is_same_v<Data, std::string>) {
                    if (!writing) {
                        values[index].source_element.assign(item.source_element);
                    } else {
                        item.element_type = typeid(Data);
                        item.source_element = values[index].source_element;
                    }
                }
                if (!visit(Fields { item, writing }, values[index])) {
                    return false;
                }
            }
            return true;
        };
        return member(key, elements, optional);
    }

    template <class Data>
    bool sequence(const std::string& name, std::vector<Data>& values, bool optional = false) const
    {
        return array(name, values, [](Fields entry, Data& value) { return entry.scalar(value); }, optional);
    }
};

} // namespace rots::persistence_codec::detail
