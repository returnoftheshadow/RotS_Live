#include "passes.h"
#include <charconv>
#include <map>
#include <string_view>

namespace rots::world_catalog::detail {
namespace {
    using Program = persistence_dto::WorldMudlleDef;

    // Parses the leading base-10 integer in text, skipping leading ASCII whitespace and an
    // optional '+', and returns 0 when no integer prefix is present.
    int parse_program_number(std::string_view text)
    {
        const std::size_t first_non_space = text.find_first_not_of(" \t\n\r\v\f");
        if (first_non_space == std::string_view::npos) {
            return 0;
        }
        text.remove_prefix(first_non_space);

        if (text.front() == '+') {
            text.remove_prefix(1);
            if (!text.empty() && text.front() == '-') {
                return 0;
            }
        }

        int number = 0;
        const char* const begin = text.data();
        const char* const end = begin + text.size();
        const std::from_chars_result parsed = std::from_chars(begin, end, number);
        if (parsed.ec != std::errc { }) {
            return 0;
        }
        return number;
    }

    // Overwrites width digits at position with address, zero-padded. Returns false if it does not
    // fit.
    bool replace_address(
        std::string& in_out_code, std::size_t position, std::size_t width, std::size_t address)
    {
        const std::string digits = std::to_string(address);
        if (digits.size() > width) {
            return false;
        }

        const std::string padded = std::string(width - digits.size(), '0') + digits;
        in_out_code.replace(position, width, padded);
        return true;
    }

    // Compiles one program in place. Returns false if it cannot be compiled; an unknown mark
    // instead replaces the program with the server's error text. numbers maps a program's vnum to
    // its index in the server's table.
    bool convert(Program& in_out_program, const std::map<int, std::size_t>& numbers)
    {
        constexpr int MARK_LIMIT = 1000; // Entries in the server's mark table.
        constexpr std::size_t UNKNOWN_PROGRAM = 99999; // The server's index for an unknown program.
        const std::string& source = in_out_program.source;
        std::string code;
        std::map<std::string, std::size_t> labels;
        // Retain both offsets so a failed jump can quote exactly five source bytes.
        std::vector<std::pair<std::size_t, std::size_t>> jumps;
        int mark_count = 0;
        bool quoted = false;
        for (std::size_t offset = 0; offset < source.size(); ++offset) {
            const char letter = source[offset];
            if (letter == '`') {
                quoted = !quoted;
            } else if (!quoted) {
                if (static_cast<unsigned char>(letter) <= ' ') {
                    continue;
                }

                if (letter == '\\') {
                    offset = source.find('\n', offset);
                    if (offset == source.npos) {
                        break;
                    }
                    continue;
                }

                if (letter == '@' || letter == 'M') {
                    if (source.size() - offset < 4) {
                        return false;
                    }

                    if (letter == '@') {
                        if (++mark_count > MARK_LIMIT) {
                            return false;
                        }
                        std::string label = source.substr(offset + 1, 3);
                        labels.emplace(std::move(label), code.size());
                    } else {
                        jumps.emplace_back(offset, code.size());
                        code.append(4, '0');
                    }
                    offset += 3;
                    continue;
                }

                if (letter == '$') {
                    if (source.size() - offset < 6) {
                        return false;
                    }
                    const std::string_view number_text = std::string_view(source).substr(offset + 1, 5);
                    const int number = parse_program_number(number_text);
                    const auto target = numbers.find(number);
                    std::size_t address = UNKNOWN_PROGRAM;
                    if (target != numbers.end()) {
                        address = target->second;
                    }
                    code.append(6, '0');
                    if (!replace_address(code, code.size() - 6, 6, address)) {
                        return false;
                    }
                    offset += 5;
                    continue;
                }
            }
            code += letter;
        }

        for (const std::pair<std::size_t, std::size_t>& jump : jumps) {
            const std::string label = source.substr(jump.first + 1, 3);
            const auto target = labels.find(label);
            if (target == labels.end()) {
                in_out_program.source = "Mark not found:" + source.substr(jump.first, 5) + "\n\r";
                return true;
            }

            if (!replace_address(code, jump.second, 4, target->second)) {
                return false;
            }
        }
        in_out_program.source = std::move(code);
        return true;
    }
} // namespace

bool convert_programs(std::vector<Program>& in_out_programs)
{
    // Unlike mobile binding, a $ reference searches slot zero but skips the last program.
    std::map<int, std::size_t> numbers { { 0, 0 } };
    for (std::size_t slot = 1; slot < in_out_programs.size(); ++slot) {
        numbers.emplace(in_out_programs[slot - 1].number, slot);
    }

    for (Program& program : in_out_programs) {
        if (!convert(program, numbers)) {
            return false;
        }
    }
    return true;
}
} // namespace rots::world_catalog::detail
