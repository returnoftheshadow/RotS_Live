#include "document.h"
#include "rots/json/json_utils.h"
#include <algorithm>

namespace rots::persistence_codec::detail {
namespace {
    // JsonReader owns tokenization. Depth bounds recursion even inside unknown fields.
    bool parse(json::JsonReader& reader, std::size_t size, unsigned depth, Value& out_value)
    {
        const auto tail = reader.remaining();
        if (tail.empty() || depth > 48) {
            return false;
        }
        out_value.begin = size - tail.size();
        bool valid = false;
        switch (tail.front()) {
        case '{':
            out_value.kind = '{';
            valid = reader.parse_object([&](const std::string& key, json::JsonReader* child, std::string*) {
                const auto inserted = out_value.fields.try_emplace(key);
                return inserted.second && parse(*child, size, depth + 1, inserted.first->second);
            },
                nullptr);
            break;
        case '[':
            out_value.kind = '[';
            valid = reader.parse_array([&](json::JsonReader* child, std::string*) {
                return parse(*child, size, depth + 1, out_value.elements.emplace_back());
            },
                nullptr);
            break;
        case '"':
            out_value.kind = '"';
            valid = reader.parse_string(&out_value.text, nullptr);
            break;
        case 't':
        case 'f': {
            out_value.kind = 'b';
            bool boolean = false;
            valid = reader.parse_bool(&boolean, nullptr);
            out_value.text = boolean ? "true" : "false";
            break;
        }
        default: {
            out_value.kind = 'n';
            const bool negative = tail.front() == '-';
            const auto digits = tail.substr(negative ? 1 : 0);
            if (digits.size() > 1 && digits[0] == '0' && digits[1] >= '0' && digits[1] <= '9') {
                return false;
            }
            std::int64_t signed_value = 0;
            std::uint64_t unsigned_value = 0;
            valid = negative ? reader.parse_int64(&signed_value, nullptr) : reader.parse_uint64(&unsigned_value, nullptr);
            out_value.unclaimed_unsigned = unsigned_value > INT64_MAX;
            out_value.text = negative ? std::to_string(signed_value) : std::to_string(unsigned_value);
            break;
        }
        }
        out_value.end = size - reader.remaining().size();
        out_value.source_element = tail.substr(0, out_value.end - out_value.begin);
        return valid;
    }

    std::string quote(const std::string& text)
    {
        return "\"" + json::escape_json_string(text) + "\"";
    }

    bool equal(const Value& left, const Value& right)
    {
        if (left.source_element != right.source_element || left.kind != right.kind || left.text != right.text || left.fields.size() != right.fields.size() || left.elements.size() != right.elements.size()) {
            return false;
        }
        return std::equal(left.fields.begin(), left.fields.end(), right.fields.begin(), [](const auto& first, const auto& second) {
            return first.first == second.first && equal(first.second, second.second);
        }) && std::equal(left.elements.begin(), left.elements.end(), right.elements.begin(), equal);
    }

    struct Origin {
        const Value& original; // Complete token tree with unrecognized members.
        const Value& projection; // Typed fields before the edit.
    };

    // A single document owns the lookup so that moving an item to a different
    // container, including a newly created follower, keeps its extension fields.
    struct Editor {
        std::string_view source; // Original bytes borrowed for the duration of edit().
        std::map<std::pair<std::type_index, std::string_view>, Origin> origins; // Only verified object tokens from this document.

        bool lost_structure = false; // A scalar replacement cannot retain object extensions.

        void index_elements(const Value& original, const Value& projection);
        std::string emit(const Value& value);
        std::string rewrite_object(const Value& original, const Value& before, const Value& after);
        std::string rewrite_array(const Value& original, const Value& before, const Value& after);
        std::string rewrite(const Value& original, const Value& before, const Value& after);
    };

