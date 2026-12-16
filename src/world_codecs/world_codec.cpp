#include "rots/world_codecs/world_codec.h"

#include <algorithm>
#include <charconv>
#include <initializer_list>
#include <limits>
#include <type_traits>

namespace rots::world_codecs {
namespace {
    using namespace persistence_dto;
    constexpr int end_number = 99999;
    constexpr int end_script = 999;
    constexpr std::size_t string_limit = 8192;

    bool blank(char value)
    {
        return value == ' ' || (value >= '\t' && value <= '\r');
    }

    // A replacement must fit the legacy converter's fixed label table and
    // include every operand. Leave link resolution to the catalog compiler.
    bool complete_program(std::string_view body)
    {
        bool quoted = false;
        int labels = 0;
        while (!body.empty()) {
            const char token = body.front();
            body.remove_prefix(1);
            if (token == '\140') {
                quoted = !quoted;
            } else if (!quoted && token == '\\') {
                const auto newline = body.find('\n');
                if (newline == body.npos) {
                    break;
                }
                body.remove_prefix(newline + 1);
            } else if (!quoted && (token == '@' || token == 'M' || token == '$')) {
                const std::size_t width = token == '$' ? 5 : 3;
                if (body.size() < width || (token == '@' && ++labels > 1000)) {
                    return false;
                }
                body.remove_prefix(width);
            }
        }
        return true;
    }

    // Walk the same grammar to populate a document, splice changes, or check the resulting bytes.
    class Reader {
    public:
        enum class Mode {
            Decode, // Populate fields and source extents.
            Splice, // Check extents and write replacements.
            Verify // Reject changes that cannot be read back.
        };

        Reader(std::string_view input, Mode operation)
            : source(input)
            , mode(operation)
        {
        }

        bool reading() const { return mode == Mode::Decode; }
        bool mode_checks_offsets() const { return mode == Mode::Splice; }
        bool good() const { return problem.reason.empty(); }
        Problem error() const { return problem; }
        std::size_t position() const { return cursor; }

        bool reject(std::string_view reason)
        {
            if (good()) {
                problem = { cursor, reason };
            }
            return false;
        }

        std::string finish()
        {
            output.append(source.substr(copied));
            return std::move(output);
        }

        char peek() const
        {
            if (cursor == source.size()) {
                return '\0';
            }
            return source[cursor];
        }

        void skip()
        {
            while (blank(peek())) {
                ++cursor;
            }
        }

        void skip_inline_space()
        {
            while (blank(peek()) && peek() != '\n') {
                ++cursor;
            }
        }

        bool take(char expected)
        {
            if (peek() != expected || cursor == source.size()) {
                return false;
            }
            ++cursor;
            return true;
        }

        void next_line()
        {
            const auto newline = source.find('\n', cursor);
            cursor = source.size();
            if (newline != source.npos) {
                cursor = newline + 1;
            }
        }

        bool numeric() const
        {
            const char value = peek();
            return value == '-' || value == '+' || (value >= '0' && value <= '9');
        }

        bool reset_number() const
        {
            auto position = cursor;
            if (peek() == '+' || peek() == '-') {
                ++position;
            }
            return position < source.size() && source[position] >= '0' && source[position] <= '9';
        }

        // Non-consuming lookahead distinguishes numeric terminators from editable identifiers.
        bool at_number(int expected) const
        {
            int value = 0;
            const auto result = std::from_chars(source.data() + cursor, source.data() + source.size(), value);
            return result.ec == std::errc { } && value == expected;
        }

