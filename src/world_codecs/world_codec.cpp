#include "rots/world_codecs/world_codec.h"

#include "rots/text_formatting/ascii.h"

#include <algorithm>
#include <charconv>
#include <initializer_list>
#include <limits>
#include <type_traits>

namespace rots::world_codecs {
namespace {
    using ascii::is_space;
    using namespace persistence_dto;
    // The record number that ends a file. Mobile and object loaders stop at any number this high.
    constexpr int END_NUMBER = 99999;
    // The opcode that ends a script.
    constexpr int END_SCRIPT = 999;
    // The legacy string buffer, in bytes including its terminator (MAX_STRING_LENGTH).
    constexpr std::size_t STRING_LIMIT = 8192;
    // The size of the label table in mudlle_converter.
    constexpr int PROGRAM_LABEL_LIMIT = 1000;
    // Exit directions are numbered from 0 up to, but not including, this (NUM_OF_DIRS).
    constexpr std::int32_t DIRECTION_COUNT = 6;
    // The longest mobile options text the editor accepts, in bytes (MOB_OPTIONS_MAX).
    constexpr std::size_t MOBILE_OPTIONS_LIMIT = 4000;
    // Marker buffer sizes (chk) in bytes including terminator.
    // Mobile loaders use a smaller buffer than object loaders and room sections; other loaders
    // read numbers without a word buffer.
    constexpr std::size_t MOBILE_MARKER_BUFFER = 10;
    // Object and room-section marker buffer size, in bytes including terminator.
    constexpr std::size_t MARKER_BUFFER = 50;

    // Whether the legacy converter can read body: each '@', 'M' and '$' outside quotes and
    // comments has its full operand, and the labels fit the converter's table.
    bool complete_program(std::string_view body)
    {
        bool quoted = false;
        int labels = 0;
        while (!body.empty()) {
            const char token = body.front();
            body.remove_prefix(1);
            if (token == '`') {
                quoted = !quoted;
            } else if (!quoted && token == '\\') {
                const std::size_t newline = body.find('\n');
                if (newline == body.npos) {
                    break;
                }
                body.remove_prefix(newline + 1);
            } else if (!quoted && (token == '@' || token == 'M' || token == '$')) {
                std::size_t width = 3;
                if (token == '$') {
                    width = 5;
                }

                if (body.size() < width || (token == '@' && ++labels > PROGRAM_LABEL_LIMIT)) {
                    return false;
                }

                body.remove_prefix(width);
            }
        }
        return true;
    }

    // Walks the world-file grammar to decode records, splice edits, or verify serialized output.
    class Reader {
    public:
        // What a scan does with each field it meets.
        enum class Mode {
            DECODE, // Populate fields and source extents.
            SPLICE, // Check extents and write replacements.
            VERIFY // Reject changes that cannot be read back.
        };

        // What integer() does with a number too large for 32 bits.
        enum class Overflow {
            REJECT, // Record a problem.
            CLAMP // Use the nearest limit.
        };

        // Creates a reader scanning input in the given operation mode.
        Reader(std::string_view input, Mode operation)
            : source(input)
            , mode(operation)
        {
        }

        // Returns true when decoding fields from input into records.
        bool reading() const { return mode == Mode::DECODE; }
        // Only a splice has recorded spans for the bytes it reads, so only it can compare them.
        bool checks_offsets() const { return mode == Mode::SPLICE; }
        // Returns true while no problem has been recorded.
        bool good() const { return problem.reason.empty(); }
        // Returns the first problem recorded during the scan.
        Problem error() const { return problem; }
        // Returns the current byte offset into source.
        std::size_t position() const { return cursor; }

        // Records reason at the cursor unless a problem is already recorded. Always returns false.
        bool reject(std::string_view reason)
        {
            if (good()) {
                problem = { cursor, reason };
            }
            return false;
        }

        // Returns the edited file, including the unread tail. Call once, after a successful splice.
        std::string finish()
        {
            const std::string_view tail = source.substr(copied);
            output.append(tail);
            return std::move(output);
        }

        // The next byte, or zero at the end of the input.
        char peek() const
        {
            if (cursor == source.size()) {
                return '\0';
            }
            return source[cursor];
        }

        // Moves past whitespace, line breaks included.
        void skip()
        {
            while (is_space(peek())) {
                ++cursor;
            }
        }

        // Moves past non-newline whitespace.
        void skip_inline_space()
        {
            while (is_space(peek()) && peek() != '\n') {
                ++cursor;
            }
        }

        // Moves past the bytes in skipped, then checks that no other whitespace comes before the
        // record marker.
        bool skip_to_marker(std::string_view skipped)
        {
            const std::size_t next_non_skipped = source.find_first_not_of(skipped, cursor);
            cursor = std::min(next_non_skipped, source.size());
            if (is_space(peek())) {
                return reject("misplaced whitespace before record marker");
            }
            return true;
        }