    void Editor::index_elements(const Value& original, const Value& projection)
    {
        for (const auto& [key, child] : original.fields) {
            const auto known = projection.fields.find(key);
            if (known != projection.fields.end()) {
                index_elements(child, known->second);
            }
        }
        const auto count = std::min(original.elements.size(), projection.elements.size());
        for (std::size_t index = 0; index < count; ++index) {
            const auto& item = original.elements[index];
            const auto& typed = projection.elements[index];
            if (item.kind == '{' && typed.source_element == item.source_element) {
                origins.emplace(std::make_pair(typed.element_type, item.source_element), Origin { item, typed });
                index_elements(item, typed);
            }
        }
    }

    std::string Editor::emit(const Value& value)
    {
        if (!value.source_element.empty()) {
            const auto match = origins.find({ value.element_type, value.source_element });
            if (match != origins.end()) {
                return rewrite(match->second.original, match->second.projection, value);
            }
        }
        if (value.kind == '"') {
            return quote(value.text);
        }
        if (value.kind != '{' && value.kind != '[') {
            return value.text;
        }
        std::string output(1, value.kind);
        for (const auto& [key, member] : value.fields) {
            if (output.size() > 1) {
                output += ",";
            }
            output += quote(key) + ":" + emit(member);
        }
        for (const auto& item : value.elements) {
            if (output.size() > 1) {
                output += ",";
            }
            output += emit(item);
        }
        output += value.kind == '{' ? '}' : ']';
        return output;
    }

    // Preserve original key spelling, order, whitespace, and unknown members even
    // when an optional sibling is removed. Only punctuation next to edits can change.
    std::string Editor::rewrite_object(const Value& original, const Value& before, const Value& after)
    {
        std::vector<const decltype(Value::fields)::value_type*> ordered;
        for (const auto& member : original.fields) {
            ordered.push_back(&member);
        }
        std::sort(ordered.begin(), ordered.end(), [](const auto* left, const auto* right) { return left->second.begin < right->second.begin; });
        std::string result = "{";
        std::size_t start = original.begin + 1;
        bool first = true;
        for (const auto* member : ordered) {
            const auto& key = member->first;
            const auto& child = member->second;
            const auto previous = before.fields.find(key);
            const auto updated = after.fields.find(key);
            auto prefix = source.substr(start, child.begin - start);
            start = child.end;
            if (previous != before.fields.end() && updated == after.fields.end()) {
                continue;
            }
            if (first && member != ordered.front()) {
                prefix.remove_prefix(prefix.find(',') + 1);
            }
            result.append(prefix);
            first = false;
            if (updated == after.fields.end()) {
                result.append(source.substr(child.begin, child.end - child.begin));
            } else if (previous == before.fields.end() || (updated->second.materialize && child.text != updated->second.text)) {
                result += emit(updated->second);
            } else {
                result += rewrite(child, previous->second, updated->second);
            }
        }
        for (const auto& [key, value] : after.fields) {
            const auto previous = before.fields.find(key);
            if (original.fields.count(key) || (!value.materialize && previous != before.fields.end() && equal(previous->second, value))) {
                continue;
            }
            if (!first) {
                result += ",";
            }
            first = false;
            result += quote(key) + ":" + emit(value);
        }
        result.append(source.substr(start, original.end - start));
        return result;
    }

    // Retain unrecognized and non-shared account flags in source order.
    // Removing a projected bit drops every occurrence of its name.
    Value merge_names(const Value& original, const Value& before, const Value& after)
    {
        const auto contains = [](const Value& list, const Value& name) {
            return std::any_of(list.elements.begin(), list.elements.end(), [&](const Value& entry) {
                return entry.text == name.text;
            });
        };
        Value merged;
        merged.kind = '[';
        for (const auto& token : original.elements) {
            if (!contains(before, token) || contains(after, token)) {
                merged.elements.push_back(token);
            }
        }
        for (const auto& token : after.elements) {
            if (!contains(before, token)) {
                merged.elements.push_back(token);
            }
        }
        return merged;
    }

