#include "document.h"
#include "rots/json/json_text.h"
#include "rots/json/json_utils.h"
#include <algorithm>
#include <utility>

namespace rots::persistence_codec::detail {
namespace {
    // Deepest accepted position of a value below the document's root object.
    constexpr unsigned MAX_DEPTH = 48;
    // Extra byte headroom reserved beyond source size when rewriting an edited document.
    constexpr std::size_t EDIT_OUTPUT_HEADROOM = 64;

    // One value to read from the document. A callback captures only a reference to this, which
    // std::function holds without allocating.
    struct ValueRead {
        std::string_view source; // The whole document, which token offsets count from.
        unsigned depth; // Levels below the document's root object.
        Value& value; // Empty value that receives the result.
    };

    // Returns the offset in source of the reader's next byte. Precondition: the reader's input runs
    // to the end of source.
    [[nodiscard]] std::size_t next_offset(const json::JsonReader& reader, std::string_view source)
    {
        return source.size() - reader.remaining().size();
    }

    // Reads the value at the reader's cursor into read.value. Beyond what JsonReader refuses, fails
    // on a repeated object key, a leading zero, or a value deeper than MAX_DEPTH.
    [[nodiscard]] json::JsonStatus read_value(json::JsonReader& reader, const ValueRead& read);

    // Reads an object and refuses a repeated key.
    [[nodiscard]] json::JsonStatus read_object(json::JsonReader& reader, const ValueRead& read)
    {
        const auto read_member
            = [&read](std::string_view key, json::JsonReader& member_reader) -> json::JsonStatus {
            Value& member = read.value.fields.push_unchecked(std::string(key));
            const ValueRead member_read { read.source, read.depth + 1, member };
            return read_value(member_reader, member_read);
        };
        json::JsonStatus status = reader.parse_object(read_member);
        if (status && !read.value.fields.check_unique()) {
            return json::callback_failure("Object repeats a key.");
        }

        return status;
    }

    // Reads an array.
    [[nodiscard]] json::JsonStatus read_array(json::JsonReader& reader, const ValueRead& read)
    {
        const auto read_element = [&read](json::JsonReader& element_reader) -> json::JsonStatus {
            Value& element = read.value.elements.emplace_back();
            const ValueRead element_read { read.source, read.depth + 1, element };
            return read_value(element_reader, element_read);
        };
        return reader.parse_array(read_element);
    }

    // Reads a boolean and keeps it as text.
    [[nodiscard]] json::JsonStatus read_boolean(json::JsonReader& reader, Value& out_value)
    {
        bool is_true = false;
        json::JsonStatus status = json::assign_parsed(reader.parse_bool(), is_true);
        if (is_true) {
            out_value.text.assign("true");
        } else {
            out_value.text.assign("false");
        }

        return status;
    }

    // Reads an integer from INT64_MIN to UINT64_MAX and keeps it as its shortest text. Refuses a
    // leading zero.
    [[nodiscard]] json::JsonStatus read_integer(json::JsonReader& reader, Value& out_value)
    {
        std::string_view digits = reader.remaining();
        const bool negative = digits.front() == '-';
        if (negative) {
            digits.remove_prefix(1);
        }

        if (digits.size() > 1 && digits[0] == '0' && json::is_ascii_digit(digits[1])) {
            return json::callback_failure("Integer starts with a zero.");
        }

        if (negative) {
            std::int64_t number = 0;
            json::JsonStatus status = json::assign_parsed(reader.parse_int64(), number);
            assign_integer_text(out_value.text, number);
            return status;
        }

        std::uint64_t number = 0;
        json::JsonStatus status = json::assign_parsed(reader.parse_uint64(), number);
        out_value.unclaimed_unsigned = number > static_cast<std::uint64_t>(INT64_MAX);
        assign_integer_text(out_value.text, number);
        return status;
    }

    // Sets the value's kind from its first byte and reads it. Precondition: input remains.
    [[nodiscard]] json::JsonStatus read_by_kind(json::JsonReader& reader, const ValueRead& read)
    {
        Value& value = read.value;
        switch (reader.remaining().front()) {
        case '{':
            value.kind = '{';
            return read_object(reader, read);
        case '[':
            value.kind = '[';
            return read_array(reader, read);
        case '"':
            value.kind = '"';
            return json::assign_parsed(reader.parse_string(), value.text);
        case 't':
        case 'f':
            value.kind = 'b';
            return read_boolean(reader, value);
        default:
            value.kind = 'n';
            return read_integer(reader, value);
        }
    }