        // Moves to the next line if the rest of this one is only whitespace.
        void skip_blank_line()
        {
            const std::size_t start = cursor;
            skip_inline_space();
            if (!take('\n')) {
                cursor = start;
            }
        }

        // Checks that the word at the cursor fits, with its terminator, in the buffer the server
        // reads it into. The server does not limit the read, so a longer word overruns the buffer.
        bool marker_fits(std::size_t buffer_size)
        {
            const std::string_view word = source.substr(cursor, buffer_size);
            if (word.size() == buffer_size && std::none_of(word.begin(), word.end(), is_space)) {
                return reject("marker exceeds read buffer");
            }
            return true;
        }

        // Consumes the next byte and returns true only when it equals expected.
        bool take(char expected)
        {
            if (peek() != expected || cursor == source.size()) {
                return false;
            }
            ++cursor;
            return true;
        }

        // Advances the cursor past the next newline, or to end of input.
        void next_line()
        {
            const std::size_t newline = source.find('\n', cursor);
            cursor = source.size();
            if (newline != source.npos) {
                cursor = newline + 1;
            }
        }

        // Whether the next byte is a digit or a sign. A lone sign also counts.
        bool numeric() const
        {
            const char value = peek();
            return value == '-' || value == '+' || (value >= '0' && value <= '9');
        }

        // Whether a number with at least one digit starts here, so a lone sign does not count.
        bool starts_reset_number() const
        {
            std::size_t position = cursor;
            if (peek() == '+' || peek() == '-') {
                ++position;
            }

            return position < source.size() && source[position] >= '0' && source[position] <= '9';
        }

        // Whether the number at the cursor equals expected. The cursor does not move.
        bool at_number(int expected) const
        {
            int value = 0;
            const std::from_chars_result result
                = std::from_chars(source.data() + cursor, source.data() + source.size(), value);
            return result.ec == std::errc { } && value == expected;
        }

        // The field readers below store the value when decoding, write a changed value when
        // splicing, and reject a difference when verifying. Each returns false once a problem is
        // recorded.

        // Skips leading whitespace, then reads a signed number.
        bool integer(std::int32_t& in_out_field, Overflow overflow = Overflow::REJECT)
        {
            skip();
            const std::size_t start = cursor;
            if (take('+') && peek() == '-') {
                return reject("invalid sign");
            }

            std::int32_t value = 0;
            const std::from_chars_result result
                = std::from_chars(source.data() + cursor, source.data() + source.size(), value);
            if (overflow == Overflow::CLAMP && result.ec == std::errc::result_out_of_range) {
                value = std::numeric_limits<std::int32_t>::max();
                if (source[start] == '-') {
                    value = std::numeric_limits<std::int32_t>::min();
                }
            } else if (result.ec != std::errc { }) {
                return reject("expected integer");
            }

            cursor = result.ptr - source.data();
            if (reading()) {
                in_out_field = value;
            } else if (value != in_out_field) {
                const std::string replacement = std::to_string(in_out_field);
                replace(start, cursor, replacement);
            }
            return good();
        }

        // Reads a typed vnum through its underlying number.
        template <class Id>
        bool integer(Id& in_out_field)
        {
            std::int32_t value = in_out_field.value();
            if (!integer(value)) {
                return false;
            }
            in_out_field = Id { value };
            return true;
        }

        // The server reads a marker as one whole word, so text joined to it would be lost. Checks
        // that whitespace follows, and moves past it.
        bool marker_end()
        {
            if (!is_space(peek())) {
                return reject("missing marker separator");
            }

            skip();
            return true;
        }

        // Reads the number joined to a marker, as in "D3". The server finds no number after "D ".
        template <class Number>
        bool marker_number(Number& in_out_field)
        {
            if (is_space(peek())) {
                return reject("missing marker number");
            }

            if (!integer(in_out_field)) {
                return false;
            }

            return marker_end();
        }

        // Reads each integer field in order.
        template <class... Fields>
        bool numbers(Fields&... in_out_fields)
        {
            return (integer(in_out_fields) && ...);
        }

        // load_rooms uses fgets(buf, 255, fl) and one sscanf for both
        // headers and effects. Any spill is read as a new section token.
        // Reads in_out_required, then in_out_level when the line has it, and moves to the next
        // line. Pass a null in_out_level for rows without that optional column.
        bool room_numbers(std::initializer_list<std::int32_t*> in_out_required,
            std::int32_t* in_out_level = nullptr)
        {
            constexpr std::size_t LINE_LIMIT = 254;
            const std::size_t newline = source.find('\n', cursor);
            const std::string_view line = source.substr(cursor, newline - cursor);
            if (line.size() > LINE_LIMIT
                && !std::all_of(line.begin() + LINE_LIMIT, line.end(), is_space)) {
                return reject("room numbers exceed line buffer");
            }

            for (std::int32_t* field : in_out_required) {
                skip_inline_space();
                if (!numeric() || !integer(*field)) {
                    return reject("missing room number on the same line");
                }
            }

            if (in_out_level != nullptr) {
                skip_inline_space();
                if (numeric()) {
                    if (!integer(*in_out_level)) {
                        return false;
                    }
                } else if (*in_out_level != 0) {
                    return reject("absent room level");
                }
            }

            next_line();
            return true;
        }

