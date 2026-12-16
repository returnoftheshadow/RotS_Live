#include "document.h"
#include "rots/json/json_utils.h"
#include <algorithm>
#include <utility>

namespace rots::persistence_codec::detail {
namespace {
    // Deepest accepted position of a value below the document's root object.
    constexpr unsigned MAX_DEPTH = 48;

    // Reads the value at reader's position into out_value. size is the whole source's length, for
    // offsets. Returns false on invalid syntax, a repeated key, a leading zero or nesting past
    // MAX_DEPTH, which bounds recursion.
    [[nodiscard]] bool parse(
        json::JsonReader& reader, std::size_t size, unsigned depth, Value& out_value)
    {
        const auto tail = reader.remaining();
        if (tail.empty() || depth > MAX_DEPTH) {
            return false;
        }

        out_value.begin = size - tail.size();
        bool valid = false;
        switch (tail.front()) {
        case '{': {
            out_value.kind = '{';
            const auto read_member
                = [&](const std::string& key, json::JsonReader* child, std::string*) -> bool {
                const auto inserted = out_value.fields.try_emplace(key);
                return inserted.second && parse(*child, size, depth + 1, inserted.first->second);
            };
            valid = reader.parse_object(read_member, nullptr);
            break;
        }

        case '[': {
            out_value.kind = '[';
            const auto read_element = [&](json::JsonReader* child, std::string*) -> bool {
                Value& element = out_value.elements.emplace_back();
                return parse(*child, size, depth + 1, element);
            };
            valid = reader.parse_array(read_element, nullptr);
            break;
        }

        case '"':
            out_value.kind = '"';
            valid = reader.parse_string(&out_value.text, nullptr);
            break;
        case 't':
        case 'f': {
            out_value.kind = 'b';
            bool boolean = false;
            valid = reader.parse_bool(&boolean, nullptr);
            out_value.text = "false";
            if (boolean) {
                out_value.text = "true";
            }

            break;
        }

        default: {
            out_value.kind = 'n';
            const bool negative = tail.front() == '-';
            auto digits = tail;
            if (negative) {
                digits.remove_prefix(1);
            }

            if (digits.size() > 1 && digits[0] == '0' && digits[1] >= '0' && digits[1] <= '9') {
                return false;
            }

            if (negative) {
                std::int64_t number = 0;
                valid = reader.parse_int64(&number, nullptr);
                out_value.text = std::to_string(number);
            } else {
                std::uint64_t number = 0;
                valid = reader.parse_uint64(&number, nullptr);
                out_value.unclaimed_unsigned = number > INT64_MAX;
                out_value.text = std::to_string(number);
            }

            break;
        }
        }

        out_value.end = size - reader.remaining().size();
        out_value.source_element = tail.substr(0, out_value.end - out_value.begin);
        return valid;
    }

    [[nodiscard]] std::string quote(const std::string& text)
    {
        return "\"" + json::escape_json_string(text) + "\"";
    }

    // True when kind, text, members, elements and source token all match.
    [[nodiscard]] bool equal(const Value& left, const Value& right)
    {
        if (left.source_element != right.source_element || left.kind != right.kind
            || left.text != right.text || left.fields.size() != right.fields.size()
            || left.elements.size() != right.elements.size()) {
            return false;
        }

        const auto same_member = [](const auto& first, const auto& second) -> bool {
            return first.first == second.first && equal(first.second, second.second);
        };
        return std::equal(
                   left.fields.begin(), left.fields.end(), right.fields.begin(), same_member)
            && std::equal(
                left.elements.begin(), left.elements.end(), right.elements.begin(), equal);
    }

    // The source value behind a projected element, so a moved element keeps its unknown fields.
    struct Origin {
        const Value& original; // Complete token tree with unrecognized members.
        const Value& projection; // Typed fields before the edit.
    };

    // Rewrites one document from a typed edit, keeping the bytes and unknown fields of everything
    // unchanged, including an element moved to another container.
    struct Editor {
        // Original bytes, borrowed for the duration of edit().
        std::string_view source;
        // Object tokens whose projection still matches the source, keyed by record type and token.
        std::map<std::pair<std::type_index, std::string_view>, Origin> origins;
        // Set when an edit would replace an object with a scalar; edit() then fails.
        bool lost_structure = false;