    json::JsonStatus read_value(json::JsonReader& reader, const ValueRead& read)
    {
        if (reader.remaining().empty()) {
            return json::callback_failure("Expected a value.");
        }

        if (read.depth > MAX_DEPTH) {
            return json::callback_failure("Value is nested too deeply.");
        }

        Value& value = read.value;
        value.begin = next_offset(reader, read.source);
        json::JsonStatus status = read_by_kind(reader, read);
        value.end = next_offset(reader, read.source);
        value.source_element = read.source.substr(value.begin, value.end - value.begin);
        return status;
    }

    // Returns text without the leading characters json::is_json_edge_whitespace() accepts.
    [[nodiscard]] std::string_view skip_edge_whitespace(std::string_view text)
    {
        const auto first_kept
            = std::find_if_not(text.begin(), text.end(), json::is_json_edge_whitespace);
        const std::size_t skipped = static_cast<std::size_t>(first_kept - text.begin());
        return text.substr(skipped);
    }

    // True when kind, text, members, elements and source token all match.
    [[nodiscard]] bool equal(const Value& left, const Value& right)
    {
        if (left.source_element != right.source_element || left.kind != right.kind
            || left.text != right.text || left.fields.size() != right.fields.size()
            || left.elements.size() != right.elements.size()) {
            return false;
        }

        if (!left.fields.empty()) {
            for (const FieldEntry& entry : left.fields) {
                const std::string& entry_key = entry.key();
                const auto other = right.fields.find(entry_key);
                if (other == right.fields.end()) {
                    return false;
                }

                const Value& left_value = entry.value();
                const Value& right_value = other->value();
                if (!equal(left_value, right_value)) {
                    return false;
                }
            }
        }

        return std::equal(
            left.elements.begin(), left.elements.end(), right.elements.begin(), equal);
    }

    // The source value behind a projected element, so a moved element keeps its unknown fields.
    struct Origin {
        std::type_index type; // Record DTO type scoping token matches to the same schema.
        std::string_view token; // Original JSON slice identifying the source object element.
        const Value* original; // Complete token tree with unrecognized members.
        const Value* projection; // Typed fields before the edit.
    };

    // Rewrites one document from a typed edit, keeping the bytes and unknown fields of everything
    // unchanged, including an element moved to another container.
    struct Editor {
        std::string_view source; // Original bytes, borrowed for the duration of edit().
        std::vector<Origin> origins; // Matched array objects sorted by (type, token).
        bool lost_structure = false; // Set when an edit would replace an object with a scalar.

        // Records each array object whose projection still carries its source token.
        void collect_elements(const Value& original, const Value& projection);
        // Collects matching array objects and sorts origins so find_origin can binary-search.
        void index_elements(const Value& original, const Value& projection);
        // Binary-searches origins for (type, token). Precondition: index_elements() has run.
        [[nodiscard]] const Origin* find_origin(
            std::type_index type, std::string_view token) const noexcept;
        // Appends the source bytes from begin up to end.
        void append_source(std::string& out_text, std::size_t begin, std::size_t end) const;
        // Appends value as JSON into out_text, rewriting its source token when indexed.
        void emit_into(std::string& out_text, const Value& value);
        // Appends original's object bytes with the edit from before to after. Precondition: all
        // three values are objects.
        void rewrite_object_into(
            std::string& out_text, const Value& original, const Value& before,
            const Value& after);
        // Appends original's array bytes with the edit from before to after. Precondition: all
        // three values are arrays.
        void rewrite_array_into(
            std::string& out_text, const Value& original, const Value& before,
            const Value& after);
        // Appends original's bytes with the edit from before to after. Accepts any Value kind.
        void rewrite_into(
            std::string& out_text, const Value& original, const Value& before,
            const Value& after);
    };