        // Reads every integer element of in_out_values in order.
        template <class Values>
        bool array(Values& in_out_values)
        {
            for (std::int32_t& value : in_out_values) {
                if (!integer(value)) {
                    return false;
                }
            }
            return true;
        }

        // Reads or splices one non-whitespace character at the cursor.
        bool letter(char& in_out_field)
        {
            if (peek() == '\0' || is_space(peek())) {
                return reject("expected letter");
            }

            const char value = source[cursor++];
            if (reading()) {
                in_out_field = value;
            } else if (in_out_field != value) {
                const std::string replacement(1, in_out_field);
                replace(cursor - 1, cursor, replacement);
            }
            return good();
        }

        // fread_string trims leading control bytes on each line, skips a blank
        // first line and appends CR after each retained LF, even with CRLF input.
        // edit_limit is the longest changed value accepted, in bytes, both as given and in the
        // server's spelling.
        bool text(std::string& in_out_field, std::size_t edit_limit = STRING_LIMIT)
        {
            std::size_t start = cursor;
            std::string value;
            bool first = true;
            while (cursor < source.size()) {
                const std::size_t begin = cursor;
                next_line();
                std::string_view line = source.substr(begin, cursor - begin);
                if (line.back() != '\n') {
                    break;
                }

                while (!line.empty() && static_cast<unsigned char>(line.front()) < ' ') {
                    line.remove_prefix(1);
                }

                if (first && std::all_of(line.begin(), line.end(), is_space)) {
                    first = false;
                    start = cursor;
                    continue;
                }

                if (first) {
                    start = cursor - line.size();
                    first = false;
                }

                if (line.size() + value.size() >= STRING_LIMIT) {
                    return reject("string too long");
                }

                std::size_t last = line.size();
                while (last && is_space(line[last - 1])) {
                    --last;
                }

                if (last && line[last - 1] == '~') {
                    const std::string_view last_text = line.substr(0, last - 1);
                    value.append(last_text);
                    if (reading()) {
                        in_out_field = std::move(value);
                    } else if (in_out_field != value) {
                        // Legacy editor scanners treat even interior markers as delimiters.
                        if (in_out_field.size() > edit_limit
                            || in_out_field.find_first_of("#~") != in_out_field.npos) {
                            return reject("unrepresentable editor text");
                        }

                        if (mode == Mode::VERIFY) {
                            return reject("edit changes interpretation");
                        }

                        const std::size_t end = cursor - line.size() + last - 1;
                        const std::string_view original = source.substr(start, end - start);
                        const std::string encoded = encode_text(in_out_field, original);
                        if (in_out_field.size() > edit_limit) {
                            return reject("unrepresentable editor text");
                        }

                        replace(start, end, encoded);
                    }

                    return good();
                }

                value.append(line);
                if (!value.empty()) {
                    value += '\r';
                }
            }
            return reject("missing string terminator");
        }

        // Reads a mudlle body: everything after the record's first line up to the next '#'.
        bool program(std::string& in_out_field)
        {
            next_line();
            const std::size_t start = cursor;
            while (cursor < source.size()) {
                while (peek() && static_cast<unsigned char>(peek()) < ' ') {
                    ++cursor;
                }

                if (peek() == '#') {
                    // The legacy loader holds the body and the next header
                    // together in a single fixed-size buffer.
                    const std::size_t newline = source.find('\n', cursor);
                    std::size_t end = source.size();
                    if (newline != source.npos) {
                        end = newline + 1;
                    }

                    if (end - start >= STRING_LIMIT) {
                        return reject("program too long");
                    }

                    const std::string_view body = source.substr(start, cursor - start);
                    if (reading()) {
                        in_out_field = body;
                    } else if (in_out_field != body) {
                        if (in_out_field.find_first_of("#~") != in_out_field.npos
                            || !complete_program(in_out_field)) {
                            return reject("unrepresentable program");
                        }

                        replace(start, cursor, in_out_field);
                    }

                    return good();
                }

                next_line();
            }
            return reject("missing program terminator");
        }

        // Calls read on in_out_values[index], appending that element first when decoding. Rejects
        // an index past the end, which means a caller removed an element.
        template <class Value, class Read>
        bool element(std::vector<Value>& in_out_values, std::size_t index, Read read)
        {
            if (reading()) {
                in_out_values.emplace_back();
            }

            if (index >= in_out_values.size()) {
                return reject("element removed");
            }

            return read(in_out_values[index]);
        }

