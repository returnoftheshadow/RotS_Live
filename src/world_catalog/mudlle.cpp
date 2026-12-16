#include "passes.h"
#include <cstdlib>
#include <map>

namespace rots::world_catalog::detail {
namespace {
    using Program = persistence_dto::WorldMudlleDef;

    bool replace_address(std::string& code, std::size_t position, std::size_t width, std::size_t address)
    {
        const auto digits = std::to_string(address);
        if (digits.size() > width) {
            return false;
        }
        code.replace(position, width, std::string(width - digits.size(), '0') + digits);
        return true;
    }

    bool convert(Program& program, const std::map<int, std::size_t>& numbers)
    {
        const auto& source = program.source;
        std::string code;
        std::map<std::string, std::size_t> labels;
        // Retain both offsets so a failed jump can quote exactly five source bytes.
        std::vector<std::pair<std::size_t, std::size_t>> jumps;
        int mark_count = 0;
        bool quoted = false;
        for (std::size_t offset = 0; offset < source.size(); ++offset) {
            const char letter = source[offset];
            if (letter == '\140') {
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
                        if (++mark_count > 1000) {
                            return false;
                        }
                        labels.emplace(source.substr(offset + 1, 3), code.size());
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
                    const auto target = numbers.find(std::atoi(source.substr(offset + 1, 5).c_str()));
                    code.append(6, '0');
                    if (!replace_address(code, code.size() - 6, 6, target == numbers.end() ? 99999 : target->second)) {
                        return false;
                    }
                    offset += 5;
                    continue;
                }
            }
            code += letter;
        }
        for (const auto& jump : jumps) {
            const auto target = labels.find(source.substr(jump.first + 1, 3));
            if (target == labels.end()) {
                program.source = "Mark not found:" + source.substr(jump.first, 5) + "\n\r";
                return true;
            }
            if (!replace_address(code, jump.second, 4, target->second)) {
                return false;
            }
        }
        program.source = std::move(code);
        return true;
    }
} // namespace

bool convert_programs(std::vector<Program>& programs)
{
    // Unlike mobile binding, a $ reference searches slot zero but skips the last program.
    std::map<int, std::size_t> numbers { { 0, 0 } };
    for (std::size_t slot = 1; slot < programs.size(); ++slot) {
        numbers.emplace(programs[slot - 1].number, slot);
    }
    for (auto& program : programs) {
        if (!convert(program, numbers)) {
            return false;
        }
    }
    return true;
}
} // namespace rots::world_catalog::detail