    void Editor::collect_elements(const Value& original, const Value& projection)
    {
        for (const FieldEntry& member : original.fields) {
            const std::string& member_key = member.key();
            const auto known = projection.fields.find(member_key);
            if (known != projection.fields.end()) {
                const Value& original_child = member.value();
                const Value& projected_child = known->value();
                collect_elements(original_child, projected_child);
            }
        }

        const std::size_t count = std::min(original.elements.size(), projection.elements.size());
        for (std::size_t index = 0; index < count; ++index) {
            const Value& item = original.elements[index];
            const Value& typed = projection.elements[index];
            if (item.kind == '{' && typed.source_element == item.source_element) {
                origins.push_back(
                    Origin { typed.element_type, item.source_element, &item, &typed });
                collect_elements(item, typed);
            }
        }
    }

    void Editor::index_elements(const Value& original, const Value& projection)
    {
        collect_elements(original, projection);
        std::sort(origins.begin(), origins.end(),
            [](const Origin& left, const Origin& right) -> bool {
                if (left.type != right.type) {
                    return left.type < right.type;
                }

                return left.token < right.token;
            });
    }

    const Origin* Editor::find_origin(std::type_index type, std::string_view token) const noexcept
    {
        const std::pair target(type, token);
        const auto match = std::lower_bound(origins.begin(), origins.end(), target,
            [](const Origin& entry,
                const std::pair<std::type_index, std::string_view>& key) -> bool {
                if (entry.type != key.first) {
                    return entry.type < key.first;
                }

                return entry.token < key.second;
            });
        if (match != origins.end() && match->type == type && match->token == token) {
            return &(*match);
        }

        return nullptr;
    }

    void Editor::append_source(std::string& out_text, std::size_t begin, std::size_t end) const
    {
        const std::string_view bytes = source.substr(begin, end - begin);
        out_text.append(bytes);
    }

    // Returns pointers to fields sorted lexicographically by key so emitted JSON stays canonical
    // even though FieldMap stores entries in insertion order.
    [[nodiscard]] std::vector<const FieldEntry*> sorted_members(const FieldMap& fields)
    {
        std::vector<const FieldEntry*> ordered;
        ordered.reserve(fields.size());
        for (const FieldEntry& member : fields) {
            ordered.push_back(&member);
        }

        if (ordered.size() > 1) {
            std::sort(ordered.begin(), ordered.end(),
                [](const FieldEntry* left, const FieldEntry* right) -> bool {
                    return left->key() < right->key();
                });
        }

        return ordered;
    }

    void Editor::emit_into(std::string& out_text, const Value& value)
    {
        if (!value.source_element.empty() && !origins.empty()) {
            const Origin* match = find_origin(value.element_type, value.source_element);
            if (match != nullptr) {
                rewrite_into(out_text, *match->original, *match->projection, value);
                return;
            }
        }

        if (value.kind == '"') {
            json::append_quoted_json(out_text, value.text);
            return;
        }

        if (value.kind != '{' && value.kind != '[') {
            out_text.append(value.text);
            return;
        }

        out_text.push_back(value.kind);
        bool first = true;
        if (!value.fields.empty()) {
            const std::vector<const FieldEntry*> ordered = sorted_members(value.fields);
            for (const FieldEntry* member : ordered) {
                if (!first) {
                    out_text.push_back(',');
                }

                first = false;
                const std::string& member_key = member->key();
                const Value& member_value = member->value();
                json::append_quoted_json(out_text, member_key);
                out_text.push_back(':');
                emit_into(out_text, member_value);
            }
        }

        for (const Value& item : value.elements) {
            if (!first) {
                out_text.push_back(',');
            }

            first = false;
            emit_into(out_text, item);
        }

        if (value.kind == '{') {
            out_text.push_back('}');
        } else {
            out_text.push_back(']');
        }
    }