        bool integer(std::int32_t& field, bool disabled_reset = false)
        {
            skip();
            const auto start = cursor;
            if (take('+') && peek() == '-') {
                return reject("invalid sign");
            }
            std::int32_t value = 0;
            const auto result = std::from_chars(source.data() + cursor, source.data() + source.size(), value);
            if (disabled_reset && result.ec == std::errc::result_out_of_range) {
                // A disabled row can start with a number in free text. The
                // 32-bit loader clamps it to long before writing the low half.
                value = source[start] == '-' ? std::numeric_limits<std::int32_t>::min() : std::numeric_limits<std::int32_t>::max();
            } else if (result.ec != std::errc { }) {
                return reject("expected integer");
            }
            cursor = result.ptr - source.data();
            if (reading()) {
                field = value;
            } else if (value != field) {
                replace(start, cursor, std::to_string(field));
            }
            return good();
        }

        template <class Id>
        bool integer(Id& field)
        {
            auto value = field.value();
            if (!integer(value)) {
                return false;
            }
            field = Id { value };
            return true;
        }

        template <class... Fields>
        bool numbers(Fields&... fields)
        {
            return (integer(fields) && ...);
        }

        // load_rooms uses fgets(buf, 255, fl) and one sscanf for both
        // headers and effects. Any spill is read as a new section token.
        bool room_numbers(std::initializer_list<std::int32_t*> required, std::int32_t* level = nullptr)
        {
            constexpr std::size_t line_limit = 254;
            const auto line = source.substr(cursor, source.find('\n', cursor) - cursor);
            if (line.size() > line_limit && !std::all_of(line.begin() + line_limit, line.end(), blank)) {
                return reject("room numbers exceed line buffer");
            }
            for (auto* field : required) {
                skip_inline_space();
                if (!numeric() || !integer(*field)) {
                    return reject("missing room number on the same line");
                }
            }
            if (level) {
                skip_inline_space();
                if (numeric()) {
                    if (!integer(*level)) {
                        return false;
                    }
                } else if (*level) {
                    return reject("absent room level");
                }
            }
            next_line();
            return true;
        }

        template <class Values>
        bool array(Values& values)
        {
            for (auto& value : values) {
                if (!integer(value)) {
                    return false;
                }
            }
            return true;
        }

        bool letter(char& field)
        {
            if (!peek() || blank(peek())) {
                return reject("expected letter");
            }
            const char value = source[cursor++];
            if (reading()) {
                field = value;
            } else if (field != value) {
                replace(cursor - 1, cursor, std::string(1, field));
            }
            return good();
        }

