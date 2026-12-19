#include "document.h"
#include <algorithm>
#include <charconv>
#include <utility>

namespace rots::persistence_codec::detail {
namespace {
    // Deepest accepted position of a value below the document's root object.
    constexpr unsigned MAX_DEPTH = 48;

    inline bool is_ws(char ch) noexcept
    {
        return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r';
    }

    inline bool is_digit(char ch) noexcept
    {
        return ch >= '0' && ch <= '9';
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

    inline char hex_digit(unsigned int value) noexcept
    {
        return static_cast<char>(value < 10 ? ('0' + value) : ('a' + (value - 10)));
    }

    // Appends JSON-quoted and escaped text directly to out without intermediate strings.
    void append_quoted(std::string& out, std::string_view text)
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
                char esc[6] = { '\\', 'u', '0', '0', hex_digit((byte >> 4) & 0x0fu),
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

    // Direct recursive-descent JSON parser over std::string_view without std::function or
    // per-character string appends.
    struct FastParser {
        const char* data;
        std::size_t size;
        std::size_t pos;

        void skip_ws() noexcept
        {
            while (pos < size && is_ws(data[pos])) {
                ++pos;
            }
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
                    return true;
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

        [[nodiscard]] bool parse_value(unsigned depth, Value& out_value)
        {
            if (pos >= size || depth > MAX_DEPTH) {
                return false;
            }

            const std::size_t begin = pos;
            out_value.begin = begin;
            bool valid = false;
            const char first = data[pos];
            switch (first) {
            case '{': {
                out_value.kind = '{';
                ++pos;
                bool first_member = true;
                while (true) {
                    skip_ws();
                    if (pos >= size) {
                        return false;
                    }
                    if (data[pos] == '}') {
                        ++pos;
                        valid = out_value.fields.check_unique();
                        break;
                    }
                    if (!first_member) {
                        if (data[pos] != ',') {
                            return false;
                        }
                        ++pos;
                        skip_ws();
                    }
                    std::string key;
                    if (!parse_string(key)) {
                        return false;
                    }
                    skip_ws();
                    if (pos >= size || data[pos] != ':') {
                        return false;
                    }
                    ++pos;
                    skip_ws();
                    Value& child = out_value.fields.push_unsorted(std::move(key));
                    if (!parse_value(depth + 1, child)) {
                        return false;
                    }
                    first_member = false;
                }
                break;
            }

            case '[': {
                out_value.kind = '[';
                ++pos;
                bool first_elem = true;
                while (true) {
                    skip_ws();
                    if (pos >= size) {
                        return false;
                    }
                    if (data[pos] == ']') {
                        ++pos;
                        valid = true;
                        break;
                    }
                    if (!first_elem) {
                        if (data[pos] != ',') {
                            return false;
                        }
                        ++pos;
                        skip_ws();
                    }
                    Value& element = out_value.elements.emplace_back();
                    if (!parse_value(depth + 1, element)) {
                        return false;
                    }
                    first_elem = false;
                }
                break;
            }

            case '"':
                out_value.kind = '"';
                valid = parse_string(out_value.text);
                break;

            case 't':
                out_value.kind = 'b';
                if (pos + 4 <= size && std::string_view(data + pos, 4) == "true") {
                    pos += 4;
                    out_value.text.assign("true", 4);
                    valid = true;
                }
                break;

            case 'f':
                out_value.kind = 'b';
                if (pos + 5 <= size && std::string_view(data + pos, 5) == "false") {
                    pos += 5;
                    out_value.text.assign("false", 5);
                    valid = true;
                }
                break;

            default: {
                out_value.kind = 'n';
                const bool negative = (first == '-');
                std::size_t digit_start = pos;
                if (negative) {
                    ++digit_start;
                }
                if (digit_start >= size || !is_digit(data[digit_start])) {
                    return false;
                }
                std::size_t digit_end = digit_start;
                while (digit_end < size && is_digit(data[digit_end])) {
                    ++digit_end;
                }
                if (digit_end - digit_start > 1 && data[digit_start] == '0') {
                    return false;
                }
                const char* const num_begin = data + pos;
                const char* const num_end = data + digit_end;
                if (negative) {
                    std::int64_t number = 0;
                    const auto res = std::from_chars(num_begin, num_end, number);
                    if (res.ec != std::errc() || res.ptr != num_end) {
                        return false;
                    }
                    assign_integer_text(out_value.text, number);
                    valid = true;
                } else {
                    std::uint64_t number = 0;
                    const auto res = std::from_chars(num_begin, num_end, number);
                    if (res.ec != std::errc() || res.ptr != num_end) {
                        return false;
                    }
                    out_value.unclaimed_unsigned = number > static_cast<std::uint64_t>(INT64_MAX);
                    assign_integer_text(out_value.text, number);
                    valid = true;
                }
                pos = digit_end;
                break;
            }
            }

            out_value.end = pos;
            out_value.source_element = std::string_view(data + begin, pos - begin);
            return valid;
        }
    };

    // True when kind, text, members, elements and source token all match.
    [[nodiscard]] bool equal(const Value& left, const Value& right)
    {
        if (left.source_element != right.source_element || left.kind != right.kind
            || left.text != right.text || left.fields.size() != right.fields.size()
            || left.elements.size() != right.elements.size()) {
            return false;
        }

        if (!left.fields.empty()) {
            for (const auto& entry : left.fields) {
                const auto other = right.fields.find(entry.first);
                if (other == right.fields.end() || !equal(entry.second, other->second)) {
                    return false;
                }
            }
        }
        return std::equal(
            left.elements.begin(), left.elements.end(), right.elements.begin(), equal);
    }

    // The source value behind a projected element, so a moved element keeps its unknown fields.
    struct Origin {
        std::type_index type;
        std::string_view token;
        const Value* original; // Complete token tree with unrecognized members.
        const Value* projection; // Typed fields before the edit.
    };

    // Rewrites one document from a typed edit, keeping the bytes and unknown fields of everything
    // unchanged, including an element moved to another container.
    struct Editor {
        // Original bytes, borrowed for the duration of edit().
        std::string_view source;
        // Object tokens whose projection still matches the source, sorted by (type, token).
        std::vector<Origin> origins;
        // Set when an edit would replace an object with a scalar; edit() then fails.
        bool lost_structure = false;

        // Records each array object whose projection still carries its source token.
        void collect_elements(const Value& original, const Value& projection);
        void index_elements(const Value& original, const Value& projection);
        [[nodiscard]] const Origin* find_origin(
            std::type_index type, std::string_view token) const noexcept;
        // Appends the source bytes from begin up to end.
        void append_source(std::string& in_out_text, std::size_t begin, std::size_t end) const;
        // Appends value as JSON into out, rewriting its source token when one is indexed.
        void emit_into(std::string& out, const Value& value);
        // Appends original's bytes with the change from before to after applied.
        void rewrite_object_into(
            std::string& out, const Value& original, const Value& before, const Value& after);
        void rewrite_array_into(
            std::string& out, const Value& original, const Value& before, const Value& after);
        void rewrite_into(
            std::string& out, const Value& original, const Value& before, const Value& after);
    };

    void Editor::collect_elements(const Value& original, const Value& projection)
    {
        for (const auto& [key, child] : original.fields) {
            const auto known = projection.fields.find(key);
            if (known != projection.fields.end()) {
                collect_elements(child, known->second);
            }
        }

        const auto count = std::min(original.elements.size(), projection.elements.size());
        for (std::size_t index = 0; index < count; ++index) {
            const auto& item = original.elements[index];
            const auto& typed = projection.elements[index];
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
        std::sort(origins.begin(), origins.end(), [](const Origin& left, const Origin& right) {
            if (left.type != right.type) {
                return left.type < right.type;
            }
            return left.token < right.token;
        });
    }

    const Origin* Editor::find_origin(std::type_index type, std::string_view token) const noexcept
    {
        const auto pos = std::lower_bound(origins.begin(), origins.end(), std::pair(type, token),
            [](const Origin& entry, const std::pair<std::type_index, std::string_view>& target) {
                if (entry.type != target.first) {
                    return entry.type < target.first;
                }
                return entry.token < target.second;
            });
        if (pos != origins.end() && pos->type == type && pos->token == token) {
            return &(*pos);
        }
        return nullptr;
    }

    void Editor::append_source(std::string& in_out_text, std::size_t begin, std::size_t end) const
    {
        const auto bytes = source.substr(begin, end - begin);
        in_out_text.append(bytes);
    }

    void Editor::emit_into(std::string& out, const Value& value)
    {
        if (!value.source_element.empty() && !origins.empty()) {
            const Origin* match = find_origin(value.element_type, value.source_element);
            if (match != nullptr) {
                rewrite_into(out, *match->original, *match->projection, value);
                return;
            }
        }

        if (value.kind == '"') {
            append_quoted(out, value.text);
            return;
        }

        if (value.kind != '{' && value.kind != '[') {
            out.append(value.text);
            return;
        }

        out.push_back(value.kind);
        bool first = true;
        if (!value.fields.empty()) {
            std::vector<const FieldEntry*> ordered;
            ordered.reserve(value.fields.size());
            for (const auto& member : value.fields) {
                ordered.push_back(&member);
            }
            if (ordered.size() > 1) {
                std::sort(ordered.begin(), ordered.end(),
                    [](const FieldEntry* left, const FieldEntry* right) -> bool {
                        return left->first < right->first;
                    });
            }
            for (const FieldEntry* member : ordered) {
                if (!first) {
                    out.push_back(',');
                }
                first = false;
                append_quoted(out, member->first);
                out.push_back(':');
                emit_into(out, member->second);
            }
        }

        for (const auto& item : value.elements) {
            if (!first) {
                out.push_back(',');
            }
            first = false;
            emit_into(out, item);
        }

        out.push_back(value.kind == '{' ? '}' : ']');
    }

    // Preserve original key spelling, order, whitespace, and unknown members even
    // when an optional sibling is removed. Only punctuation next to edits can change.
    void Editor::rewrite_object_into(
        std::string& out, const Value& original, const Value& before, const Value& after)
    {
        std::vector<const FieldEntry*> ordered;
        ordered.reserve(original.fields.size());
        for (const auto& member : original.fields) {
            ordered.push_back(&member);
        }

        std::sort(ordered.begin(), ordered.end(), [](const auto* left, const auto* right) -> bool {
            return left->second.begin < right->second.begin;
        });
        out.push_back('{');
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

            out.append(prefix);
            first = false;
            if (updated == after.fields.end()) {
                append_source(out, child.begin, child.end);
            } else if (previous == before.fields.end()
                || (updated->second.materialize && child.text != updated->second.text)) {
                emit_into(out, updated->second);
            } else {
                rewrite_into(out, child, previous->second, updated->second);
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
                out.push_back(',');
            }

            first = false;
            append_quoted(out, key);
            out.push_back(':');
            emit_into(out, value);
        }

        append_source(out, start, original.end);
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
    void Editor::rewrite_array_into(
        std::string& out, const Value& original, const Value& before, const Value& after)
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
        std::vector<std::pair<std::string, std::vector<std::string_view>>> scalars;
        const auto find_scalar = [&scalars](std::string_view spelling) {
            return std::find_if(scalars.begin(), scalars.end(),
                [spelling](const auto& entry) { return entry.first == spelling; });
        };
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
                auto found = find_scalar(spelling);
                if (found == scalars.end()) {
                    scalars.push_back({ spelling, { element.source_element } });
                } else {
                    found->second.push_back(element.source_element);
                }
            }
        }

        out.push_back('[');
        std::size_t start = original.begin + 1;
        for (std::size_t index = 0; index < after.elements.size(); ++index) {
            if (index >= added && index - added < original.elements.size()) {
                if (added && index == added) {
                    out.push_back(',');
                }

                const auto& current = original.elements[index - added];
                append_source(out, start, current.begin);
                start = current.end;
            } else if (index) {
                out.push_back(',');
            }

            const auto& updated = after.elements[index];
            if (!retained[index].empty()) {
                out.append(retained[index]);
                continue;
            }

            if (updated.kind != '{' && index >= added) {
                const std::string spelling = render(updated);
                auto found = find_scalar(spelling);
                if (found != scalars.end() && !found->second.empty()) {
                    out.append(found->second.back());
                    found->second.pop_back();
                    continue;
                }
            }

            emit_into(out, updated);
        }

        std::size_t tail = original.begin + 1;
        if (!original.elements.empty()) {
            tail = original.elements.back().end;
        }

        append_source(out, tail, original.end);
    }

    void Editor::rewrite_into(
        std::string& out, const Value& original, const Value& before, const Value& after)
    {
        if (equal(before, after)) {
            append_source(out, original.begin, original.end);
            return;
        }

        if (original.kind == '{' && after.kind != '{') {
            // A structured color cannot be reduced to a legacy numeric slot
            // without discarding its unknown channel and slot fields.
            lost_structure = true;
            return;
        }

        if (original.kind == '{' && before.kind == '{' && after.kind == '{') {
            rewrite_object_into(out, original, before, after);
            return;
        }

        if (original.kind == '[' && before.kind == '[' && after.kind == '[') {
            if (original.partial_set) {
                const Value merged = merge_names(original, before, after);
                rewrite_array_into(out, original, original, merged);
                return;
            }

            rewrite_array_into(out, original, before, after);
            return;
        }

        emit_into(out, after);
    }
} // namespace

bool parse_document(std::string_view source, Value& out_document)
{
    FastParser parser { source.data(), source.size(), 0 };
    parser.skip_ws();
    if (parser.pos >= parser.size || parser.data[parser.pos] != '{') {
        return false;
    }

    if (!parser.parse_value(0, out_document)) {
        return false;
    }

    parser.skip_ws();
    return parser.pos == parser.size;
}

// The server skips an unknown field as a signed 64-bit integer, so a larger one is unreadable.
bool has_unclaimed_unsigned(const Value& value)
{
    const auto in_member = [](const FieldEntry& member) -> bool {
        return has_unclaimed_unsigned(member.second);
    };
    return value.unclaimed_unsigned
        || std::any_of(value.fields.begin(), value.fields.end(), in_member)
        || std::any_of(value.elements.begin(), value.elements.end(), has_unclaimed_unsigned);
}

// Zero-allocation check that every value below the root object sits at depth <= MAX_DEPTH.
bool within_max_depth(std::string_view source) noexcept
{
    const char* const data = source.data();
    const std::size_t size = source.size();
    unsigned containers = 0;
    for (std::size_t i = 0; i < size; ++i) {
        const char ch = data[i];
        if (ch == '"') {
            if (containers > MAX_DEPTH) {
                return false;
            }
            bool closed = false;
            ++i;
            while (i < size) {
                const char s = data[i];
                if (s == '\\') {
                    ++i;
                } else if (s == '"') {
                    closed = true;
                    break;
                }
                ++i;
            }
            if (!closed) {
                return false;
            }
            continue;
        }
        if (ch == '{' || ch == '[') {
            if (containers > MAX_DEPTH) {
                return false;
            }
            ++containers;
        } else if (ch == '}' || ch == ']') {
            if (containers == 0) {
                return false;
            }
            --containers;
        } else if (ch == '-' || is_digit(ch) || ch == 't' || ch == 'f' || ch == 'n') {
            if (containers > MAX_DEPTH) {
                return false;
            }
            while (i + 1 < size && (is_digit(data[i + 1]) || (data[i + 1] >= 'a' && data[i + 1] <= 'z'))) {
                ++i;
            }
        }
    }
    return containers == 0;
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
    output.reserve(source.size() + 64);
    output.append(source.substr(0, original.begin));
    Editor editor { source, { }, false };
    if (!equal(before, after)) {
        editor.index_elements(original, before);
    }

    editor.rewrite_into(output, original, before, after);
    if (editor.lost_structure) {
        return Result<std::string>::failure(CodecError::INVALID_RECORD);
    }

    const auto trailing = source.substr(original.end);
    output.append(trailing);
    return Result<std::string>::success(std::move(output));
}
} // namespace rots::persistence_codec::detail