    // Elements carry their original tokens through moves and edits. Value equality
    // alone cannot distinguish two matching items with different extension fields.
    std::string Editor::rewrite_array(const Value& original, const Value& before, const Value& after)
    {
        const bool prepended = after.elements.size() > before.elements.size() && std::equal(before.elements.rbegin(), before.elements.rend(), after.elements.rbegin(), equal);
        const auto added = prepended ? after.elements.size() - before.elements.size() : 0;
        // Reserve unchanged positions before matching moved values. Equal numbers
        // can have different spellings, and equal strings can use different escapes.
        std::vector<std::string_view> retained(after.elements.size());
        std::map<std::string, std::vector<std::string_view>> scalars;
        for (std::size_t count = original.elements.size(); count > 0; --count) {
            const auto index = count - 1;
            const auto& element = original.elements[index];
            if (element.kind == '{') {
                continue;
            }
            const auto target = index + added;
            if (target < after.elements.size() && element.kind == after.elements[target].kind && element.text == after.elements[target].text) {
                retained[target] = element.source_element;
            } else {
                scalars[render(element)].push_back(element.source_element);
            }
        }
        std::string result = "[";
        std::size_t start = original.begin + 1;
        for (std::size_t index = 0; index < after.elements.size(); ++index) {
            if (index >= added && index - added < original.elements.size()) {
                if (added && index == added) {
                    result += ",";
                }
                const auto& current = original.elements[index - added];
                result.append(source.substr(start, current.begin - start));
                start = current.end;
            } else if (index) {
                result += ",";
            }
            const auto& updated = after.elements[index];
            if (!retained[index].empty()) {
                result.append(retained[index]);
                continue;
            }
            if (updated.kind != '{' && index >= added) {
                auto& choices = scalars[render(updated)];
                if (!choices.empty()) {
                    result.append(choices.back());
                    choices.pop_back();
                    continue;
                }
            }
            result += emit(updated);
        }
        const auto tail = original.elements.empty() ? original.begin + 1 : original.elements.back().end;
        result.append(source.substr(tail, original.end - tail));
        return result;
    }

    std::string Editor::rewrite(const Value& original, const Value& before, const Value& after)
    {
        if (equal(before, after)) {
            return std::string(source.substr(original.begin, original.end - original.begin));
        }
        if (original.kind == '{' && after.kind != '{') {
            // A structured color cannot be reduced to a legacy numeric slot
            // without discarding its unknown channel and slot fields.
            lost_structure = true;
            return { };
        }
        if (original.kind == '{' && before.kind == '{' && after.kind == '{') {
            return rewrite_object(original, before, after);
        }
        if (original.kind == '[' && before.kind == '[' && after.kind == '[') {
            if (original.partial_set) {
                return rewrite_array(original, original, merge_names(original, before, after));
            }
            return rewrite_array(original, before, after);
        }
        return emit(after);
    }
} // namespace

bool parse_document(std::string_view source, Value& out_document)
{
    const auto start = source.find_first_not_of(" \r\t\n");
    if (start == source.npos || source[start] != '{') {
        return false;
    }
    json::JsonReader reader(source.substr(start));
    return parse(reader, source.size(), 0, out_document) && reader.remaining().find_first_not_of(" \r\t\n") == source.npos;
}

bool has_unclaimed_unsigned(const Value& value)
{
    return value.unclaimed_unsigned
        || std::any_of(value.fields.begin(), value.fields.end(), [](const auto& member) { return has_unclaimed_unsigned(member.second); })
        || std::any_of(value.elements.begin(), value.elements.end(), has_unclaimed_unsigned);
}

std::string render(const Value& value)
{
    return Editor { }.emit(value);
}

Result<std::string> edit(std::string_view source, const Value& original, const Value& before, const Value& after)
{
    std::string output(source.substr(0, original.begin));
    Editor editor { source, { } };
    if (!equal(before, after)) {
        editor.index_elements(original, before);
    }
    output += editor.rewrite(original, before, after);
    if (editor.lost_structure) {
        return Result<std::string>::failure(CodecError::InvalidRecord);
    }
    output.append(source.substr(original.end));
    return Result<std::string>::success(std::move(output));
}
} // namespace rots::persistence_codec::detail