        // fread_string trims leading control bytes on each line, skips a blank
        // first line and appends CR after each retained LF, even with CRLF input.
        bool text(std::string& field, std::size_t edit_limit = string_limit)
        {
            auto start = cursor;
            std::string value;
            bool first = true;
            while (cursor < source.size()) {
                const auto begin = cursor;
                next_line();
                auto line = source.substr(begin, cursor - begin);
                if (line.back() != '\n') {
                    break;
                }
                while (!line.empty() && static_cast<unsigned char>(line.front()) < ' ') {
                    line.remove_prefix(1);
                }
                if (first && std::all_of(line.begin(), line.end(), blank)) {
                    first = false;
                    start = cursor;
                    continue;
                }
                if (first) {
                    start = cursor - line.size();
                    first = false;
                }
                if (line.size() + value.size() >= string_limit) {
                    return reject("string too long");
                }
                auto last = line.size();
                while (last && blank(line[last - 1])) {
                    --last;
                }
                if (last && line[last - 1] == '~') {
                    value.append(line.substr(0, last - 1));
                    if (reading()) {
                        field = std::move(value);
                    } else if (field != value) {
                        // Legacy editor scanners treat even interior markers as delimiters.
                        if (field.size() > edit_limit || field.find_first_of("#~") != field.npos) {
                            return reject("unrepresentable editor text");
                        }
                        if (mode == Mode::Verify) {
                            return reject("edit changes interpretation");
                        }
                        const auto end = cursor - line.size() + last - 1;
                        const auto encoded = encode_text(field, source.substr(start, end - start));
                        if (field.size() > edit_limit) {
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

        bool program(std::string& field)
        {
            next_line();
            const auto start = cursor;
            while (cursor < source.size()) {
                while (peek() && static_cast<unsigned char>(peek()) < ' ') {
                    ++cursor;
                }
                if (peek() == '#') {
                    // The legacy loader holds the body and the next header
                    // together in a single fixed-size buffer.
                    const auto newline = source.find('\n', cursor);
                    const auto end = newline == source.npos ? source.size() : newline + 1;
                    if (end - start >= string_limit) {
                        return reject("program too long");
                    }
                    const auto body = source.substr(start, cursor - start);
                    if (reading()) {
                        field = body;
                    } else if (field != body) {
                        if (field.find_first_of("#~") != field.npos || !complete_program(field)) {
                            return reject("unrepresentable program");
                        }
                        replace(start, cursor, field);
                    }
                    return good();
                }
                next_line();
            }
            return reject("missing program terminator");
        }

        template <class Value, class Read>
        bool element(std::vector<Value>& values, std::size_t index, Read read)
        {
            if (reading()) {
                values.emplace_back();
            }
            if (index >= values.size()) {
                return reject("element removed");
            }
            return read(values[index]);
        }

    private:
        // A control-only continuation line contributes a CR without an LF
        // to the decoded value. Keep its original spelling when possible.
        static void write_continuation(std::string& wire, std::string_view& original, std::size_t empty_lines)
        {
            const auto newline = original.find('\n');
            original = newline == original.npos ? std::string_view { } : original.substr(newline + 1);
            while (!original.empty()) {
                std::size_t prefix = 0;
                while (prefix < original.size() && original[prefix] != '\n' && static_cast<unsigned char>(original[prefix]) < ' ') {
                    ++prefix;
                }
                if (prefix == original.size() || original[prefix] != '\n') {
                    wire.append(empty_lines, '\n');
                    wire.append(original.substr(0, prefix));
                    return;
                }
                if (empty_lines) {
                    wire.append(original.substr(0, prefix + 1));
                    --empty_lines;
                }
                original.remove_prefix(prefix + 1);
            }
            wire.append(empty_lines, '\n');
        }

        // Convert caller LF or server LF-CR to one wire LF. Reuse control
        // bytes stripped from the start of each original continuation line.
        // The verification pass compares against the server spelling.
        static std::string encode_text(std::string& field, std::string_view original)
        {
            std::string wire;
            std::string decoded;
            std::string_view remaining = field;
            while (!remaining.empty()) {
                const auto newline = remaining.find('\n');
                if (newline == remaining.npos) {
                    wire.append(remaining);
                    decoded.append(remaining);
                    break;
                }
                const auto line = remaining.substr(0, newline + 1);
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
            field = std::move(decoded);
            return wire;
        }

        void replace(std::size_t start, std::size_t end, std::string_view replacement)
        {
            if (mode == Mode::Verify) {
                reject("edit changes interpretation");
                return;
            }
            if (replacement.find('\0') != replacement.npos) {
                reject("embedded zero");
                return;
            }
            output.append(source.substr(copied, start - copied));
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

    bool extra(Reader& input, WorldExtra& detail)
    {
        input.skip();
        return input.text(detail.keyword) && input.text(detail.description);
    }

    bool body(Reader& input, WorldRoomDef& room)
    {
        if (!input.text(room.name) || room.name.find('$') == 0 || !input.text(room.description)) {
            return false;
        }
        if (!input.room_numbers({ &room.zone, &room.flags, &room.sector }, &room.level)) {
            return false;
        }
        std::size_t exits = 0, extras = 0, effects = 0;
        while (input.good()) {
            input.skip();
            if (input.take('S')) {
                input.skip();
                return exits == room.exits.size() && extras == room.extras.size() && effects == room.effects.size();
            }
            if (input.take('D')) {
                if (!input.element(room.exits, exits++, [&](auto& exit) -> bool {
                        if (!input.integer(exit.direction) || exit.direction < 0 || exit.direction >= 6) {
                            return input.reject("invalid exit direction");
                        }
                        input.skip();
                        return input.text(exit.description) && input.text(exit.keyword) && input.numbers(exit.flags, exit.key, exit.destination, exit.width);
                    })) {
                    return false;
                }
            } else if (input.take('E')) {
                if (!input.element(room.extras, extras++, [&](auto& detail) -> bool { return extra(input, detail); })) {
                    return false;
                }
            } else if (input.take('F')) {
                if (!input.element(room.effects, effects++, [&](auto& effect) -> bool {
                        // The section scanner consumes the F token and following whitespace.
                        if (!blank(input.peek())) {
                            return input.reject("missing room effect separator");
                        }
                        input.skip();
                        return input.room_numbers({ &effect.type, &effect.location, &effect.modifier, &effect.flags });
                    })) {
                    return false;
                }
            } else {
                return input.reject("expected room section");
            }
        }
        return false;
    }

    bool body(Reader& input, WorldMobDef& mobile)
    {
        input.skip();
        if (!input.text(mobile.keywords) || !input.text(mobile.short_description) || !input.text(mobile.long_description)
            || !input.text(mobile.description) || !input.numbers(mobile.flags, mobile.affected, mobile.alignment)) {
            return false;
        }
        input.skip();
        if (!input.letter(mobile.kind)) {
            return false;
        }
        input.skip();
        if (mobile.kind == 'N') {
            if (!input.text(mobile.cry) || !input.text(mobile.distant_cry)) {
                return false;
            }
        } else if (mobile.kind != 'M' || !mobile.cry.empty() || !mobile.distant_cry.empty()) {
            return input.reject("invalid mobile kind");
        }
        if (!input.numbers(mobile.level, mobile.offense, mobile.parry, mobile.dodge, mobile.hit, mobile.max_hit, mobile.damage, mobile.energy_regen, mobile.gold, mobile.experience, mobile.owner, mobile.position, mobile.default_position, mobile.sex, mobile.race, mobile.preferences, mobile.weight, mobile.height, mobile.program, mobile.butcher_item, mobile.corpse, mobile.roleplay, mobile.profession, mobile.mana, mobile.movement, mobile.body, mobile.saving_throw, mobile.strength, mobile.intelligence, mobile.will, mobile.dexterity, mobile.constitution, mobile.learning, mobile.language, mobile.perception, mobile.resistance, mobile.vulnerability, mobile.script, mobile.spirit)) {
            return false;
        }
        input.skip();
        if (input.numeric()) {
            if (!input.integer(mobile.teach)) {
                return false;
            }
            input.skip();
        } else if (mobile.teach) {
            return input.reject("absent teaching mask");
        }
        if (input.peek() == '#' || input.peek() == '$') {
            return mobile.options.empty();
        }
        return input.text(mobile.options, 4000);
    }

    bool body(Reader& input, WorldObjDef& object)
    {
        input.skip();
        if (!input.text(object.keywords) || !input.text(object.short_description) || !input.text(object.description)
            || !input.text(object.action) || !input.numbers(object.type, object.flags, object.wear)
            || !input.array(object.values) || !input.numbers(object.weight, object.cost, object.rent)) {
            return false;
        }
        input.skip();
        std::int32_t* columns[] = { &object.level, &object.rarity, &object.material, &object.script, &object.version, &object.skin_base, &object.skin_own };
        const bool level_line = input.numeric();
        for (auto* column : columns) {
            input.skip_inline_space();
            if (input.numeric()) {
                if (!input.integer(*column)) {
                    return false;
                }
            } else if (*column) {
                return input.reject("absent level column");
            }
        }
        if (level_line) {
            input.next_line();
        }
        input.skip();
        std::size_t extras = 0;
        while (input.take('E')) {
            if (!input.element(object.extras, extras++, [&](auto& detail) -> bool { return extra(input, detail); })) {
                return false;
            }
            input.skip();
        }
        for (auto& affect : object.affects) {
            if (input.take('A')) {
                if (!input.numbers(affect.location, affect.modifier)) {
                    return false;
                }
                input.skip();
            } else if (affect.location || affect.modifier) {
                return input.reject("absent object affect");
            }
        }
        return extras == object.extras.size();
    }

    bool reset(Reader& input, WorldZoneDef::Command& command)
    {
        if (!input.letter(command.opcode)) {
            return false;
        }
        std::size_t count = 5;
        switch (command.opcode) {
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
        // fscanf skips newlines looking for missing numbers. Only a
        // nonnumeric token on this line prevents it consuming the next row.
        const bool disabled = command.opcode == '*';
        for (std::size_t column = 0; column <= command.args.size(); ++column) {
            auto& field = column == 0 ? command.condition : command.args[column - 1];
            if (count && column <= count) {
                input.skip_inline_space();
                if (input.reset_number()) {
                    if (!input.integer(field, disabled)) {
                        return false;
                    }
                    continue;
                }
                if (!input.peek() || blank(input.peek())) {
                    return input.reject("short zone command");
                }
                // A failed %hd can consume a sign. Extended commands then
                // start a second scan for arguments six and seven.
                if (count > 5 && column <= 5 && (input.peek() == '-' || input.peek() == '+')) {
                    return input.reject("ambiguous sign in zone command");
                }
                count = 0;
            }
            if (field) {
                return input.reject("absent zone argument");
            }
        }
        input.next_line();
        return true;
    }

    bool body(Reader& input, WorldZoneDef& zone)
    {
        input.skip();
        if (!input.text(zone.name) || !input.text(zone.description) || !input.text(zone.map)) {
            return false;
        }
        std::size_t owners = 0;
        input.skip();
        while (!input.at_number(0)) {
            if (!input.element(zone.owners, owners++, [&](auto& owner) -> bool { return input.integer(owner); })) {
                return false;
            }
            input.skip();
        }
        input.next_line();
        if (owners != zone.owners.size() || !input.letter(zone.symbol)
            || !input.numbers(zone.map_x, zone.map_y, zone.level, zone.top, zone.lifespan, zone.mode)) {
            return false;
        }
        input.skip();
        std::size_t commands = 0;
        while (!input.take('S')) {
            if (!input.element(zone.commands, commands++, [&](auto& command) -> bool { return reset(input, command); })) {
                return false;
            }
        }
        return commands == zone.commands.size();
    }

    bool body(Reader& input, WorldScriptDef& script)
    {
        input.skip();
        if (!input.text(script.name) || script.name.find('$') == 0 || !input.text(script.source)) {
            return false;
        }
        std::size_t lines = 0;
        input.skip();
        while (!input.at_number(end_script)) {
            if (!input.element(script.commands, lines++, [&](auto& command) -> bool {
                    if (!input.numbers(command.opcode, command.line) || !input.array(command.parameters)) {
                        return false;
                    }
                    input.skip();
                    return input.text(command.text);
                })) {
                return false;
            }
            input.skip();
        }
        // Both seven- and eight-integer stop rows occur in builder output.
        input.next_line();
        return lines == script.commands.size();
    }

    bool body(Reader& input, WorldShopDef& shop)
    {
        if (!input.take('~') || !input.array(shop.products) || !input.numbers(shop.buy, shop.sell) || !input.array(shop.trades)) {
            return false;
        }
        for (auto& message : shop.messages) {
            if (!input.text(message)) {
                return false;
            }
        }
        if (!input.numbers(shop.temper, shop.attack, shop.keeper, shop.material, shop.room, shop.stock) || !input.array(shop.hours)) {
            return false;
        }
        input.skip();
        if (!input.numeric()) {
            return !shop.second_close;
        }
        if (input.reading()) {
            shop.second_close.emplace();
        }
        return shop.second_close && input.integer(*shop.second_close);
    }

    bool body(Reader& input, WorldMudlleDef& program)
    {
        return input.program(program.source);
    }

    template <class Definition>
    bool scan(Reader& input, WorldFileDocument<Definition>& document)
    {
        std::size_t count = 0;
        while (input.good()) {
            input.skip();
            if constexpr (std::is_same_v<Definition, WorldShopDef>) {
                if (input.take('$')) {
                    return input.take('~') && count == document.records.size();
                }
            }
            const auto start = input.position();
            if (!input.take('#')) {
                return input.reject("missing record marker");
            }
            if constexpr (!std::is_same_v<Definition, WorldShopDef>) {
                if (input.at_number(end_number)) {
                    if constexpr (std::is_same_v<Definition, WorldRoomDef>) {
                        std::int32_t stop = end_number;
                        if (!input.integer(stop)) {
                            return false;
                        }
                        input.skip();
                        if (!input.take('$') || !input.take('~')) {
                            return input.reject("missing room stop string");
                        }
                    }
                    return count == document.records.size();
                }
            }
            if (!input.element(document.records, count++, [&](auto& annotated) -> bool {
                    auto& record = annotated.record;
                    if (!input.integer(record.number) || !body(input, record)) {
                        return false;
                    }
                    if constexpr (std::is_same_v<Definition, WorldMobDef> || std::is_same_v<Definition, WorldObjDef>) {
                        if (record.number.value() >= end_number) {
                            return input.reject("reserved record number");
                        }
                    }
                    const auto length = input.position() - start;
                    if (input.reading()) {
                        annotated.source = { start, length };
                    } else if (input.mode_checks_offsets() && (annotated.source.offset != start || annotated.source.length != length)) {
                        return input.reject("stale record span");
                    }
                    return true;
                })) {
                return input.reject("invalid record");
            }
            if constexpr (std::is_same_v<Definition, WorldZoneDef>) {
                return count == document.records.size();
            }
        }
        return false;
    }

    template <class Definition>
    Result<WorldDocument> decode(std::string_view bytes)
    {
        WorldFileDocument<Definition> document;
        Reader input(bytes, Reader::Mode::Decode);
        if (!scan(input, document)) {
            input.reject("invalid file terminator");
            return Result<WorldDocument>::failure(input.error());
        }
        document.source = bytes;
        return Result<WorldDocument>::success(std::move(document));
    }

    // The scan writes values only during decode. A private copy keeps an edited
    // document unchanged even on failure and avoids retaining pointers into it.
    template <class Document>
    Result<std::string> encode(Document document)
    {
        if (document.source.find('\0') != document.source.npos) {
            return Result<std::string>::failure({ 0, "embedded zero" });
        }
        Reader writer(document.source, Reader::Mode::Splice);
        if (!scan(writer, document)) {
            writer.reject("record count changed");
            return Result<std::string>::failure(writer.error());
        }
        auto output = writer.finish();
        if (output != document.source) {
            Reader check(output, Reader::Mode::Verify);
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
    const auto nul = bytes.find('\0');
    if (nul != bytes.npos) {
        return Result<WorldDocument>::failure({ nul, "embedded zero" });
    }
    switch (format) {
    case WorldFormat::Rooms:
        return decode<WorldRoomDef>(bytes);
    case WorldFormat::Mobiles:
        return decode<WorldMobDef>(bytes);
    case WorldFormat::Objects:
        return decode<WorldObjDef>(bytes);
    case WorldFormat::Zones:
        return decode<WorldZoneDef>(bytes);
    case WorldFormat::Shops:
        return decode<WorldShopDef>(bytes);
    case WorldFormat::Scripts:
        return decode<WorldScriptDef>(bytes);
    case WorldFormat::Mudlle:
        return decode<WorldMudlleDef>(bytes);
    }
    return Result<WorldDocument>::failure({ 0, "unknown format" });
}

Result<std::string> serialize(const WorldDocument& document)
{
    return std::visit([](const auto& file) -> Result<std::string> { return encode(file); }, document);
}
} // namespace rots::world_codecs