    private:
        // Moves in_out_original to the start of its next line that holds text. Appends
        // empty_lines line breaks to out_wire, then the control bytes that begin that line.
        // The decoded text holds only a CR for a control-only line, so the line breaks reuse the
        // control-only lines passed over.
        static void write_continuation(std::string& out_wire, std::string_view& in_out_original,
            std::size_t empty_lines)
        {
            const std::size_t newline = in_out_original.find('\n');
            if (newline == in_out_original.npos) {
                in_out_original = { };
            } else {
                in_out_original.remove_prefix(newline + 1);
            }

            while (!in_out_original.empty()) {
                std::size_t prefix = 0;
                while (prefix < in_out_original.size() && in_out_original[prefix] != '\n'
                    && static_cast<unsigned char>(in_out_original[prefix]) < ' ') {
                    ++prefix;
                }

                if (prefix == in_out_original.size() || in_out_original[prefix] != '\n') {
                    out_wire.append(empty_lines, '\n');
                    const std::string_view control_bytes = in_out_original.substr(0, prefix);
                    out_wire.append(control_bytes);
                    return;
                }

                if (empty_lines) {
                    const std::string_view control_line = in_out_original.substr(0, prefix + 1);
                    out_wire.append(control_line);
                    --empty_lines;
                }

                in_out_original.remove_prefix(prefix + 1);
            }
            out_wire.append(empty_lines, '\n');
        }

        // Returns in_out_field as file bytes with LF line breaks, reusing the control bytes that
        // began each original continuation line. Rewrites in_out_field to the server's LF-CR
        // spelling, which the verification pass compares against. Accepts LF or LF-CR.
        static std::string encode_text(std::string& in_out_field, std::string_view original)
        {
            std::string wire;
            std::string decoded;
            std::string_view remaining = in_out_field;
            while (!remaining.empty()) {
                const std::size_t newline = remaining.find('\n');
                if (newline == remaining.npos) {
                    wire.append(remaining);
                    decoded.append(remaining);
                    break;
                }

                const std::string_view line = remaining.substr(0, newline + 1);
                wire.append(line);
                decoded.append(line);
                decoded += '\r';
                remaining.remove_prefix(line.size());
                if (!remaining.empty() && remaining.front() == '\r') {
                    remaining.remove_prefix(1);
                }

                std::size_t empty_lines = 0;
                while (!remaining.empty() && (remaining.front() == '\r' || remaining.front() == '\n')) {
                    ++empty_lines;
                    const bool plain_newline = remaining.front() == '\n';
                    remaining.remove_prefix(1);
                    if (plain_newline && !remaining.empty() && remaining.front() == '\r') {
                        remaining.remove_prefix(1);
                    }
                }
                decoded.append(empty_lines, '\r');
                write_continuation(wire, original, empty_lines);
            }
            in_out_field = std::move(decoded);
            return wire;
        }

        // Writes replacement in place of source bytes [start, end). Rejects when verifying, or when
        // replacement holds a zero byte.
        void replace(std::size_t start, std::size_t end, std::string_view replacement)
        {
            if (mode == Mode::VERIFY) {
                reject("edit changes interpretation");
                return;
            }

            if (replacement.find('\0') != replacement.npos) {
                reject("embedded zero");
                return;
            }

            const std::string_view unchanged = source.substr(copied, start - copied);
            output.append(unchanged);
            output.append(replacement);
            copied = end;
        }

        std::string_view source; // Borrowed for one complete scan.
        Mode mode; // How encountered fields interact with the document.
        std::size_t cursor = 0; // Next unread byte.
        Problem problem; // First failure only.
        std::string output; // Edited prefix in splice mode.
        std::size_t copied = 0; // Start of the next verbatim span.
    };

    // Reads one extra description after its E marker: a keyword string, then its text.
    bool extra(Reader& input, WorldExtra& in_out_detail)
    {
        if (!input.marker_end()) {
            return false;
        }

        if (!input.text(in_out_detail.keyword)) {
            return false;
        }

        return input.text(in_out_detail.description);
    }