        // Records each array object whose projection still carries its source token.
        void index_elements(const Value& original, const Value& projection);
        // Appends the source bytes from begin up to end.
        void append_source(std::string& in_out_text, std::size_t begin, std::size_t end) const;
        // Returns value as JSON, rewriting its source token when one is indexed.
        [[nodiscard]] std::string emit(const Value& value);
        // Return original's bytes with the change from before to after applied. rewrite accepts any
        // kind; the other two need all three values to be objects or arrays respectively.
        [[nodiscard]] std::string rewrite_object(
            const Value& original, const Value& before, const Value& after);
        [[nodiscard]] std::string rewrite_array(
            const Value& original, const Value& before, const Value& after);
        [[nodiscard]] std::string rewrite(
            const Value& original, const Value& before, const Value& after);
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
                origins.emplace(
                    std::pair(typed.element_type, item.source_element), Origin { item, typed });
                index_elements(item, typed);
            }
        }
    }

    void Editor::append_source(std::string& in_out_text, std::size_t begin, std::size_t end) const
    {
        const auto bytes = source.substr(begin, end - begin);
        in_out_text.append(bytes);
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

        if (value.kind == '{') {
            output += '}';
        } else {
            output += ']';
        }

        return output;
    }

    // Preserve original key spelling, order, whitespace, and unknown members even
    // when an optional sibling is removed. Only punctuation next to edits can change.
    std::string Editor::rewrite_object(
        const Value& original, const Value& before, const Value& after)
    {
        std::vector<const decltype(Value::fields)::value_type*> ordered;
        for (const auto& member : original.fields) {
            ordered.push_back(&member);
        }

        std::sort(ordered.begin(), ordered.end(), [](const auto* left, const auto* right) -> bool {
            return left->second.begin < right->second.begin;
        });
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
                const auto comma = prefix.find(',');
                prefix.remove_prefix(comma + 1);
            }

            result.append(prefix);
            first = false;
            if (updated == after.fields.end()) {
                append_source(result, child.begin, child.end);
            } else if (previous == before.fields.end()
                || (updated->second.materialize && child.text != updated->second.text)) {
                result += emit(updated->second);
            } else {
                result += rewrite(child, previous->second, updated->second);
            }
        }

        for (const auto& [key, value] : after.fields) {
            const auto previous = before.fields.find(key);
            if (original.fields.count(key)
                || (!value.materialize && previous != before.fields.end()
                    && equal(previous->second, value))) {
                continue;
            }

            if (!first) {
                result += ",";
            }

            first = false;
            result += quote(key) + ":" + emit(value);
        }

        append_source(result, start, original.end);
        return result;
    }

    // Retain unrecognized and non-shared account flags in source order.
    // Removing a projected bit drops every occurrence of its name.
    [[nodiscard]] Value merge_names(const Value& original, const Value& before, const Value& after)
    {
        const auto contains = [](const Value& list, const Value& name) -> bool {
            return std::any_of(
                list.elements.begin(), list.elements.end(), [&](const Value& entry) -> bool {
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
    std::string Editor::rewrite_array(
        const Value& original, const Value& before, const Value& after)
    {
        const bool prepended = after.elements.size() > before.elements.size()
            && std::equal(before.elements.rbegin(), before.elements.rend(), after.elements.rbegin(),
                equal);
        std::size_t added = 0;
        if (prepended) {
            added = after.elements.size() - before.elements.size();
        }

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
            if (target < after.elements.size() && element.kind == after.elements[target].kind
                && element.text == after.elements[target].text) {
                retained[target] = element.source_element;
            } else {
                const std::string spelling = render(element);
                scalars[spelling].push_back(element.source_element);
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
                append_source(result, start, current.begin);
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
                const std::string spelling = render(updated);
                auto& choices = scalars[spelling];
                if (!choices.empty()) {
                    result.append(choices.back());
                    choices.pop_back();
                    continue;
                }
            }

            result += emit(updated);
        }

        std::size_t tail = original.begin + 1;
        if (!original.elements.empty()) {
            tail = original.elements.back().end;
        }

        append_source(result, tail, original.end);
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
                const Value merged = merge_names(original, before, after);
                return rewrite_array(original, original, merged);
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
    return parse(reader, source.size(), 0, out_document)
        && reader.remaining().find_first_not_of(" \r\t\n") == source.npos;
}

// The server skips an unknown field as a signed 64-bit integer, so a larger one is unreadable.
bool has_unclaimed_unsigned(const Value& value)
{
    const auto in_member = [](const auto& member) -> bool {
        return has_unclaimed_unsigned(member.second);
    };
    return value.unclaimed_unsigned
        || std::any_of(value.fields.begin(), value.fields.end(), in_member)
        || std::any_of(value.elements.begin(), value.elements.end(), has_unclaimed_unsigned);
}

std::string render(const Value& value)
{
    return Editor { }.emit(value);
}

Result<std::string> edit(
    std::string_view source, const Value& original, const Value& before, const Value& after)
{
    std::string output(source.substr(0, original.begin));
    Editor editor { source, { } };
    if (!equal(before, after)) {
        editor.index_elements(original, before);
    }

    output += editor.rewrite(original, before, after);
    if (editor.lost_structure) {
        return Result<std::string>::failure(CodecError::INVALID_RECORD);
    }

    const auto trailing = source.substr(original.end);
    output.append(trailing);
    return Result<std::string>::success(std::move(output));
}
} // namespace rots::persistence_codec::detail