    // Preserve original key spelling, order, whitespace, and unknown members even
    // when an optional sibling is removed. Only punctuation next to edits can change.
    void Editor::rewrite_object_into(std::string& out_text, const Value& original,
        const Value& before, const Value& after)
    {
        std::vector<const FieldEntry*> ordered;
        ordered.reserve(original.fields.size());
        for (const FieldEntry& member : original.fields) {
            ordered.push_back(&member);
        }

        std::sort(ordered.begin(), ordered.end(),
            [](const FieldEntry* left, const FieldEntry* right) -> bool {
                return left->value().begin < right->value().begin;
            });
        out_text.push_back('{');
        std::size_t start = original.begin + 1;
        bool first = true;
        for (const FieldEntry* member : ordered) {
            const std::string& member_key = member->key();
            const Value& child = member->value();
            const auto previous = before.fields.find(member_key);
            const auto updated = after.fields.find(member_key);
            std::string_view prefix = source.substr(start, child.begin - start);
            start = child.end;
            if (previous != before.fields.end() && updated == after.fields.end()) {
                continue;
            }

            if (first && member != ordered.front()) {
                const std::size_t comma = prefix.find(',');
                prefix.remove_prefix(comma + 1);
            }

            out_text.append(prefix);
            first = false;
            if (updated == after.fields.end()) {
                append_source(out_text, child.begin, child.end);
            } else {
                const Value& updated_value = updated->value();
                const bool replace_materialized
                    = updated_value.materialize && child.text != updated_value.text;
                if (previous == before.fields.end() || replace_materialized) {
                    emit_into(out_text, updated_value);
                } else {
                    const Value& previous_value = previous->value();
                    rewrite_into(out_text, child, previous_value, updated_value);
                }
            }
        }

        const std::vector<const FieldEntry*> appended = sorted_members(after.fields);
        for (const FieldEntry* member : appended) {
            const std::string& member_key = member->key();
            const Value& member_value = member->value();
            const auto previous = before.fields.find(member_key);
            if (original.fields.count(member_key) != 0) {
                continue;
            }

            if (!member_value.materialize && previous != before.fields.end()) {
                const Value& previous_value = previous->value();
                if (equal(previous_value, member_value)) {
                    continue;
                }
            }

            if (!first) {
                out_text.push_back(',');
            }

            first = false;
            json::append_quoted_json(out_text, member_key);
            out_text.push_back(':');
            emit_into(out_text, member_value);
        }

        append_source(out_text, start, original.end);
    }

    // Retain unrecognized and non-shared account flags in source order.
    // Removing a projected bit drops every occurrence of its name.
    [[nodiscard]] Value merge_names(const Value& original, const Value& before, const Value& after)
    {
        const auto contains = [](const Value& list, const Value& name) -> bool {
            return std::any_of(list.elements.begin(), list.elements.end(),
                [&](const Value& entry) -> bool { return entry.text == name.text; });
        };
        Value merged;
        merged.kind = '[';
        for (const Value& token : original.elements) {
            const bool was_present = contains(before, token);
            if (!was_present) {
                merged.elements.push_back(token);
                continue;
            }

            if (contains(after, token)) {
                merged.elements.push_back(token);
            }
        }

        for (const Value& token : after.elements) {
            if (!contains(before, token)) {
                merged.elements.push_back(token);
            }
        }

        return merged;
    }

    // Elements carry their original tokens through moves and edits. Value equality
    // alone cannot distinguish two matching items with different extension fields.
    void Editor::rewrite_array_into(std::string& out_text, const Value& original,
        const Value& before, const Value& after)
    {
        bool prepended = false;
        if (after.elements.size() > before.elements.size()) {
            prepended = std::equal(
                before.elements.rbegin(), before.elements.rend(), after.elements.rbegin(), equal);
        }

        std::size_t added = 0;
        if (prepended) {
            added = after.elements.size() - before.elements.size();
        }

        // Reserve unchanged positions before matching moved values. Equal numbers
        // can have different spellings, and equal strings can use different escapes.
        // Linear vector scan avoids map node allocations on typical small scalar arrays.
        std::vector<std::string_view> retained(after.elements.size());
        std::vector<std::pair<std::string, std::vector<std::string_view>>> scalars;
        const auto find_scalar = [&scalars](std::string_view spelling)
            -> decltype(scalars.begin()) {
            return std::find_if(scalars.begin(), scalars.end(),
                [spelling](const auto& entry) -> bool { return entry.first == spelling; });
        };
        for (std::size_t count = original.elements.size(); count > 0; --count) {
            const std::size_t index = count - 1;
            const Value& element = original.elements[index];
            if (element.kind == '{') {
                continue;
            }

            const std::size_t target = index + added;
            if (target < after.elements.size() && element.kind == after.elements[target].kind
                && element.text == after.elements[target].text) {
                retained[target] = element.source_element;
            } else {
                const std::string spelling = render(element);
                const auto found = find_scalar(spelling);
                if (found == scalars.end()) {
                    scalars.push_back({ spelling, { element.source_element } });
                } else {
                    found->second.push_back(element.source_element);
                }
            }
        }

        out_text.push_back('[');
        std::size_t start = original.begin + 1;
        for (std::size_t index = 0; index < after.elements.size(); ++index) {
            if (index >= added && index - added < original.elements.size()) {
                if (added != 0 && index == added) {
                    out_text.push_back(',');
                }

                const Value& current = original.elements[index - added];
                append_source(out_text, start, current.begin);
                start = current.end;
            } else if (index != 0) {
                out_text.push_back(',');
            }

            const Value& updated = after.elements[index];
            if (!retained[index].empty()) {
                out_text.append(retained[index]);
                continue;
            }

            if (updated.kind != '{' && index >= added) {
                const std::string spelling = render(updated);
                const auto found = find_scalar(spelling);
                if (found != scalars.end() && !found->second.empty()) {
                    out_text.append(found->second.back());
                    found->second.pop_back();
                    continue;
                }
            }

            emit_into(out_text, updated);
        }

        std::size_t tail = original.begin + 1;
        if (!original.elements.empty()) {
            tail = original.elements.back().end;
        }

        append_source(out_text, tail, original.end);
    }