    // Each body overload reads one record after its number, in the legacy loader's field order.
    // Returns false on a problem, including a changed number of repeated sections. scan records a
    // reason when the overload did not.
    bool body(Reader& input, WorldRoomDef& in_out_room)
    {
        if (!input.text(in_out_room.name)) {
            return false;
        }

        if (in_out_room.name.find('$') == 0) {
            return false;
        }

        if (!input.text(in_out_room.description)) {
            return false;
        }

        if (!input.room_numbers({ &in_out_room.zone, &in_out_room.flags, &in_out_room.sector },
                &in_out_room.level)) {
            return false;
        }

        std::size_t exit_count = 0;
        std::size_t extra_count = 0;
        std::size_t effect_count = 0;
        while (input.good()) {
            input.skip();
            if (!input.marker_fits(MARKER_BUFFER)) {
                return false;
            }

            if (input.take('S')) {
                if (!input.marker_end()) {
                    return false;
                }

                return exit_count == in_out_room.exits.size()
                    && extra_count == in_out_room.extras.size()
                    && effect_count == in_out_room.effects.size();
            }

            if (input.take('D')) {
                const bool ok = input.element(
                    in_out_room.exits, exit_count++, [&](WorldRoomDef::Exit& exit) -> bool {
                        if (!input.marker_number(exit.direction)) {
                            return input.reject("invalid exit direction");
                        }

                        if (exit.direction < 0 || exit.direction >= DIRECTION_COUNT) {
                            return input.reject("invalid exit direction");
                        }

                        if (!input.text(exit.description)) {
                            return false;
                        }

                        if (!input.text(exit.keyword)) {
                            return false;
                        }

                        return input.numbers(exit.flags, exit.key, exit.destination, exit.width);
                    });
                if (!ok) {
                    return false;
                }
            } else if (input.take('E')) {
                const bool ok = input.element(in_out_room.extras, extra_count++,
                    [&](WorldExtra& detail) -> bool { return extra(input, detail); });
                if (!ok) {
                    return false;
                }
            } else if (input.take('F')) {
                const bool ok = input.element(
                    in_out_room.effects, effect_count++, [&](WorldRoomDef::Effect& effect) -> bool {
                        if (!input.marker_end()) {
                            return false;
                        }

                        return input.room_numbers({ &effect.type, &effect.location,
                            &effect.modifier, &effect.flags });
                    });
                if (!ok) {
                    return false;
                }
            } else {
                return input.reject("expected room section");
            }
        }
        return false;
    }

    // Reads one mobile record body after its vnum.
    bool body(Reader& input, WorldMobDef& in_out_mobile)
    {
        input.skip();
        if (!input.text(in_out_mobile.keywords)) {
            return false;
        }

        if (!input.text(in_out_mobile.short_description)) {
            return false;
        }

        if (!input.text(in_out_mobile.long_description)) {
            return false;
        }

        if (!input.text(in_out_mobile.description)) {
            return false;
        }

        if (!input.numbers(in_out_mobile.flags, in_out_mobile.affected, in_out_mobile.alignment)) {
            return false;
        }

        input.skip();
        if (!input.letter(in_out_mobile.kind)) {
            return false;
        }

        input.skip();
        if (in_out_mobile.kind == 'N') {
            if (!input.text(in_out_mobile.cry)) {
                return false;
            }

            if (!input.text(in_out_mobile.distant_cry)) {
                return false;
            }
        } else if (in_out_mobile.kind != 'M' || !in_out_mobile.cry.empty()
            || !in_out_mobile.distant_cry.empty()) {
            return input.reject("invalid mobile kind");
        }

        const bool stats_ok = input.numbers(
            in_out_mobile.level, in_out_mobile.offense, in_out_mobile.parry,
            in_out_mobile.dodge, in_out_mobile.hit, in_out_mobile.max_hit, in_out_mobile.damage,
            in_out_mobile.energy_regen, in_out_mobile.gold, in_out_mobile.experience,
            in_out_mobile.owner, in_out_mobile.position, in_out_mobile.default_position,
            in_out_mobile.sex, in_out_mobile.race, in_out_mobile.preferences,
            in_out_mobile.weight, in_out_mobile.height, in_out_mobile.program,
            in_out_mobile.butcher_item, in_out_mobile.corpse, in_out_mobile.roleplay,
            in_out_mobile.profession, in_out_mobile.mana, in_out_mobile.movement,
            in_out_mobile.body, in_out_mobile.saving_throw, in_out_mobile.strength,
            in_out_mobile.intelligence, in_out_mobile.will, in_out_mobile.dexterity,
            in_out_mobile.constitution, in_out_mobile.learning, in_out_mobile.language,
            in_out_mobile.perception, in_out_mobile.resistance, in_out_mobile.vulnerability,
            in_out_mobile.script, in_out_mobile.spirit);
        if (!stats_ok) {
            return false;
        }

        input.skip();
        if (input.numeric()) {
            if (!input.integer(in_out_mobile.teach)) {
                return false;
            }
            input.skip();
        } else if (in_out_mobile.teach != 0) {
            return input.reject("absent teaching mask");
        }

        if (input.peek() == '#' || input.peek() == '$') {
            return in_out_mobile.options.empty();
        }

        return input.text(in_out_mobile.options, MOBILE_OPTIONS_LIMIT);
    }

