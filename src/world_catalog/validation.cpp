#include "passes.h"
#include <algorithm>
#include <iterator>

namespace rots::world_catalog::detail {
using namespace domain_ids;
using diagnostic_log::DiagnosticLogger;
using diagnostic_log::Severity;
namespace {
    enum class Reference { Mobile = 1,
        Object,
        Room };

    const char* name(Reference kind)
    {
        switch (kind) {
        case Reference::Mobile:
            return "mobile";
        case Reference::Object:
            return "object";
        case Reference::Room:
            return "room";
        }
        return "";
    }

    int lookup(const WorldCatalog& catalog, Reference kind, int number)
    {
        switch (kind) {
        case Reference::Mobile:
            return catalog.mobile_index(MobVnum { number });
        case Reference::Object:
            return catalog.object_index(ObjVnum { number });
        case Reference::Room:
            return catalog.resolve_load_room(RoomVnum { number }).value();
        }
        return -1;
    }

    std::string missing(Reference kind, int number)
    {
        return std::string(name(kind)) + " vnum " + std::to_string(number) + " not found";
    }

    // Values recognized by the editor's get_param_text. These are runtime
    // expressions even if the number also names an existing object.
    bool variable(int value)
    {
        constexpr int parameters[] = { 100, 101, 102, 110, 111, 112, 113, 114,
            200, 201, 202, 210, 211, 212, 213, 215, 300, 301, 302, 310, 311, 312, 214, 314,
            400, 401, 402, 500, 501, 502, 600, 601, 602, 700, 701, 702, 703, 800, 900,
            950, 951, 952, 953, 954, 955 };
        return std::find(std::begin(parameters), std::end(parameters), value) != std::end(parameters);
    }
} // namespace

void resolve_commands(const WorldCatalog& catalog, WorldCatalog::Zone& zone, DiagnosticLogger& diagnostics)
{
    using Kind = Reference;
    constexpr int absent = 65535;
    for (auto& command : zone.definition.commands) {
        // The file reader fills the low half of zeroed integer slots with %hd.
        command.condition = static_cast<std::uint16_t>(command.condition);
        auto& args = command.args;
        for (auto& argument : args) {
            argument = static_cast<std::uint16_t>(argument);
        }
        const auto prefix = [&]() -> std::string {
            return "ZONE ERROR: zone #" + std::to_string(zone.definition.number.value()) + ", command " + std::to_string(zone.bad_arguments.size() + 1) + " (" + command.opcode + "): ";
        };
        int first_bad = 0;
        bool disable = false;
        std::vector<std::string> messages;
        const auto resolve = [&](int slot, Kind kind, bool required) -> void {
            const auto authored = args[slot];
            args[slot] = lookup(catalog, kind, authored);
            if (args[slot] >= 0) {
                return;
            }
            const bool listed = authored && authored != absent;
            const bool disables = required && !disable;
            if (listed && !first_bad) {
                first_bad = static_cast<int>(kind);
            }
            if (listed || disables) {
                // A failing required sentinel is reported before the listed failures.
                auto message = prefix() + missing(kind, authored);
                if (disables) {
                    message += " - command disabled";
                    disable = true;
                }
                messages.insert(listed ? messages.end() : messages.begin(), std::move(message));
            }
        };
        switch (command.opcode) {
        case 'A':
            if (args[0] == 0 || args[0] == 4) {
                resolve(2, Kind::Mobile, true);
            }
            break;
        case 'L':
            if (args[0] == 0 || args[0] == 1 || args[0] == 6) {
                resolve(1, Kind::Room, false);
            } else {
                args[1] = lookup(catalog, Kind::Room, args[1]);
            }
            if (args[0] == 0 || args[0] == 5 || args[0] == 6) {
                resolve(2, Kind::Mobile, true);
            } else if (args[0] == 4 && args[2] == absent) {
                args[2] = -1;
            } else if (args[0] <= 4) {
                resolve(2, Kind::Object, true);
            }
            break;
        case 'M':
        case 'O':
            resolve(0, command.opcode == 'M' ? Kind::Mobile : Kind::Object, true);
            resolve(1, Kind::Room, true);
            break;
        case 'G':
        case 'E':
            resolve(0, Kind::Object, true);
            break;
        case 'P':
            resolve(0, Kind::Room, false);
            resolve(1, Kind::Object, true);
            resolve(2, Kind::Object, false);
            break;
        case 'K':
            for (int slot = args[0] ? 0 : 1; slot < 7; ++slot) {
                resolve(slot, Kind::Object, false);
            }
            break;
        case 'D':
            resolve(0, Kind::Room, true);
            break;
        case '*':
        case '=':
        case '.':
        case 'S':
            break;
        default:
            if (command.opcode > ' ') {
                diagnostics.log(Severity::Warning, prefix() + "unknown command - does nothing");
            }
        }
        for (const auto& message : messages) {
            diagnostics.log(Severity::Warning, message);
        }
        if (disable) {
            ++zone.disabled;
            command.opcode = '*';
        }
        zone.bad_arguments.push_back(first_bad);
    }
}

void validate_scripts(const WorldCatalog& catalog, DiagnosticLogger& diagnostics)
{
    for (const auto& script : catalog.tables().scripts) {
        for (const auto& command : script.commands) {
            const auto& args = command.parameters;
            const auto report = [&](const char* label, const std::string& message) -> void {
                diagnostics.log(Severity::Warning, "SCRIPT ERROR: script #" + std::to_string(script.number) + ", line " + std::to_string(command.line) + " (" + label + "): " + message);
            };
            const auto check = [&](const char* label, int slot, Reference kind) -> void {
                if (args[slot] && lookup(catalog, kind, args[slot]) < 0) {
                    report(label, missing(kind, args[slot]));
                }
            };
            const auto range = [&](const char* label, int slot, const char* field, int limit) -> void {
                if (args[slot] < 0 || args[slot] >= limit) {
                    report(label, std::string(field) + " " + std::to_string(args[slot]) + " is not 0-" + std::to_string(limit - 1));
                }
            };
            // Authored script opcodes, independent of the server interpreter.
            switch (command.opcode) {
            case 35:
                check("assign inv", 0, Reference::Object);
                break;
            case 39:
                check("load mob", 0, Reference::Mobile);
                break;
            case 40:
                check("teleport", 0, Reference::Room);
                break;
            case 44:
                range("set exit state", 0, "direction", 6);
                break;
            case 47:
                check("load obj", 0, Reference::Object);
                break;
            case 50:
                range("change exit to", 1, "direction", 6);
                check("change exit to", 2, Reference::Room);
                break;
            case 52:
                range("assign eq", 2, "slot", 22);
                break;
            case 54:
                range("do remove", 1, "slot", 22);
                break;
            case 65:
                check("teleport x", 0, Reference::Room);
                break;
            case 68:
                check("assign room", 0, Reference::Object);
                break;
            case 70:
                for (int slot = 1; slot < 6; ++slot) {
                    check("equip char", slot, Reference::Object);
                }
                break;
            case 79:
                if (!variable(args[1])) {
                    check("restyle obj", 1, Reference::Object);
                }
                break;
            }
        }
    }
}
} // namespace rots::world_catalog::detail