    void Editor::rewrite_into(std::string& out_text, const Value& original, const Value& before,
        const Value& after)
    {
        if (equal(before, after)) {
            append_source(out_text, original.begin, original.end);
            return;
        }

        if (original.kind == '{' && after.kind != '{') {
            // A structured color cannot be reduced to a legacy numeric slot
            // without discarding its unknown channel and slot fields.
            lost_structure = true;
            return;
        }

        if (original.kind == '{' && before.kind == '{' && after.kind == '{') {
            rewrite_object_into(out_text, original, before, after);
            return;
        }

        if (original.kind == '[' && before.kind == '[' && after.kind == '[') {
            if (original.partial_set) {
                const Value merged = merge_names(original, before, after);
                rewrite_array_into(out_text, original, original, merged);
                return;
            }

            rewrite_array_into(out_text, original, before, after);
            return;
        }

        emit_into(out_text, after);
    }
} // namespace

bool parse_document(std::string_view source, Value& out_document)
{
    const std::string_view document = skip_edge_whitespace(source);
    if (document.empty() || document.front() != '{') {
        return false;
    }

    json::JsonReader reader(document);
    const json::JsonStatus status = read_value(reader, ValueRead { source, 0, out_document });
    if (!status) {
        return false;
    }

    return skip_edge_whitespace(reader.remaining()).empty();
}

// The server skips an unknown field as a signed 64-bit integer, so a larger one is unreadable.
bool has_unclaimed_unsigned(const Value& value)
{
    if (value.unclaimed_unsigned) {
        return true;
    }

    const auto in_member = [](const FieldEntry& member) -> bool {
        const Value& member_value = member.value();
        return has_unclaimed_unsigned(member_value);
    };
    const bool in_fields = std::any_of(value.fields.begin(), value.fields.end(), in_member);
    if (in_fields) {
        return true;
    }

    return std::any_of(value.elements.begin(), value.elements.end(), has_unclaimed_unsigned);
}

std::string render(const Value& value)
{
    std::string output;
    Editor editor;
    editor.emit_into(output, value);
    return output;
}

Result<std::string> edit(
    std::string_view source, const Value& original, const Value& before, const Value& after)
{
    std::string output;
    output.reserve(source.size() + EDIT_OUTPUT_HEADROOM);
    const std::string_view leading = source.substr(0, original.begin);
    output.append(leading);
    Editor editor { source, { }, false };
    if (!equal(before, after)) {
        editor.index_elements(original, before);
    }

    editor.rewrite_into(output, original, before, after);
    if (editor.lost_structure) {
        return Result<std::string>::failure(CodecError::INVALID_RECORD);
    }

    const std::string_view trailing = source.substr(original.end);
    output.append(trailing);
    return Result<std::string>::success(std::move(output));
}

void assign_signed_integer_text(std::string& out_text, std::int64_t value)
{
    out_text.clear();
    json::append_integer_text(out_text, value);
}

void assign_unsigned_integer_text(std::string& out_text, std::uint64_t value)
{
    out_text.clear();
    json::append_integer_text(out_text, value);
}
} // namespace rots::persistence_codec::detail