    // Reads one object record body after its vnum.
    bool body(Reader& input, WorldObjDef& in_out_object)
    {
        input.skip();
        if (!input.text(in_out_object.keywords)) {
            return false;
        }

        if (!input.text(in_out_object.short_description)) {
            return false;
        }

        if (!input.text(in_out_object.description)) {
            return false;
        }

        if (!input.text(in_out_object.action)) {
            return false;
        }

        if (!input.numbers(in_out_object.type, in_out_object.flags, in_out_object.wear)) {
            return false;
        }

        if (!input.array(in_out_object.values)) {
            return false;
        }

        if (!input.numbers(in_out_object.weight, in_out_object.cost, in_out_object.rent)) {
            return false;
        }

        input.skip();
        std::int32_t* columns[] = { &in_out_object.level, &in_out_object.rarity,
            &in_out_object.material, &in_out_object.script, &in_out_object.version,
            &in_out_object.skin_base, &in_out_object.skin_own };
        const bool level_line = input.numeric();
        for (std::int32_t* column : columns) {
            input.skip_inline_space();
            if (input.numeric()) {
                if (!input.integer(*column)) {
                    return false;
                }
            } else if (*column != 0) {
                return input.reject("absent level column");
            }
        }

        if (level_line) {
            input.next_line();
        }

        input.skip();
        std::size_t extra_count = 0;
        while (input.take('E')) {
            const bool ok = input.element(in_out_object.extras, extra_count++,
                [&](WorldExtra& detail) -> bool { return extra(input, detail); });
            if (!ok) {
                return false;
            }

            input.skip();
        }

        for (WorldObjDef::Affect& affect : in_out_object.affects) {
            if (input.take('A')) {
                if (!input.marker_end()) {
                    return false;
                }

                if (!input.numbers(affect.location, affect.modifier)) {
                    return false;
                }

                input.skip();
            } else if (affect.location != 0 || affect.modifier != 0) {
                return input.reject("absent object affect");
            }
        }

        return extra_count == in_out_object.extras.size();
    }

    // Reads one zone command row, including any trailing comment.
    bool reset(Reader& input, WorldZoneDef::Command& in_out_command)
    {
        if (!input.letter(in_out_command.opcode)) {
            return false;
        }

        std::size_t count = 5;
        switch (in_out_command.opcode) {
        case '=':
            count = 0;
            break;
        case 'M':
        case 'N':
        case 'X':
        case 'H':
        case 'E':
        case 'K':
        case 'Q':
            count = 7;
            break;
        case 'P':
            count = 6;
            break;
        }

        // A disabled row can start with a number in free text. The 32-bit
        // loader clamps it to long before writing the low half.
        Reader::Overflow overflow = Reader::Overflow::REJECT;
        if (in_out_command.opcode == '*') {
            overflow = Reader::Overflow::CLAMP;
        }

        // fscanf skips newlines looking for missing numbers. Only a
        // nonnumeric token on this line prevents it consuming the next row.
        for (std::size_t column = 0; column <= in_out_command.args.size(); ++column) {
            std::int32_t* field = &in_out_command.condition;
            if (column > 0) {
                field = &in_out_command.args[column - 1];
            }

            if (count > 0 && column <= count) {
                input.skip_inline_space();
                if (input.starts_reset_number()) {
                    if (!input.integer(*field, overflow)) {
                        return false;
                    }

                    continue;
                }

                if (input.peek() == '\0' || is_space(input.peek())) {
                    return input.reject("short zone command");
                }

                // A failed %hd can consume a sign. Extended commands then
                // start a second scan for arguments six and seven.
                if (count > 5 && column <= 5 && (input.peek() == '-' || input.peek() == '+')) {
                    return input.reject("ambiguous sign in zone command");
                }

                count = 0;
            }

            if (*field != 0) {
                return input.reject("absent zone argument");
            }
        }

        input.next_line();
        return true;
    }

    // Reads one zone record body after its vnum.
    bool body(Reader& input, WorldZoneDef& in_out_zone)
    {
        input.skip();
        if (!input.text(in_out_zone.name)) {
            return false;
        }

        if (!input.text(in_out_zone.description)) {
            return false;
        }

        if (!input.text(in_out_zone.map)) {
            return false;
        }

        std::size_t owner_count = 0;
        input.skip();
        while (!input.at_number(0)) {
            const bool ok = input.element(in_out_zone.owners, owner_count++,
                [&](std::int32_t& owner) -> bool { return input.integer(owner); });
            if (!ok) {
                return false;
            }

            input.skip();
        }

        input.next_line();
        if (owner_count != in_out_zone.owners.size()) {
            return false;
        }

        if (!input.letter(in_out_zone.symbol)) {
            return false;
        }

        const bool header_ok = input.numbers(in_out_zone.map_x, in_out_zone.map_y,
            in_out_zone.level, in_out_zone.top, in_out_zone.lifespan, in_out_zone.mode);
        if (!header_ok) {
            return false;
        }

        input.skip();
        std::size_t command_count = 0;
        while (!input.take('S')) {
            const bool ok = input.element(in_out_zone.commands, command_count++,
                [&](WorldZoneDef::Command& command) -> bool { return reset(input, command); });
            if (!ok) {
                return false;
            }
        }
        return command_count == in_out_zone.commands.size();
    }

    // Reads one script record body after its vnum.
    bool body(Reader& input, WorldScriptDef& in_out_script)
    {
        input.skip();
        if (!input.text(in_out_script.name)) {
            return false;
        }

        if (in_out_script.name.find('$') == 0) {
            return false;
        }

        if (!input.text(in_out_script.source)) {
            return false;
        }

        std::size_t command_count = 0;
        input.skip();
        while (!input.at_number(END_SCRIPT)) {
            const bool ok = input.element(in_out_script.commands, command_count++,
                [&](WorldScriptDef::Instruction& command) -> bool {
                    if (!input.numbers(command.opcode, command.line)) {
                        return false;
                    }

                    if (!input.array(command.parameters)) {
                        return false;
                    }

                    input.skip();
                    return input.text(command.text);
                });
            if (!ok) {
                return false;
            }

            input.skip();
        }

        // Both seven- and eight-integer stop rows occur in builder output.
        input.next_line();
        return command_count == in_out_script.commands.size();
    }

    // Reads one shop record body after its vnum.
    bool body(Reader& input, WorldShopDef& in_out_shop)
    {
        if (!input.take('~')) {
            return false;
        }

        if (!input.array(in_out_shop.products)) {
            return false;
        }

        if (!input.numbers(in_out_shop.buy, in_out_shop.sell)) {
            return false;
        }

        if (!input.array(in_out_shop.trades)) {
            return false;
        }

        for (std::string& message : in_out_shop.messages) {
            if (!input.text(message)) {
                return false;
            }
        }

        const bool fields_ok = input.numbers(in_out_shop.temper, in_out_shop.attack,
            in_out_shop.keeper, in_out_shop.material, in_out_shop.room, in_out_shop.stock);
        if (!fields_ok) {
            return false;
        }

        if (!input.array(in_out_shop.hours)) {
            return false;
        }

        input.skip();
        if (!input.numeric()) {
            return !in_out_shop.second_close.has_value();
        }

        if (input.reading()) {
            in_out_shop.second_close.emplace();
        }

        if (!in_out_shop.second_close.has_value()) {
            return false;
        }

        return input.integer(*in_out_shop.second_close);
    }

    // Reads one mudlle program body after its vnum.
    bool body(Reader& input, WorldMudlleDef& in_out_program)
    {
        return input.program(in_out_program.source);
    }

    // Distinguishes the opening record marker of a file from markers that follow a record.
    enum class RecordPosition {
        FIRST, // Before the first record in the file.
        SUBSEQUENT // After at least one record has been read.
    };

    // Moves to the next record or stop marker over the whitespace that format's loader passes over.
    // Rejects whitespace that would hide the marker from the server, and a marker too long for the
    // server's buffer.
    template <class Definition>
    bool find_marker(Reader& input, RecordPosition position)
    {
        if constexpr (std::is_same_v<Definition, WorldShopDef>) {
            // boot_the_shops reads each marker with fread_string, which drops a blank first line,
            // and then skips control bytes but not spaces.
            input.skip_blank_line();
            return input.skip_to_marker("\t\n\v\f\r");
        } else if constexpr (std::is_same_v<Definition, WorldMudlleDef>) {
            // load_mudlle looks for the first marker on the first line only. Reading a program
            // ends at the next marker.
            return input.skip_to_marker("\t\v\f\r");
        } else if constexpr (std::is_same_v<Definition, WorldRoomDef>
            || std::is_same_v<Definition, WorldScriptDef>) {
            // load_rooms and load_scripts scan for "#%d", which skips nothing. The last read of
            // each record skips the whitespace after it.
            if (position == RecordPosition::FIRST) {
                return input.skip_to_marker("");
            }
        }

        input.skip();
        if constexpr (std::is_same_v<Definition, WorldMobDef>) {
            return input.marker_fits(MOBILE_MARKER_BUFFER);
        } else if constexpr (std::is_same_v<Definition, WorldObjDef>) {
            return input.marker_fits(MARKER_BUFFER);
        }
        return true;
    }

    // Reads every record and any end marker. May return false without a recorded reason; the
    // caller then supplies one.
    template <class Definition>
    bool scan(Reader& input, WorldFileDocument<Definition>& in_out_document)
    {
        std::size_t count = 0;
        while (input.good()) {
            RecordPosition position = RecordPosition::SUBSEQUENT;
            if (count == 0) {
                position = RecordPosition::FIRST;
            }

            if (!find_marker<Definition>(input, position)) {
                return false;
            }

            if constexpr (std::is_same_v<Definition, WorldShopDef>) {
                if (input.take('$')) {
                    if (!input.take('~')) {
                        return false;
                    }

                    return count == in_out_document.records.size();
                }
            }

            const std::size_t start = input.position();
            if (!input.take('#')) {
                return input.reject("missing record marker");
            }

            if constexpr (!std::is_same_v<Definition, WorldShopDef>) {
                if (input.at_number(END_NUMBER)) {
                    if constexpr (std::is_same_v<Definition, WorldRoomDef>) {
                        std::int32_t stop = END_NUMBER;
                        if (!input.integer(stop)) {
                            return false;
                        }

                        input.skip();
                        const bool has_dollar = input.take('$');
                        if (!has_dollar) {
                            return input.reject("missing room stop string");
                        }

                        const bool has_tilde = input.take('~');
                        if (!has_tilde) {
                            return input.reject("missing room stop string");
                        }
                    }

                    return count == in_out_document.records.size();
                }
            }

            using Annotated = typename WorldFileDocument<Definition>::AnnotatedRecord;
            const bool record_ok = input.element(
                in_out_document.records, count++, [&](Annotated& annotated) -> bool {
                    Definition& record = annotated.record;
                    if constexpr (std::is_same_v<Definition, WorldMobDef>
                        || std::is_same_v<Definition, WorldObjDef>) {
                        if (!input.marker_number(record.number)) {
                            return false;
                        }

                        if (!body(input, record)) {
                            return false;
                        }

                        if (record.number.value() >= END_NUMBER) {
                            return input.reject("reserved record number");
                        }
                    } else {
                        if (!input.integer(record.number)) {
                            return false;
                        }

                        if (!body(input, record)) {
                            return false;
                        }
                    }

                    const std::size_t length = input.position() - start;
                    if (input.reading()) {
                        annotated.source = { start, length };
                    } else if (input.checks_offsets()
                        && (annotated.source.offset != start
                            || annotated.source.length != length)) {
                        return input.reject("stale record span");
                    }

                    return true;
                });
            if (!record_ok) {
                return input.reject("invalid record");
            }

            if constexpr (std::is_same_v<Definition, WorldZoneDef>) {
                return count == in_out_document.records.size();
            }
        }
        return false;
    }

    // Returns the records with a copy of bytes, or the first problem.
    template <class Definition>
    Result<WorldDocument> decode(std::string_view bytes)
    {
        WorldFileDocument<Definition> document;
        Reader input(bytes, Reader::Mode::DECODE);
        if (!scan(input, document)) {
            input.reject("invalid file terminator");
            return Result<WorldDocument>::failure(input.error());
        }

        document.source = bytes;
        return Result<WorldDocument>::success(std::move(document));
    }

    // Takes a copy because splicing rewrites edited text to the server's spelling. Returns the
    // edited file, or the first problem found while splicing or reading the result back.
    template <class Document>
    Result<std::string> encode(Document document)
    {
        if (document.source.find('\0') != document.source.npos) {
            return Result<std::string>::failure({ 0, "embedded zero" });
        }

        Reader writer(document.source, Reader::Mode::SPLICE);
        if (!scan(writer, document)) {
            writer.reject("record count changed");
            return Result<std::string>::failure(writer.error());
        }

        std::string output = writer.finish();
        if (output != document.source) {
            Reader check(output, Reader::Mode::VERIFY);
            if (!scan(check, document)) {
                check.reject("invalid edited record");
                return Result<std::string>::failure(check.error());
            }
        }

        return Result<std::string>::success(std::move(output));
    }
} // namespace

Result<WorldDocument> parse(WorldFormat format, std::string_view bytes)
{
    const std::size_t zero_offset = bytes.find('\0');
    if (zero_offset != bytes.npos) {
        return Result<WorldDocument>::failure({ zero_offset, "embedded zero" });
    }

    switch (format) {
    case WorldFormat::ROOMS:
        return decode<WorldRoomDef>(bytes);
    case WorldFormat::MOBILES:
        return decode<WorldMobDef>(bytes);
    case WorldFormat::OBJECTS:
        return decode<WorldObjDef>(bytes);
    case WorldFormat::ZONES:
        return decode<WorldZoneDef>(bytes);
    case WorldFormat::SHOPS:
        return decode<WorldShopDef>(bytes);
    case WorldFormat::SCRIPTS:
        return decode<WorldScriptDef>(bytes);
    case WorldFormat::MUDLLE:
        return decode<WorldMudlleDef>(bytes);
    }
    return Result<WorldDocument>::failure({ 0, "unknown format" });
}

Result<std::string> serialize(const WorldDocument& document)
{
    return std::visit(
        [](const auto& file) -> Result<std::string> { return encode(file); }, document);
}
} // namespace rots::world_codecs
